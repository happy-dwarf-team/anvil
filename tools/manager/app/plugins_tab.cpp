// The Manager's Plugins tab (ADR 0013, docs/ui-guidelines.md §5). The overlay
// draws the same tab: src/ui/plugins_view.cpp draws the list and the detail
// from the shared view model (src/ui/plugin_model.hpp). This file is the
// Manager's host for it: it reads the folder, edits values with the settings
// schema, writes anvil.toml and the players' settings files, and adds what only
// the Manager says (authors, problems, catalog updates, Remove).
#include "core/anvil_toml_edit.hpp"
#include "core/crash_history.hpp"
#include "core/retired_move.hpp"
#include "core/log.hpp"
#include "core/trusted_list.hpp"
#include "core/withdrawn_kept.hpp"
#include "i18n/translate.hpp"
#include "manager_app.hpp"
#include "mods.hpp"
#include "platform.hpp"
#include "ui.hpp"
#include "ui/list_origin.hpp"
#include "ui/plugin_widgets.hpp"
#include "ui/plugins_view.hpp"

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include <algorithm>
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

// What a plugin from a mod waits for, or does, in the player's words.
std::string mod_state_text(const cli::GameReport& report, const cli::GameModPlugin& p) {
    if (p.state == ModPluginState::Approved) {
        const PlannedPlugin* planned = cli::planned(report, p);
        if (planned == nullptr || planned->loads()) return tr("approved: loads");
        const i18n::Message& why = planned->why;
        return trf("approved, but {0}", {i18n::text(why.code == "from_mod" && why.args.size() == 3 ? why.args[2] : why)});
    }
    if (p.state == ModPluginState::UpdatePending) return trf("An update to {0} waits for your approval; the approved {1} loads.", {p.version, p.approved_version});
    if (p.state == ModPluginState::Pending) return tr("waits for approval: does not load");
    if (p.state == ModPluginState::Conflict) return tr("conflict: does not load");
    if (p.state == ModPluginState::Shadowed) return tr("a plugin in anvil/plugins has this id and loads instead");
    return tr("cannot be approved: does not load");
}

namespace {

std::span<const cli::Problem> problems_shown(const cli::CheckReport& report) {
    const std::span<const cli::Problem> all(report.problems);
    return report.exe_build.empty() ? all.first(std::min<size_t>(all.size(), 1)) : all;
}

// A setting's value as the player reads it.
std::string shown_value(const Setting& setting, const SettingValue& value) {
    switch (setting.type) {
        case SettingType::Bool: return value.integer != 0 ? tr("on") : tr("off");
        case SettingType::Enum: {
            const auto i = static_cast<size_t>(value.integer);
            return i < setting.options.size() ? (setting.options[i].label.empty() ? setting.options[i].name : setting.options[i].label)
                                              : std::string("?");
        }
        case SettingType::Key: return value.integer == 0 ? std::string(tr("no key")) : key_name(value.integer);
        case SettingType::String: return value.text;
        default: return setting_toml(setting, value);
    }
}

}  // namespace

// The Manager as the host of the shared Plugins tab.
struct ManagerApp::PluginsHost final : mui::PluginsHost {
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
        if (value == value_text(setting, setting.default_value)) return manager::shown_value(setting, setting.default_value);
        if (s < src.values.size() && value == value_text(setting, src.values[s])) return manager::shown_value(setting, src.values[s]);
        return value;
    }

    bool has_header_buttons(size_t i) const override {
        return app.plugins_->model.plugins[i].origin == mui::Origin::Own && !source(i).folder.empty();
    }
    float header_buttons_width(size_t) const override { return mui::button_width(tr("Remove...")); }
    void draw_header_buttons(size_t i) override {
        if (ImGui::Button(tr("Remove..."))) app.ask_remove(source(i).folder);
    }

    void draw_facts(size_t i) override {
        const PluginSource& src = source(i);
        const std::string authors = src.manifest ? join(src.manifest->authors) : std::string();
        if (src.mod == nullptr) {
            // Who made it; the id for authors and bug reports.
            if (src.manifest) weak_wrapped(authors.empty() ? trf("id {0}", {src.manifest->id}) : trf("id {0}, by {1}", {src.manifest->id, authors}));
            return;
        }
        // "by {authors} · from the mod {mod}", then the approval line (design §15, "The detail").
        const cli::GameModPlugin& m = *src.mod;
        weak_wrapped(mui::prompt_byline(authors, m.mod));
        if (!m.approved_hash.empty() && m.state != ModPluginState::Pending) {
            const mui::PluginSnap& p = app.plugins_->model.plugins[i];
            mui::approval_line(m.approved_date.substr(0, 10), p.approved != p.approved_in_effect || m.copy_missing,
                               m.approved_by == "list");
        }
    }

    void draw_approval(size_t i) override {
        if (source(i).mod != nullptr) app.draw_mod_approval(i);
    }

    void open_link(const std::string& url) override { open_url(url); }

    // The team's warnings (design §15, "The detail").
    bool can_revoke(size_t i) const override { return source(i).mod != nullptr && !source(i).mod->approved_hash.empty(); }
    void ask_revoke(size_t i) override { app.ask_revoke(i); }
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
    void draw_revoked(size_t i) override {
        const mui::PluginSnap& p = app.plugins_->model.plugins[i];
        // The offer after the player approved a listed version with the opt-in off (design §14).
        if (!app.offer_id_.empty() && app.offer_id_ == p.id && p.origin == mui::Origin::FromMod) {
            switch (mui::draw_approved_offer(p.name, app.offer_version_, p.name, false)) {
            case mui::OfferAnswer::TurnOn:
                app.offer_id_.clear();
                app.plugins_tab_.ask(mui::list_on_confirm());
                break;
            case mui::OfferAnswer::NotNow: app.offer_id_.clear(); break;
            case mui::OfferAnswer::None: break;
            }
        }
        if (app.revoked_entry_.empty() || app.revoked_entry_ != mui::entry_key(app.plugins_->model, i)) return;
        mui::banner("revoked", Tone::Good, trf("{0} revoked. It won't load from the next start.", {app.revoked_name_}));
    }

    // The From mods section page (design §15): Approve from the team's list.
    std::optional<mui::ListOptIn> list_opt_in() const override {
        const cli::GameReport& report = *app.snapshot_->report;
        mui::ListOptIn o;
        o.on = report.choices.anvil_toml.trusted_list;
        std::set<std::string> mods;
        for (const cli::GameModPlugin& m : report.mod_plugins) {
            mods.insert(m.mod);
            if (!m.approved_hash.empty() && m.approved_by == "list") ++o.approved;
        }
        o.mods = mods.size();
        // The copy of the team's list in use (ADR 0016 point 30, design §15), always shown.
        const TeamListLine line = team_list_line(app.team_list_, app.shown_now(), ANVIL_VERSION);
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
        for (const PlannedRetiredMove& move : writes.retired) {
            wrapped(trf("The next start first turns the old settings of {0} into module switches in anvil.toml.", {move.plugin}));
        }
        if (!writes.remove.empty()) wrapped(tr("The next start first removes approved copies that are no longer approved."));
        end_banner(Tone::Info);
    }
    if (snapshot_->installation && !snapshot_->installation->installed()) {
        banner("not-installed", Tone::Warn, tr("version.dll is not Anvil's or missing: nothing below loads until Anvil is installed."));
    }
    if (running_) banner("running", Tone::Warn, tr("The game is running: change plugins in the game's overlay, or here after it closes."));

    PluginsHost host(*this);
    const mui::Snapshot& model = plugins_->model;
    // What waits for the player shows from anywhere (ui-guidelines §5, "Plugins from mods").
    // A fetch refused for a newer `schema`: what the copy in hand cannot warn about (design §15).
    if (trusted::run_copies().newer_schema_seen()) mui::draw_schema_line(mui::newest_date(*trusted::run_copies().freshest()));
    plugins_tab_.draw_needs_look(model);
    // What the team's list did at this start, and its offer (design §15).
    mui::ListNews news;
    for (const ListApproved& a : list_approved_) news.approved.push_back(a.id);
    news.failed = report->choices.anvil_toml.trusted_list && !optin_error_.empty();
    plugins_tab_.draw_list_lines(model, host, news);
    plugins_tab_.draw_pending(model, host);
    ImGui::Spacing();
    plugins_tab_.draw_panes(model, host);
}

void ManagerApp::draw_plugins_confirm() {
    PluginsHost host(*this);
    plugins_tab_.draw_confirm(host);
}

void ManagerApp::draw_setting_control(size_t i, size_t s, bool disabled) {
    PluginSource& source = plugins_->sources[i];
    if (!source.schema) return;
    const Setting& setting = source.schema->settings[s];
    // ADR 0015: with a profile selector the control shows the next start's
    // value and a change goes through the model, which switches to Custom.
    const bool profiled = plugins_->model.plugins[i].profile.active();
    SettingValue next_value = profiled ? next_values(source)[s] : SettingValue{};
    SettingValue& value = profiled ? next_value : source.values[s];
    const mui::SettingSnap& snap = plugins_->model.plugins[i].settings[s];
    std::string& text = setting_texts_[plugins_->model.plugins[i].id + "/" + setting.name];
    if (text.empty()) text = setting.type == SettingType::Key ? (value.integer == 0 ? std::string() : key_name(value.integer)) : value.text;
    (void)disabled;  // the shared row disables the control
    bool commit = false;
    switch (setting.type) {
        case SettingType::Bool: {
            // A yes/no setting acts at once, so it is a toggle, its label after it.
            const bool on = value.integer != 0;
            if (::anvil::ui::toggle("##bool", on, nullptr, false, true)) {
                value.integer = on ? 0 : 1;
                commit = true;
            }
            ::anvil::ui::setting_label(snap.label);
            break;
        }
        case SettingType::Int: {
            const int64_t step = setting.step ? setting.step->integer : 1;
            const bool changed = ImGui::InputScalar(snap.label.c_str(), ImGuiDataType_S64, &value.integer, &step);
            if (setting.min) value.integer = std::max(value.integer, setting.min->integer);
            if (setting.max) value.integer = std::min(value.integer, setting.max->integer);
            commit = (changed && !ImGui::IsItemActive()) || ImGui::IsItemDeactivatedAfterEdit();
            break;
        }
        case SettingType::Float: {
            const double step = setting.step ? setting.step->real : 0.0;
            const bool changed = ImGui::InputDouble(snap.label.c_str(), &value.real, step, step * 10, "%.4g");
            if (setting.min) value.real = std::max(value.real, setting.min->real);
            if (setting.max) value.real = std::min(value.real, setting.max->real);
            commit = (changed && !ImGui::IsItemActive()) || ImGui::IsItemDeactivatedAfterEdit();
            break;
        }
        case SettingType::Enum: {
            const auto index = static_cast<size_t>(value.integer);
            const auto option_label = [&](size_t k) {
                if (setting.profile_selector) return mui::profile_option_label(plugins_->model.plugins[i], setting.options[k].name,
                                                                               plugin_text(source.manifest->folder, setting.options[k].label));
                return plugin_text(source.manifest->folder, setting.options[k].label);
            };
            const std::string current = index < setting.options.size() ? option_label(index) : "?";
            if (ImGui::BeginCombo(snap.label.c_str(), current.c_str())) {
                for (size_t k = 0; k < setting.options.size(); ++k) {
                    if (ImGui::Selectable(option_label(k).c_str(), k == index)) {
                        value.integer = static_cast<int64_t>(k);
                        commit = true;
                    }
                }
                ImGui::EndCombo();
            }
            break;
        }
        case SettingType::String:
            ImGui::InputText(snap.label.c_str(), &text);
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                value.text = text;
                commit = true;
            }
            break;
        case SettingType::Key:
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
    if (commit && profiled) {
        apply_edits(mui::set_setting(plugins_->model.plugins[i], setting.name, value_text(setting, value)), mui::OnRefusal::Stop);
    } else if (commit) {
        save_plugin_settings(i);
    }
}

void ManagerApp::draw_mod_approval(size_t i) {
    const PluginSource& src = plugins_->sources[i];
    const cli::GameModPlugin& m = *src.mod;
    mui::ModApproval a;
    const cli::GameReport& report = *snapshot_->report;
    const PlannedPlugin* planned = cli::planned(report, m);
    const bool waits = m.state == ModPluginState::Pending || m.state == ModPluginState::UpdatePending;
    a.shown = !(m.state == ModPluginState::Approved && planned != nullptr && planned->loads());
    a.tone = waits || m.state == ModPluginState::Conflict ? Tone::Warn : Tone::Bad;
    a.state = waits ? mui::waits_text(m.state == ModPluginState::UpdatePending ? m.version : std::string(), m.approved_version)
                    : mod_state_text(report, m);
    // Waiting: the state says what the reason would (the version that waits, the one that loads).
    if (a.shown && !waits) a.details.push_back(m.why.empty() ? m.reason : i18n::text(m.why));
    if (!m.others.empty()) a.details.push_back(trf("Other mods with this id: {0}", {join(m.others)}));
    for (const cli::Problem& problem : problems_shown(m.offered())) a.details.push_back(problem.message);
    a.can_approve = can_approve_shown(m);
    // A warned plugin's Revoke... is the danger button under its origin card (draw_warning).
    a.can_revoke = !m.approved_hash.empty() && mui::warned_origin(plugins_->model.plugins[i]) == nullptr;
    a.disabled = read_only();
    switch (mui::draw_mod_approval(a)) {
    case mui::ModAction::Approve:
        approve_ = m;
        approve_ack_ = false;
        open_approve_ = true;
        break;
    case mui::ModAction::Revoke: ask_revoke(i); break;
    case mui::ModAction::None: break;
    }
}

void ManagerApp::ask_revoke(size_t i) {
    const cli::GameModPlugin& m = *plugins_->sources[i].mod;
    const mui::PluginSnap& p = plugins_->model.plugins[i];
    const std::vector<std::string> needed_by = mui::view(plugins_->model, p).needed_by;
    // A revocation of a version the team does not warn about is the player's refusal: the list
    // does not approve the plugin from this mod again (ADR 0016 point 19). One from a warning
    // records nothing.
    const bool declined = mui::warned_origin(p) == nullptr;
    mui::Confirm c;
    c.title = trf("Revoke {0}?", {p.name});
    c.button = tr("Revoke");
    c.style = ActStyle::Danger;
    c.lines = {mui::revoke_question(plugins_->model, needed_by)};
    if (declined && snapshot_->report->choices.anvil_toml.trusted_list) {
        c.notes = {tr("The team's list won't approve it again until you do.")};
    }
    c.action = [this, m, declined, key = mui::entry_key(plugins_->model, i), name = p.name] {
        // The game may have started since the page was drawn: it has this copy loaded.
        if (game_running(game_)) {
            running_ = true;
            show_message(tr("Nothing changed"), tr("EU4 is running from this folder. Close it first."));
            return;
        }
        std::string error;
        bool denied = false;
        if (!revoke_shown_plugin(game_, m, error, declined, &denied)) {
            std::optional<Elevation> retry;
            if (denied) {
                Elevation e;
                e.step.kind = ElevatedStep::Kind::Revoke;
                e.step.game = game_;
                e.step.plugin_id = m.id;
                e.step.mod = m.descriptor;
                e.step.mod_name = m.mod;
                e.step.declined = declined;
                e.what = tr("The approval was not revoked");
                e.done = [this, key, name](const ElevatedResult&) {
                    revoked_entry_ = key;
                    revoked_name_ = name;
                };
                retry = std::move(e);
            }
            failed(tr("The approval was not revoked"), error, std::move(retry));
        } else {
            revoked_entry_ = key;
            revoked_name_ = name;
        }
        refresh();
    };
    plugins_tab_.ask(std::move(c));
}

void ManagerApp::keep_withdrawn(const std::string& hash) {
    // The game writes the file while it runs (one writer, design §15): the overlay offers it there.
    if (game_running(game_)) {
        running_ = true;
        show_message(tr("Nothing changed"), tr("EU4 is running from this folder. Close it first."));
        return;
    }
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

void ManagerApp::save_plugin_settings(size_t i) {
    PluginSource& source = plugins_->sources[i];
    mui::PluginSnap& p = plugins_->model.plugins[i];
    for (const Setting& setting : source.schema->settings) {
        if (const std::string why = check_setting_value(setting, source.values[setting.id]); !why.empty()) {
            show_message(tr("Not saved"), p.settings[setting.id].label + ": " + why);
            return;
        }
    }
    std::string error;
    // Written only if the file is still the one this tab read: a save by the
    // game, a second Manager or an editor since then is not undone.
    if (!write_player_settings(*source.schema, source.values, source.player_file, error, &source.player_text)) {
        // Saved by someone else since: show what the file holds now, so the
        // player can make the change again over it.
        if (error.starts_with(kPlayerFileChanged)) {
            for (size_t k = 0; k < plugins_->sources.size(); ++k) {
                if (plugins_->model.plugins[k].id == p.id) reread_player_settings(plugins_->sources[k], plugins_->model.plugins[k]);
            }
        }
        std::optional<Elevation> retry;
        if (error.find("error 5)") != std::string::npos) {
            // The same write over the file as this tab read it, as administrator.
            const std::string target = source.player_file.lexically_relative(game_).generic_string();
            retry = write_retry(
                target, source.player_text,
                [&source](const fs::path& copy, std::string& e) {
                    return write_player_settings(*source.schema, source.values, copy, e, &source.player_text);
                },
                tr("The settings were not saved"), [this, id = p.id](const ElevatedResult&) { reread_settings_of(id); });
        }
        failed(tr("The settings were not saved"), error, std::move(retry));
        return;
    }
    reread_settings_of(p.id);
}

void ManagerApp::reread_settings_of(const std::string& id) {
    // Every entry of its id (each reads the same file with its own schema) shows
    // what the file holds now, and remembers it for the next save.
    if (!plugins_) return;
    for (size_t k = 0; k < plugins_->sources.size(); ++k) {
        if (plugins_->model.plugins[k].id == id) reread_player_settings(plugins_->sources[k], plugins_->model.plugins[k]);
    }
}

// Writes the model's edits: switches and opt-ins to anvil.toml, settings to
// the players' files. Switches change what loads, so the folder is read again.
void ManagerApp::apply_edits(const std::vector<mui::Edit>& edits, mui::OnRefusal on_refusal) {
    if (edits.empty() || !plugins_ || read_only()) return;
    const fs::path toml = game_ / "anvil" / "anvil.toml";
    bool switches = false;
    bool refused = false;
    std::vector<size_t> settings;
    std::string error;
    std::set<std::string> moved;
    for (const mui::Edit& e : edits) {
        const size_t i = plugin_index(e.plugin);
        if (i == SIZE_MAX) continue;
        bool ok = true;
        // The next start would first move this plugin's retired settings into
        // anvil.toml (ADR 0013, point 4) and undo a switch saved before it:
        // the move is made now, as that start would make it (ADR 0014),
        // from the files as they are now (a setting saved since the folder
        // was read stays). A move the next start would make again stops the
        // switch: anvil.toml not written, or the player's file not written and
        // the record of moved retired settings not either.
        const char* move_failed = nullptr;
        if (e.kind == mui::Edit::Kind::Switch && snapshot_->report && moved.insert(e.plugin).second) {
            for (const PlannedRetiredMove& m : snapshot_->report->plan.writes.retired) {
                if (m.plugin != e.plugin) continue;
                switches = true;  // anvil.toml or the player's file changed: read the folder again
                bool written = true;
                bool settled = true;
                for (const RetiredMoveNote& note : carry_out_retired_move_now(m, toml, &written, &settled)) {
                    if (settled || note.level != ANVIL_LOG_WARNING || move_failed != nullptr) continue;
                    move_failed = written ? tr("The settings were not saved") : tr("anvil.toml was not changed");
                    error = note.message;
                }
            }
        }
        if (move_failed != nullptr) {
            failed(move_failed, error);
            break;
        }
        if (e.kind == mui::Edit::Kind::Setting || e.kind == mui::Edit::Kind::ToCustom) {
            ok = apply_setting_edit(plugins_->sources[i], e, error);
            setting_texts_.erase(e.plugin + "/" + e.setting);  // a string or key field shows the new value
            if (ok && std::find(settings.begin(), settings.end(), i) == settings.end()) settings.push_back(i);
            // ADR 0015: the selector decides the modules' switches too, so the folder is read again.
            if (plugins_->model.plugins[i].profile.active()) switches = true;
        } else {
            switches = true;
            ok = apply_toml_edit(toml, e, i, error);
        }
        if (!ok) {
            // The first refusal is reported; a chain stops there, a reset or an Undo goes on.
            if (!refused) {
                const bool setting = e.kind == mui::Edit::Kind::Setting;
                std::optional<Elevation> retry;
                if (!setting && error.find("error 5)") != std::string::npos) {
                    // Every switch of this change on anvil.toml as it is now, as administrator;
                    // each sets a state, so one that went through before is set again alike.
                    retry = write_retry(
                        kPlayerToml, read_text_file(toml, 4u << 20),
                        [this, &edits](const fs::path& copy, std::string& why) {
                            for (const mui::Edit& other : edits) {
                                const size_t k = plugin_index(other.plugin);
                                const bool to_toml = other.kind != mui::Edit::Kind::Setting && other.kind != mui::Edit::Kind::ToCustom;
                                if (k != SIZE_MAX && to_toml && !apply_toml_edit(copy, other, k, why)) return false;
                            }
                            return true;
                        },
                        tr("anvil.toml was not changed"), nullptr);
                }
                failed(setting ? tr("The settings were not saved") : tr("anvil.toml was not changed"), error, std::move(retry));
            }
            refused = true;
            if (on_refusal == mui::OnRefusal::Stop) break;
        }
    }
    for (const size_t i : settings) save_plugin_settings(i);
    if (switches) refresh();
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
        if (game_running(game_)) {
            running_ = true;
            show_message(tr("Nothing changed"), tr("EU4 is running from this folder. Close it first."));
            return;
        }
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
