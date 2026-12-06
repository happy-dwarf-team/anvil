// The Manager's Plugins tab (ADR 0013, docs/ui-guidelines.md §5). The overlay
// draws the same tab: src/ui/plugins_view.cpp draws the list and the detail
// from the shared view model (src/ui/plugin_model.hpp). This file is the
// Manager's host for it: it reads the folder, edits values with the settings
// schema, writes anvil.toml and, through the core (ADR 0023), the players'
// settings files, and adds what only the Manager says (authors, problems,
// catalog updates, Remove).
#include "core/anvil_toml_edit.hpp"
#include "core/crash_history.hpp"
#include "core/files.hpp"
#include "core/log.hpp"
#include "core/player_save.hpp"
#include "core/start_plan.hpp"
#include "core/trusted_list.hpp"
#include "core/withdrawn_kept.hpp"
#include "i18n/translate.hpp"
#include "manager_app.hpp"
#include "mods.hpp"
#include "platform.hpp"
#include "ui.hpp"
#include "ui/list_origin.hpp"
#include "ui/plugin_widgets.hpp"
#include "ui/plugins_host.hpp"
#include "ui/plugins_view.hpp"
#include "ui/setting_field.hpp"

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include <algorithm>
#include <functional>
#include <set>
#include <span>
#include <string_view>

namespace anvil::manager {

namespace fs = std::filesystem;
namespace mui = anvil::ui;
using namespace ui;
using i18n::tr;
using i18n::trf;

std::string mod_source(const cli::GameModPlugin& p) {
    return trf("mod '{0}' ({1})", {p.mod, p.workshop_id.empty() ? std::string(tr("local mod")) : trf("Workshop {0}", {p.workshop_id})});
}

namespace {

std::span<const cli::Problem> problems_shown(const cli::CheckReport& report) {
    const std::span<const cli::Problem> all(report.problems);
    return report.exe_build.empty() ? all.first(std::min<size_t>(all.size(), 1)) : all;
}

// A setting's value as the player reads it; `told` gives an option's label in the player's language.
std::string shown_value(const Setting& setting, const SettingValue& value,
                        const std::function<std::string(const std::string&)>& told) {
    switch (setting.type) {
        case SettingType::Bool: return mui::shown_flag(value.integer != 0);
        case SettingType::Enum: {
            const auto i = static_cast<size_t>(value.integer);
            return i < setting.options.size() ? mui::shown_option(told(setting.options[i].label), setting.options[i].name) : std::string("?");
        }
        case SettingType::Key: return mui::shown_key(value.integer == 0 ? std::string() : key_name(value.integer));
        case SettingType::String: return value.text;
        default: return setting_toml(setting, value);
    }
}

}  // namespace

// A plugin from a mod of the folder's report as the shared host logic reads it (src/ui/plugins_host.hpp).
mui::ModEntry mod_entry_of(const cli::GameReport& report, const cli::GameModPlugin& m) {
    mui::ModEntry e;
    e.id = m.id;
    e.mod = m.mod;
    e.workshop_id = m.workshop_id;
    e.version = m.version;
    e.approved_version = m.approved_version;
    e.hash = m.hash;
    e.state = mui::mod_state_named(state_name(m.state));
    // The next start's plan says whether the approved copy loads (ADR 0014).
    if (const PlannedPlugin* planned = cli::planned(report, m)) {
        e.loads = planned->loads();
        if (!e.loads) e.not_loading = mui::reason_text(planned->reason.why());
    }
    e.approval = !m.approved_hash.empty();
    e.approved_date = m.approved_date;
    e.copy_missing = m.copy_missing;
    e.reason = m.why.empty() ? m.reason : i18n::text(m.why);
    e.others = join(m.others);
    const cli::CheckReport& offered = m.offered();  // of an update, the new files and not the copy that loads
    for (const cli::Problem& problem : problems_shown(offered)) e.problems.push_back(problem.message);
    e.can_approve = can_approve_shown(m);
    e.can_revoke = e.approval;
    if (offered.manifest) {
        const Manifest& manifest = *offered.manifest;
        e.authors = join(manifest.authors);
        e.changes_game = manifest.affects_gameplay ||
                         std::any_of(manifest.modules.begin(), manifest.modules.end(), [](const Module& mod) { return mod.affects_gameplay; });
        e.modules = manifest.modules.size();
        // A listed plugin the catalog does not have: the team's list names its Workshop item.
        if (const trusted::ListedPlugin* listed =
                mui::imitated_listed(*trusted::run_copies().freshest(), m.id, manifest.repository, m.workshop_id, m.hash)) {
            e.imitates = listed->id;
        }
    }
    e.hooks = offered.has_symbols ? static_cast<size_t>(offered.symbols) : 0;
    return e;
}

// The Manager as the host of the shared Plugins tab.
struct ManagerApp::PluginsHost final : mui::ModsHost {
    ManagerApp& app;
    explicit PluginsHost(ManagerApp& a) : app(a) {}

    PluginSource& source(size_t i) const { return app.plugins_->sources[i]; }

    bool read_only() const override { return app.read_only(); }
    void apply(const std::vector<mui::Edit>& edits, mui::OnRefusal on_refusal) override { app.apply_edits(edits, on_refusal); }
    bool known(size_t i) const override { return source(i).manifest.has_value(); }
    void draw_setting_control(size_t i, size_t s, bool disabled) override { app.draw_setting_control(i, s, disabled); }

    // The snapshot holds values as settings.toml writes them (value_text).
    std::string shown_value(size_t i, size_t s, const std::string& value) const override {
        const PluginSource& src = source(i);
        if (!src.schema || s >= src.schema->settings.size()) return value;
        const Setting& setting = src.schema->settings[s];
        if (setting.profile_selector) {
            const PlayerSettings parsed = parse_player_settings(*src.schema, toml_string(setting.name) + " = " + value + "\n");
            if (const auto& v = parsed.values[setting.id]) {
                const std::string& name = setting.options[static_cast<size_t>(v->integer)].name;
                return mui::profile_option_label(app.plugins_->model.plugins[i], name, app.plugin_text(src.manifest->folder,
                                                 setting.options[static_cast<size_t>(v->integer)].label));
            }
            return mui::profile_option_label(app.plugins_->model.plugins[i], std::string(kProfileAuto), "Automatic");
        }
        // An option's label as the control shows it: in the player's language.
        const auto told = [&](const std::string& english) {
            return english.empty() || !src.manifest ? english : app.plugin_text(src.manifest->folder, english);
        };
        if (value == value_text(setting, setting.default_value)) return manager::shown_value(setting, setting.default_value, told);
        if (!src.effective) return value;
        // The next start's value, and what is under the player's own (ADR 0023).
        for (const std::vector<SettingValue>* values : {&src.effective->values, &src.effective->under_values}) {
            if (s < values->size() && value == value_text(setting, (*values)[s])) return manager::shown_value(setting, (*values)[s], told);
        }
        return value;
    }

    bool has_header_buttons(size_t i) const override {
        return app.plugins_->model.plugins[i].origin == mui::Origin::Own && !source(i).folder.empty();
    }
    float header_buttons_width(size_t) const override { return mui::button_width(tr("Remove...")); }
    void draw_header_buttons(size_t i) override {
        if (ImGui::Button(tr("Remove..."))) app.ask_remove(source(i).folder);
    }

    // The shared host logic's facts and actions (src/ui/plugins_host.hpp).
    const mui::Snapshot& model() const override { return app.plugins_->model; }
    mui::PluginsTab& tab() override { return app.plugins_tab_; }
    std::optional<mui::ModEntry> mod_entry(size_t i) const override {
        const PluginSource& src = source(i);
        if (src.mod == nullptr) return std::nullopt;
        mui::ModEntry e = mod_entry_of(*app.snapshot_->report, *src.mod);
        // The byline names the authors of the entry's plugin.toml (of an update, the copy that loads).
        e.authors = src.manifest ? join(src.manifest->authors) : std::string();
        return e;
    }
    LocalFacts local_facts(size_t i) const override {
        const PluginSource& src = source(i);
        return {src.manifest.has_value(), src.manifest ? join(src.manifest->authors) : std::string()};
    }
    bool list_on() const override { return app.snapshot_->report->choices.anvil_toml.trusted_list; }
    // The approval prompt is the Manager's own dialog (draw_approve_modal), which asks the same question.
    void ask_approve(size_t i, const mui::ModEntry&, mui::Confirm, bool) override {
        app.approve_ = *source(i).mod;
        app.approve_ack_ = false;
        app.open_approve_ = true;
    }
    std::function<void()> revoke_action(size_t i, bool declined) override {
        return [&app = app, m = *source(i).mod, declined, key = mui::entry_key(model(), i), name = model().plugins[i].name] {
            // The game may have started since the page was drawn: it has this copy loaded.
            if (!app.may_write_now(tr("Nothing changed"))) return;
            std::string error;
            bool denied = false;
            if (!revoke_shown_plugin(app.game_, m, error, declined, &denied)) {
                std::optional<Elevation> retry;
                if (denied) {
                    Elevation e;
                    e.step.kind = ElevatedStep::Kind::Revoke;
                    e.step.game = app.game_;
                    e.step.plugin_id = m.id;
                    e.step.mod = m.descriptor;
                    e.step.mod_name = m.mod;
                    e.step.declined = declined;
                    e.what = tr("The approval was not revoked");
                    e.done = [&app, key, name](const ElevatedResult&) {
                        app.revoked_entry_ = key;
                        app.revoked_name_ = name;
                    };
                    retry = std::move(e);
                }
                app.failed(tr("The approval was not revoked"), error, std::move(retry));
            } else {
                app.revoked_entry_ = key;
                app.revoked_name_ = name;
            }
            app.refresh();
        };
    }
    std::string& offer_id() override { return app.offer_id_; }
    const std::string& offer_version() const override { return app.offer_version_; }

    void open_link(const std::string& url) override { open_url(url); }

    // The team's warnings (design §15, "The detail").
    void keep_withdrawn(size_t, const std::string& hash) override { app.keep_withdrawn(hash); }
    void draw_local_actions(size_t i) override {
        const mui::PluginSnap& p = app.plugins_->model.plugins[i];
        const std::vector<const CatalogPlugin*> updates = app.catalog_updates_here();
        if (std::any_of(updates.begin(), updates.end(), [&](const CatalogPlugin* c) { return c->id == p.id; })) {
            if (ImGui::Button(tr("Update"))) app.page_ = "Catalog";
            ImGui::SameLine();
        }
        if (!source(i).folder.empty() && ImGui::Button(tr("Remove..."))) app.ask_remove(source(i).folder);
    }
    // ADR 0016 A4: the Manager alone overrules a hold.
    bool overrules_holds() const override { return true; }
    void draw_hold_action(size_t i) override {
        const mui::PluginSnap& p = app.plugins_->model.plugins[i];
        if (!p.hold) return;
        if (p.hold->holds()) {
            if (ImGui::Button(tr("Load it anyway..."))) app.ask_load_anyway(i);
        } else if (ImGui::Button(tr("Stop loading it"))) {
            app.stop_loading(i);
        }
    }
    void draw_revoked_result(size_t i) override {
        if (app.revoked_entry_.empty() || app.revoked_entry_ != mui::entry_key(app.plugins_->model, i)) return;
        mui::banner("revoked", Tone::Good, trf("{0} revoked. It won't load from the next start.", {app.revoked_name_}));
    }

    // The From mods section page (design §15): Approve from the team's list.
    std::optional<mui::ListOptIn> list_opt_in() const override {
        const cli::GameReport& report = *app.snapshot_->report;
        mui::ListOptIn o;
        o.on = report.choices.anvil_toml.trusted_list;
        if (!o.on) o.refusal = app.list_locked();
        std::set<std::string> mods;
        for (const cli::GameModPlugin& m : report.mod_plugins) {
            mods.insert(m.mod);
            if (!m.approved_hash.empty() && m.approved_by == "list") ++o.approved;
        }
        o.mods = mods.size();
        // The copy of the team's list in use (ADR 0016 point 30, design §15), always shown.
        const TeamListLine line = team_list_line(app.list_requests_.state, app.shown_now(), ANVIL_VERSION);
        o.copy_line = line.text;
        o.copy_warning = line.warning;
        return o;
    }
    void set_list_opt_in(bool on) override { app.set_list_opt_in(on); }

    void draw_notes(size_t i) override {
        const mui::PluginSnap& p = app.plugins_->model.plugins[i];
        const PluginSource& src = source(i);
        const cli::GameReport& report = *app.snapshot_->report;
        // What needs a look, each in its banner: what anvil check finds, overlaps, the settings file.
        std::vector<std::string> warnings;
        if (!src.folder.empty()) {
            for (const cli::GamePlugin& gp : report.plugins) {
                if (gp.folder != src.folder) continue;
                for (const cli::Problem& problem : problems_shown(gp.report)) {
                    // The reason it cannot load already says it.
                    if (p.next.why == mui::LoadState::Why::CannotLoad && p.next.reason.find(problem.message) != std::string::npos) continue;
                    warnings.push_back(problem.message);
                }
            }
        }
        for (const cli::OverlapWarning& warning : report.warnings) {
            if (warning.plugin == p.id || warning.other == p.id) warnings.push_back(warning.message);
        }
        for (const std::string& warning : src.settings_warnings) warnings.push_back(trf("Ignored in your file: {0}", {warning}));
        if (!src.settings_error.empty()) banner("settings-error", Tone::Bad, src.settings_error);
        // The team took back its mark on it in this run (ADR 0016 A5).
        if (const auto lifted = app.holds_lifted_.find(p.id); lifted != app.holds_lifted_.end()) {
            banner("mark-cleared", Tone::Good, lifted->second);
        }
        if (!warnings.empty()) {
            begin_banner("warnings", Tone::Warn);
            for (const std::string& warning : warnings) wrapped(warning);
            end_banner(Tone::Warn);
        }
        const std::vector<const CatalogPlugin*> updates = app.catalog_updates_here();
        if (const auto update = std::find_if(updates.begin(), updates.end(), [&](const CatalogPlugin* c) { return c->id == p.id; });
            update != updates.end()) {
            begin_banner("update", Tone::Info);
            ImGui::TextUnformatted(trf("{0} is available in the Catalog.", {(*update)->version}).c_str());
            ImGui::SameLine();
            if (text_button(tr("Open the Catalog"))) app.page_ = "Catalog";
            end_banner(Tone::Info);
        }
    }

    // From mods: shown with its playset's warnings even when it has no plugins.
    bool show_empty_section(mui::Origin origin) const override {
        const cli::GameReport& report = *app.snapshot_->report;
        return origin == mui::Origin::FromMod && (!report.mod_warnings.empty() || !report.inventory.playset.found);
    }
    void draw_section_note(mui::Origin origin, const mui::SectionCounts&) override {
        if (origin != mui::Origin::FromMod) return;
        // The header counts what waits and what cannot load (docs/ui-design-system.md,
        // "Section header"); only the playset's warnings are added here.
        const cli::GameReport& report = *app.snapshot_->report;
        if (!report.inventory.playset.found || !report.mod_warnings.empty()) {
            begin_banner("playset", Tone::Warn);
            if (!report.inventory.playset.found) wrapped(trf("No dlc_load.json in {0}: no mods are enabled.", {report.user_dir}));
            for (const std::string& w : report.mod_warnings) wrapped(w);
            end_banner(Tone::Warn);
        }
    }
};

void ManagerApp::rebuild_plugins() {
    std::optional<PluginsSnapshot> old = std::move(plugins_);
    plugins_.reset();
    if (!snapshot_ || !snapshot_->report || !package_) return;
    plugins_ = build_plugins_snapshot(game_, *snapshot_->report, package_->standard_plugins,
                                      [this](const fs::path& folder, const std::string& english) {
                                          return plugin_text(folder, english);
                                      });
    // The screenshot mode's sample case of the origin card, on the selected plugin.
    if (screenshot_ && !screenshot_->origin.empty()) {
        for (mui::PluginSnap& p : plugins_->model.plugins) {
            if (p.id == plugins_tab_.selected) p.source = shown_origin(trusted::HashFacts{}, std::string());
        }
    }
    setting_texts_.clear();
    setting_edits_.clear();
    // What waits for the next start is measured against the record of the last start (ADR 0013,
    // point 8). Without one (a folder no Anvil 1.23 has started from), what the files held when the
    // Manager first read this folder, or when the game last started from it, is what is in effect: a
    // switch saved since then waits for the next start as a setting does. The old snapshot is the same
    // folder's (choose_game drops it).
    if (snapshot_->last_start) {
        apply_last_start(*plugins_, *snapshot_->last_start);
        return;
    }
    if (!old) return;
    // Entry by entry: two entries of one id have approvals of their own.
    for (size_t i = 0; i < plugins_->model.plugins.size(); ++i) {
        mui::PluginSnap& p = plugins_->model.plugins[i];
        const size_t j = mui::index_of_entry(old->model, mui::entry_key(plugins_->model, i));
        if (j == SIZE_MAX) continue;
        const mui::PluginSnap* was = &old->model.plugins[j];
        p.in_effect = was->in_effect;
        p.approved_in_effect = was->approved_in_effect;
        for (mui::ModuleSnap& m : p.modules) {
            for (const mui::ModuleSnap& o : was->modules) {
                if (o.id == m.id) m.in_effect = o.in_effect;
            }
        }
        for (mui::SettingSnap& s : p.settings) {
            for (const mui::SettingSnap& o : was->settings) {
                if (o.name == s.name) s.in_effect = o.in_effect;
            }
        }
    }
}

void ManagerApp::plugins_take_effect() {
    if (!plugins_) return;
    for (mui::PluginSnap& p : plugins_->model.plugins) {
        p.in_effect = p.saved;
        p.approved_in_effect = p.approved;
        for (mui::ModuleSnap& m : p.modules) m.in_effect = m.saved;
        for (mui::SettingSnap& s : p.settings) s.in_effect = s.saved;
    }
}

size_t ManagerApp::plugin_index(std::string_view id) const {
    if (!plugins_) return SIZE_MAX;
    for (size_t i = 0; i < plugins_->model.plugins.size(); ++i) {
        if (plugins_->model.plugins[i].id == id) return i;
    }
    return SIZE_MAX;
}

void ManagerApp::draw_plugins_tab() {
    const auto& report = snapshot_->report;
    ImGui::Spacing();
    ImGui::BeginDisabled(read_only() || !report || !report->cannot_check.empty());
    if (ImGui::Button(tr("Install a plugin from a zip..."))) {
        if (const auto file = pick_zip(window_)) open_zip(*file);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (text_button(tr("Open the plugins folder"))) open_folder(game_ / "anvil" / "plugins");
    ImGui::SameLine();
    ImGui::BeginDisabled(pending_.valid());
    if (text_button(tr("Check again"))) refresh();
    ImGui::EndDisabled();
    // The hint follows the buttons where it fits, else it takes the next line.
    const char* hint = tr("You can also drop a plugin zip on this window.");
    ImGui::SameLine();
    if (ImGui::CalcTextSize(hint).x > ImGui::GetContentRegionAvail().x) ImGui::NewLine();
    weak(hint);

    ImGui::Spacing();
    if (!report) {
        banner("no-anvil", Tone::Info, tr("Anvil is not installed in this folder: no plugins load."));
        return;
    }
    if (!report->cannot_check.empty()) {
        banner("cannot-check", Tone::Bad, trf("Cannot check the plugins: {0}", {report->cannot_check}));
        return;
    }
    if (!plugins_) rebuild_plugins();
    if (!plugins_) return;
    if (!report->problems.empty()) {
        begin_banner("problems", Tone::Bad);
        for (const cli::Problem& problem : report->problems) {
            const std::string line = problem.line != 0 ? ":" + std::to_string(problem.line) : std::string();
            wrapped(u8(fs::path(widen(problem.file)).filename()) + line + ": " + problem.message);
        }
        end_banner(Tone::Bad);
    }
    // anvil.toml's keys the loader ignores and values it reads as the default
    // (they also go to anvil.log at each start, which the overlay lists).
    if (const auto& warnings = report->choices.anvil_toml.warnings; !warnings.empty()) {
        begin_banner("anvil-toml-warnings", Tone::Warn);
        for (const auto& w : warnings) wrapped("anvil.toml:" + std::to_string(w.line) + ": " + w.text);
        end_banner(Tone::Warn);
    }
    if (!report->choices.anvil_toml.enabled) banner("disabled", Tone::Warn, tr("anvil.toml says enabled = false: no plugin loads."));
    // The next start as its plan says it (ADR 0014): safe mode, and what it writes first.
    if (report->next_start.safe_mode) banner("safe-mode", Tone::Warn, tr("The next start would be in safe mode"));
    if (const StartWrites& writes = report->plan.writes; !writes.empty()) {
        begin_banner("next-start-writes", Tone::Info);
        for (const PlannedCopy& copy : writes.copies) wrapped(trf("The next start first makes the approved copy of {0}.", {copy.id}));
        for (const PlannedPlayerFile& file : writes.player_files) {
            wrapped(trf("The next start first writes your choices for {0} in the format of this Anvil; it copies the files it "
                        "replaces to anvil/data/anvil/backup.",
                        {file.plugin}));
        }
        if (!writes.remove.empty()) wrapped(tr("The next start first removes approved copies that are no longer approved."));
        end_banner(Tone::Info);
    }
    if (snapshot_->installation && !snapshot_->installation->installed()) {
        banner("not-installed", Tone::Warn, tr("version.dll is not Anvil's or missing: nothing below loads until Anvil is installed."));
    }
    if (running_) banner("running", Tone::Warn, tr("The game is running: change plugins in the game's overlay, or here after it closes."));
    if (const std::string locked = choices_locked(); !locked.empty()) banner("choices-locked", Tone::Warn, locked);

    PluginsHost host(*this);
    const mui::Snapshot& model = plugins_->model;
    // What waits for the player shows from anywhere (ui-guidelines §5, "Plugins from mods").
    // A fetch refused for a newer `schema`: what the copy in hand cannot warn about (design §15).
    if (trusted::run_copies().newer_schema_seen()) mui::draw_schema_line(mui::newest_date(*trusted::run_copies().freshest()));
    plugins_tab_.draw_needs_look(model);
    // What the team's list did at this start, and its offer (design §15).
    mui::ListNews news;
    for (const ListApproved& a : list_approved_) news.approved.push_back(a.id);
    news.failed = report->choices.anvil_toml.trusted_list && !list_requests_.optin_error.empty();
    plugins_tab_.draw_list_lines(model, host, news);
    plugins_tab_.draw_pending(model, host);
    ImGui::Spacing();
    plugins_tab_.draw_panes(model, host);
}

void ManagerApp::draw_plugins_confirm() {
    PluginsHost host(*this);
    plugins_tab_.draw_confirm(host);
}

// ADR 0023, point 17: why a plugin's settings and module switches cannot be
// changed here ("" when they can). An Anvil before 1.29 would not apply what
// this Manager writes for them, without a word.
std::string ManagerApp::choices_locked() const {
    if (!snapshot_ || !snapshot_->installation || !snapshot_->installation->installed()) return {};
    const std::optional<Version> version = Version::parse(snapshot_->installation->dll_version);
    if (!version || reads_player_layers(*version)) return {};
    return trf("Anvil {0} in this folder is older than this Manager and would not apply settings or module switches "
               "changed here. Update Anvil on the Anvil page first.",
               {snapshot_->installation->dll_version});
}

// Why the team's list cannot approve into this folder ("" when it can). An
// Anvil before 1.29 reads no `by = "list"` in trust.toml and refuses the
// whole file then, so no plugin from a mod would load (ADR 0016).
std::string ManagerApp::list_locked() const {
    if (!snapshot_ || !snapshot_->installation || !snapshot_->installation->installed()) return {};
    const std::optional<Version> version = Version::parse(snapshot_->installation->dll_version);
    if (!version || reads_list_approvals(*version)) return {};
    return trf("Anvil {0} in this folder is older than this Manager and can't read approvals by the team's list. "
               "Update Anvil on the Anvil page first.",
               {snapshot_->installation->dll_version});
}

void ManagerApp::draw_setting_control(size_t i, size_t s, bool disabled) {
    PluginSource& source = plugins_->sources[i];
    if (!source.schema || !source.effective) return;
    const Setting& setting = source.schema->settings[s];
    // The control shows the next start's value (ADR 0023): the player's own,
    // else the profile's, else the default. A change goes through the model
    // and the core, which keeps it as the player's own only where it differs
    // from what is underneath.
    const mui::PluginSnap& plugin = plugins_->model.plugins[i];
    SettingValue value = source.effective->values[s];
    if (setting.profile_selector && source.effective->profile) {
        // The player's choice, which reads Custom while they have choices of their own.
        value.integer = selector_index(setting, source.effective->profile->selected).value_or(0);
    }
    const mui::SettingSnap& snap = plugin.settings[s];
    const std::string key = plugin.id + "/" + setting.name;
    (void)disabled;  // the shared row disables the control
    // The shared fields (src/ui/setting_field.hpp) over the schema's values; the key is the Manager's own.
    bool commit = false;
    switch (setting.type) {
        case SettingType::Bool: {
            bool on = value.integer != 0;
            if (mui::flag_field(snap.label, on)) {
                value.integer = on ? 1 : 0;
                commit = true;
            }
            break;
        }
        case SettingType::Int:
        case SettingType::Float: {
            mui::NumberField field;
            field.integer = setting.type == SettingType::Int;
            field.has_min = setting.min.has_value();
            field.has_max = setting.max.has_value();
            if (setting.min) field.min = {setting.min->integer, setting.min->real};
            if (setting.max) field.max = {setting.max->integer, setting.max->real};
            // Step buttons: the setting's step, and 1 for a whole number without one.
            field.step = {setting.step ? setting.step->integer : 1, setting.step ? setting.step->real : 0.0};
            mui::Number number{value.integer, value.real};
            if (mui::number_field(snap.label, field, number, setting_edits_, key)) {
                value.integer = number.integer;
                value.real = number.real;
                commit = true;
            }
            break;
        }
        case SettingType::Enum: {
            std::vector<std::string> options;
            for (const SettingOption& option : setting.options) {
                const std::string label = plugin_text(source.manifest->folder, option.label);
                options.push_back(setting.profile_selector ? mui::profile_option_label(plugin, option.name, label)
                                                           : mui::shown_option(label, option.name));
            }
            int index = static_cast<int>(value.integer);
            if (mui::choice_field(snap.label, options, index, "?")) {
                value.integer = index;
                commit = true;
            }
            break;
        }
        case SettingType::String:
            commit = mui::text_field(snap.label, value.text, setting_edits_, key);
            break;
        case SettingType::Key: {
            // The key's name as typed, until it names a key.
            std::string& text = setting_texts_[key];
            if (text.empty()) text = value.integer == 0 ? std::string() : key_name(value.integer);
            ImGui::InputTextWithHint(snap.label.c_str(), tr("no key"), &text);
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                if (text.empty()) {
                    value.integer = 0;
                    commit = true;
                } else if (const auto code = parse_key(text)) {
                    value.integer = *code;
                    commit = true;
                }
            }
            if (!text.empty() && !parse_key(text)) {
                ImGui::SameLine();
                ImGui::TextColored(kBad, "%s", tr("not a key (e.g. Ctrl+Shift+F12)"));
            }
            break;
        }
    }
    if (commit) apply_edits(mui::set_setting(plugin, setting.name, value_text(setting, value)), mui::OnRefusal::Stop);
}

void ManagerApp::keep_withdrawn(const std::string& hash) {
    // The game writes the file while it runs (one writer, design §15): the overlay offers it there.
    if (!may_write_now(tr("Nothing changed"))) return;
    std::string error;
    bool denied = false;
    if (!keep_withdrawn_version(game_, hash, error, &denied)) {
        std::optional<Elevation> retry;
        if (denied) {
            Elevation e;
            e.step.kind = ElevatedStep::Kind::KeepWithdrawn;
            e.step.game = game_;
            e.step.plugin_hash = hash;
            e.what = tr("The version was not kept");
            e.done = [this](const ElevatedResult&) { rebuild_plugins(); };
            retry = std::move(e);
        }
        failed(tr("The version was not kept"), error, std::move(retry));
        return;
    }
    rebuild_plugins();
}

// Saves `state` as the choices of plugin `i` (ADR 0023): its file in format
// 2, written only while the file is still the one this tab read, with the
// entries that no longer count taken out of anvil.toml and a file in an
// earlier shape copied to the backup first (save_player_state). What a
// migration did goes to anvil.log. False when the file was not written;
// `reread` becomes true when the folder is to be read again.
bool ManagerApp::save_choices(size_t i, PlayerState state, bool values_only, bool& reread) {
    PluginSource& source = plugins_->sources[i];
    const std::string id = plugins_->model.plugins[i].id;
    const fs::path toml = game_ / "anvil" / "anvil.toml";
    // Only the plugin's file changes: no entry leaves anvil.toml, nothing is migrated.
    const bool file_only = !state.needs_write();
    PlayerSaveTarget target;
    target.player_file = source.player_file;
    target.anvil_toml = toml;
    target.read_as = &source.player_text;
    const PlayerSave saved = save_player_state(*source.schema, *source.manifest, state, target);
    for (const PlayerSave::Note& note : saved.notes) log_to_folder(note.level, id + ": " + note.message);
    if (!saved.saved) {
        // Saved by someone else since (the game, a second Manager, an editor): show what the file
        // holds now, so the player can make the change again over it.
        if (saved.error.starts_with(kPlayerFileChanged)) reread = true;
        std::optional<Elevation> retry;
        if (file_only && saved.error.find("error 5)") != std::string::npos) {
            // The same file over the one this tab read, as administrator.
            const std::string text = player_file_text(*source.schema, *source.manifest, state);
            retry = write_retry(
                source.player_file.lexically_relative(game_).generic_string(), source.player_text,
                [text](const fs::path& copy, std::string& e) { return text.empty() || write_file_atomic(copy, text, e); },
                tr("The settings were not saved"), nullptr);
        }
        failed(tr("The settings were not saved"), saved.error, std::move(retry));
        return false;
    }
    source.state = std::move(state);
    source.player_text = saved.text;
    if (!saved.lists_clean) {
        // The file names the entries that no longer count, so they do not apply; the next save or start removes them.
        failed(tr("anvil.toml was not changed"), saved.error);
        reread = true;
    }
    // Another entry of the id (a conflict, a shadowed copy) reads the same file with its own schema.
    size_t entries = 0;
    for (const mui::PluginSnap& p : plugins_->model.plugins) entries += p.id == id ? 1 : 0;
    if (!values_only || !file_only || !saved.list_edits.empty() || entries != 1) reread = true;
    if (!reread) show_saved_values(source, plugins_->model.plugins[i]);
    return true;
}

// Writes the model's edits. A setting's value and a module's switch are the
// player's choices for a plugin (ADR 0023): the core applies each plugin's
// edits to its state (apply_player_edit), and one save per plugin writes its
// file (save_choices). A plugin's own switch and the opt-ins are lists of
// anvil.toml. A module's switch, a profile and the lists change what loads, so
// the folder is read again after them.
void ManagerApp::apply_edits(const std::vector<mui::Edit>& edits, mui::OnRefusal on_refusal) {
    // The game may have started since the page was drawn (it is checked every 1.5 s): it is then the
    // only writer of anvil.toml and the players' files (ADR 0013 point 6).
    if (edits.empty() || !plugins_) return;
    if (!may_write_now(tr("Nothing changed"))) {
        // A field shows the saved value again, not what was being typed into it.
        for (const mui::Edit& e : edits) {
            setting_texts_.erase(e.plugin + "/" + e.setting);
            setting_edits_.erase(e.plugin + "/" + e.setting);
        }
        return;
    }
    const fs::path toml = game_ / "anvil" / "anvil.toml";
    bool reread = false;
    bool refused = false;
    // By plugin index: its choices with this change's edits, not saved yet.
    struct Working {
        PlayerState state;
        bool values_only = true;  // only values of a plugin without a profile selector changed
        bool changed = false;     // an edit was applied: there is something to save
    };
    std::map<size_t, Working> working;
    const auto begin = [&](size_t i) -> Working& {
        const PluginSource& source = plugins_->sources[i];
        const auto [entry, added] = working.try_emplace(i);
        if (added) {
            entry->second.state = *source.state;
            entry->second.values_only = !source.state->has_selector && !source.state->needs_write();
        }
        return entry->second;
    };
    const auto save = [&](size_t i) {
        const auto entry = working.find(i);
        if (entry == working.end()) return true;
        Working w = std::move(entry->second);
        working.erase(entry);
        return !w.changed || save_choices(i, std::move(w.state), w.values_only, reread);
    };
    // The first refusal is reported; a chain stops there, a reset or an Undo goes on (apply_in_order).
    mui::apply_in_order(edits, on_refusal, [&](const mui::Edit& e) -> std::string {
        const size_t i = plugin_index(e.plugin);
        if (i == SIZE_MAX) return {};
        PluginSource& source = plugins_->sources[i];
        const bool module_switch = e.kind == mui::Edit::Kind::Switch && e.which == mui::Which::On && !e.module.empty();
        // A module of a plugin whose settings.toml cannot be read has only anvil.toml's lists.
        const bool choice = e.kind == mui::Edit::Kind::Setting || (module_switch && source.state.has_value());
        std::string error;
        if (choice) {
            // A field shows the new value, not what was being typed into it.
            setting_texts_.erase(e.plugin + "/" + e.setting);
            setting_edits_.erase(e.plugin + "/" + e.setting);
            if (error = choices_locked(); !error.empty()) {
                if (!refused) show_message(tr("Nothing changed"), error);
                refused = true;
                return error;
            }
            const std::optional<PlayerEdit> edit = player_edit_of(source, e, error);
            if (edit) {
                Working& w = begin(i);
                if (module_switch) w.values_only = false;
                if (apply_player_edit(*source.schema, *source.manifest, w.state, *edit, error)) {
                    w.changed = true;
                    return {};
                }
            }
            if (!refused) failed(tr("The settings were not saved"), error);
            refused = true;
            return error.empty() ? std::string("refused") : error;
        }
        // An opt-in the player takes back while a retired value in the plugin's file still grants it
        // (ADR 0023, point 11): the value leaves the file first, or the next start would grant it again.
        if (e.which != mui::Which::On && !e.on && !e.module.empty() && source.state && source.state->usable &&
            !source.state->grants.empty()) {
            Working& w = begin(i);
            if (drop_grants(w.state, e.module, e.which == mui::Which::Ironman)) w.changed = true;
        }
        // This plugin's choices so far reach the files before its lists change.
        if (!save(i)) {
            refused = true;
            return "refused";
        }
        reread = true;
        if (apply_toml_edit(toml, e, i, error)) return {};
        if (!refused) {
            std::optional<Elevation> retry;
            if (error.find("error 5)") != std::string::npos) {
                // Every switch of this change on anvil.toml as it is now, as administrator;
                // each sets a state, so one that went through before is set again alike.
                retry = write_retry(
                    kPlayerToml, read_text_file(toml, 4u << 20),
                    [this, &edits](const fs::path& copy, std::string& why) {
                        for (const mui::Edit& other : edits) {
                            const size_t k = plugin_index(other.plugin);
                            if (k == SIZE_MAX || other.kind != mui::Edit::Kind::Switch) continue;
                            const bool to_file = other.which == mui::Which::On && !other.module.empty() &&
                                                 plugins_->sources[k].state.has_value();
                            if (!to_file && !apply_toml_edit(copy, other, k, why)) return false;
                        }
                        return true;
                    },
                    tr("anvil.toml was not changed"), nullptr);
            }
            failed(tr("anvil.toml was not changed"), error, std::move(retry));
        }
        refused = true;
        return error.empty() ? std::string("refused") : error;
    });
    while (!working.empty()) save(working.begin()->first);
    if (reread) refresh();
}

bool ManagerApp::apply_toml_edit(const fs::path& toml, const mui::Edit& e, size_t i, std::string& error) {
    if (e.which != mui::Which::On) {
        return set_plugin_listed(toml, e.which == mui::Which::Ironman ? "allow_ironman" : "allow_multiplayer", e.key(), e.on, error);
    }
    if (e.module.empty()) return set_plugin_listed(toml, "disabled_plugins", e.plugin, !e.on, error);
    // Two mods with one plugin id (a conflict) are two entries, and only one of
    // them may declare the module: its default is the one that counts.
    const mui::ModuleSnap* mod = nullptr;
    for (size_t k = i; k < plugins_->model.plugins.size() && mod == nullptr; ++k) {
        if (plugins_->model.plugins[k].id == e.plugin) mod = mui::find_module(plugins_->model.plugins[k], e.module);
    }
    const bool by_default = mod == nullptr || mod->default_on;
    // On: out of disabled_modules, and into enabled_modules when it is off by default. Off: the reverse.
    if (e.on) {
        return set_plugin_listed(toml, "disabled_modules", e.key(), false, error) &&
               (by_default || set_plugin_listed(toml, "enabled_modules", e.key(), true, error));
    }
    return by_default ? set_plugin_listed(toml, "disabled_modules", e.key(), true, error)
                      : set_plugin_listed(toml, "enabled_modules", e.key(), false, error);
}

void ManagerApp::ask_remove(const std::string& folder) {
    mui::Confirm c;
    c.title = tr("Remove the plugin");
    c.button = tr("Remove");
    c.lines.push_back(trf("Remove the folder {0}? Its settings and data in anvil/data stay.", {"anvil/plugins/" + folder}));
    c.action = [this, folder] {
        // The game may have started since the page was drawn (it is checked every 1.5 s).
        if (!may_write_now(tr("Nothing changed"))) return;
        std::string error;
        bool denied = false;
        if (!remove_plugin_folder(game_, folder, package_->standard_plugins, error, &denied)) {
            std::optional<Elevation> retry;
            if (denied) {
                Elevation e;
                e.step.kind = ElevatedStep::Kind::RemovePlugin;
                e.step.game = game_;
                e.step.plugin_folder = folder;
                e.what = tr("The plugin was not removed");
                retry = std::move(e);
            }
            failed(tr("The plugin was not removed"), error, std::move(retry));
        }
        refresh();
    };
    plugins_tab_.ask(std::move(c));
}

}  // namespace anvil::manager
