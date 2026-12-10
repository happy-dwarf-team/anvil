// The Anvil update on Overview (docs/ui-design-system.md, "Update card"): the
// card under the headline while the game folder has an Anvil of another
// version than this Manager carries. It says what is new, what the update
// writes and keeps, and whether the player's plugins say they work with the
// carried version; the update runs on a worker, one step of the install plan
// at a time, so the card, the window's title and its taskbar button show
// where it is.
#include "core/log.hpp"
#include "core/manifest.hpp"
#include "core/semver.hpp"
#include "game.hpp"
#include "i18n/message.hpp"
#include "i18n/translate.hpp"
#include "manager_app.hpp"
#include "net/release_check.hpp"
#include "platform.hpp"
#include "ui.hpp"
#include "update_card_parts.hpp"
#include "ui/whats_new.hpp"

#include <imgui.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <string_view>

namespace anvil::manager {

namespace fs = std::filesystem;
namespace mui = anvil::ui;
using namespace ui;
using i18n::tr;
using i18n::trf;
using i18n::trn;
using ::anvil::ui::kText;
using ::anvil::ui::kTextDim;
using ::anvil::ui::kTextWeak;
using namespace card;

const char* step_text(Step::Kind kind) {
    switch (kind) {
    case Step::Kind::Write: return tr("write {0}");
    case Step::Kind::CopyManager: return tr("copy the Manager to {0}");
    case Step::Kind::Remove: return tr("remove {0}");
    case Step::Kind::RemoveTree: return tr("remove the folder {0}");
    case Step::Kind::RemoveIfEmpty: return tr("remove {0} if empty");
    case Step::Kind::RemoveManager: return tr("remove {0}");
    case Step::Kind::Move: return tr("move {0} to {1}");
    }
    return "";
}

// What the worker shares with the card: the counts, then the result.
struct ManagerApp::UpdateProgress {
    std::mutex mutex;
    UpdateCounts counts;
    bool finished = false;
    ApplyResult result;
    bool intact = false;  // the files read again after the last step are the package's
};

namespace {

// The "New in" points shown on the card; "All changes" opens the release page.
constexpr size_t kNewInPoints = 3;

// What a step of the install plan updates, as the card's steps count it.
enum class Part { Plugin, File, Manager, Dll };

// `plugin` is the folder of a plugin that comes with Anvil, for Part::Plugin:
// anvil/plugins/<id>/... (and anvil/versions/<version>/plugins/<id>/... in the
// layout of ADR 0026).
Part part_of(const Step& step, const std::vector<std::string>& standard, std::string& plugin) {
    if (step.kind == Step::Kind::CopyManager || step.kind == Step::Kind::RemoveManager) return Part::Manager;
    if (step.path == "version.dll") return Part::Dll;
    const size_t at = step.path.starts_with("anvil/") ? step.path.find("plugins/") : std::string::npos;
    if (at != std::string::npos) {
        const size_t begin = at + std::string_view("plugins/").size();
        const size_t end = step.path.find('/', begin);
        if (end != std::string::npos) {
            const std::string id = step.path.substr(begin, end - begin);
            if (std::find(standard.begin(), standard.end(), id) != standard.end()) {
                plugin = id;
                return Part::Plugin;
            }
        }
    }
    return Part::File;
}

}  // namespace

ManagerApp::UpdateView ManagerApp::update_view() const {
    UpdateView view;
    if (!package_ || !snapshot_ || !snapshot_->installation) return view;
    view.to = package_->version;
    if (screenshot_ && !screenshot_->update.empty()) {
        // Made-up versions around the newest notes the package carries (Screenshot::update).
        const std::vector<mui::ReleaseNotes>& releases = package_releases(*package_);
        const std::string carried = releases.empty() ? package_->version : releases.front().version;
        std::optional<Version> other = Version::parse(carried);
        if (!other) return view;
        view.to = carried;
        const std::string& state = screenshot_->update;
        if (state == "newer") {
            ++other->minor;
        } else if (other->minor > 0) {
            --other->minor;
        } else if (other->major > 0) {
            --other->major;
        }
        other->patch = 0;
        other->prerelease.clear();
        view.from = other->to_string();
        if (state.starts_with("pin-")) {
            const std::optional<update::Pin> pin = shown_pin();
            if (!pin) return view;
            if (state == "pin-newer") {
                view.state = UpdateState::Newer;
                view.from = pin->version;
                view.to = carried;
                return view;
            }
            view.pin = true;
            view.from = carried;
            view.to = pin->version;
            view.state = state == "pin-ready"             ? UpdateState::Ready
                         : state == "pin-running"         ? UpdateState::Running
                         : state == "pin-cancelled"       ? UpdateState::Cancelled
                         : state.starts_with("pin-failed") ? UpdateState::Failed
                         : state == "pin-done"            ? UpdateState::Done
                                                          : UpdateState::None;
            return view;
        }
        view.state = state == "ready"     ? UpdateState::Ready
                     : state == "blocked" ? UpdateState::Blocked
                     : state == "running" ? UpdateState::Running
                     : state == "done"    ? UpdateState::Done
                     : state == "newer"   ? UpdateState::Newer
                     : state == "later"   ? UpdateState::Later
                                          : UpdateState::None;
        return view;
    }
    if (pin_run_) {
        view.state = UpdateState::Running;
        view.pin = true;
        view.from = pin_run_->from;
        view.to = pin_run_->to;
        return view;
    }
    if (update_run_) {
        view.state = UpdateState::Running;
        view.from = update_run_->from;
        return view;
    }
    if (pin_end_.state != UpdateState::None) {
        const Installation& inst = *snapshot_->installation;
        view.state = pin_end_.state;
        view.pin = true;
        view.to = pin_end_.to;
        // A Manager the update started knows the version before from current.toml.
        view.from = !pin_end_.from.empty()          ? pin_end_.from
                    : !inst.previous_version.empty() ? inst.previous_version
                                                     : relaunched_.updated_from;
        return view;
    }
    if (!update_done_from_.empty()) {
        view.state = UpdateState::Done;
        view.from = update_done_from_;
        return view;
    }
    const Installation& inst = *snapshot_->installation;
    // The pinned release, newer than the installed Anvil and than the carried one, in a folder
    // of ADR 0026's layout (a folder before it takes the carried Anvil first, which moves it).
    if (const update::Pin* pin = pin_offer();
        pin != nullptr && inst.installed() && !inst.current_version.empty() && inst.legacy.empty() &&
        pin->version != inst.rolled_back_from && update::pin_is_newer(*pin, inst.dll_version) && update::pin_is_newer(*pin, view.to)) {
        view.pin = true;
        view.from = inst.dll_version;
        view.to = pin->version;
        view.state = settings_.update_not_now == pin->version ? UpdateState::Later
                     : running_                                ? UpdateState::Blocked
                                                               : UpdateState::Ready;
        return view;
    }
    // A replace of a legacy patch that was interrupted is the install banner's to finish. A version
    // that failed to start here is the rollback card's to offer again.
    if (inst.dll != Installation::Dll::Anvil || inst.dll_version == view.to || !inst.legacy.empty() ||
        view.to == inst.rolled_back_from) {
        return view;
    }
    view.from = inst.dll_version;
    const std::optional<Version> installed = Version::parse(view.from);
    const std::optional<Version> carried = Version::parse(view.to);
    if (installed && carried && *carried < *installed) {
        view.state = UpdateState::Newer;
    } else if (settings_.update_not_now == view.to) {
        view.state = UpdateState::Later;
    } else if (running_) {
        view.state = UpdateState::Blocked;
    } else {
        view.state = UpdateState::Ready;
    }
    return view;
}

const ManagerApp::UpdateFacts& ManagerApp::update_facts(const UpdateView& view) {
    if (update_facts_ && update_facts_->generation == snapshot_generation_ && update_facts_->from == view.from &&
        update_facts_->to == view.to && update_facts_->pin == view.pin) {
        return *update_facts_;
    }
    UpdateFacts facts;
    facts.generation = snapshot_generation_;
    facts.from = view.from;
    facts.to = view.to;
    facts.pin = view.pin;
    const Installation& inst = *snapshot_->installation;
    if (!view.pin) {
        for (const Step& step : plan_install(*package_, inst, game_, exe_, false).steps) {
            facts.changes.push_back(i18n::format(step_text(step.kind), {step.path, step.to}));
        }
    }
    // The player's plugins and whether each says it works with `to`: a plugin.toml that
    // reads and whose `anvil` range, if any, holds `to`. A broken one says nothing.
    const std::optional<Version> to = Version::parse(view.to);
    const auto fits = [&](const ManifestResult& m) {
        if (m.anvil_requirement || !m.manifest) return false;
        return !m.manifest->anvil || !to || m.manifest->anvil->matches(*to);
    };
    if (snapshot_->report) {
        const std::vector<std::string>& standard = package_->standard_plugins;
        for (const cli::GamePlugin& p : snapshot_->report->plugins) {
            // As the Plugins model tells them apart (plugins_snapshot.cpp): by id, and by folder.
            const auto listed = [&](const std::string& name) { return std::find(standard.begin(), standard.end(), name) != standard.end(); };
            if (listed(p.report.plugin) || listed(p.folder)) continue;
            ++facts.own;
            const ManifestResult m = load_manifest(game_ / "anvil" / "plugins" / fs::path(widen(p.folder)));
            if (!fits(m)) facts.misfits.push_back(p.folder);
        }
        for (const cli::GameModPlugin& p : snapshot_->report->mod_plugins) {
            ++facts.own;
            if (!fits(load_manifest(fs::path(widen(p.folder))))) facts.misfits.push_back(p.id);
        }
    }
    if (!view.pin) {
        facts.notes = mui::notes_between(package_releases(*package_), view.from, view.to);
    } else if (const std::optional<update::Pin> pin = shown_pin(); pin && pin->version == view.to) {
        facts.notes = update::notes_for(*pin, i18n::language_code(i18n::language()));
    }
    update_facts_ = std::move(facts);
    return *update_facts_;
}

ManagerApp::UpdateCounts ManagerApp::update_counts() const {
    if (screenshot_ && !screenshot_->update.empty()) {
        // A run halfway through the plugins, for the screenshot of the running state.
        UpdateCounts counts;
        counts.plugins = package_ ? std::max<size_t>(package_->standard_plugins.size(), 2) : 8;
        counts.plugins_done = counts.plugins * 5 / 8;
        counts.files = 3;
        counts.manager = counts.dll = true;
        counts.files_done = counts.files;
        counts.steps = counts.files + counts.plugins * 3 + 2;
        counts.done = counts.files + counts.plugins_done * 3;
        counts.now = static_cast<int>(Part::Plugin);
        return counts;
    }
    if (!update_run_) return {};
    std::lock_guard lock(update_run_->progress->mutex);
    return update_run_->progress->counts;
}

void ManagerApp::draw_update_card(const UpdateView& view) {
    const UpdateFacts& facts = update_facts(view);
    const float px = ImGui::GetFontSize() / mui::kBodyPx;
    ImGui::Spacing();
    if (view.pin) {
        draw_pin_card(view, facts);
        ImGui::Spacing();
        return;
    }
    switch (view.state) {
    case UpdateState::None:
    case UpdateState::Later:
    case UpdateState::Cancelled:
    case UpdateState::Failed:
        return;
    case UpdateState::Ready:
    case UpdateState::Blocked: {
        begin_edge_card("update", mui::with_alpha(mui::kEmber, 0.65f));
        title_with_tag(trf("Update Anvil to {0}", {view.to}), view.from + " → " + view.to, false);
        weak_wrapped(trf("The game folder has Anvil {0}. This Manager carries {1}.", {view.from, view.to}));
        ImGui::Dummy(ImVec2(0, std::round(6 * px)));
        // Two columns while the page is wide enough, else one under the other.
        const bool two = ImGui::GetContentRegionAvail().x > ImGui::GetFontSize() * 34.0f;
        const auto new_in = [&] {
            ::anvil::ui::strong(trf("New in {0}", {view.to}).c_str());
            if (facts.notes.empty()) weak_wrapped(tr("This release has no notes for players."));
            for (size_t i = 0; i < facts.notes.size() && i < kNewInPoints; ++i) bullet(facts.notes[i]);
            if (text_button(tr("All changes"))) open_url(std::string(net::kReleasesUrl) + "/tag/v" + view.to);
        };
        const auto what = [&] {
            ::anvil::ui::strong(tr("What the update does"));
            const auto standard = static_cast<long long>(package_->standard_plugins.size());
            bullet(trn("Replaces version.dll, the Manager in the game folder and the {0} plugin that comes with Anvil.|"
                       "Replaces version.dll, the Manager in the game folder and the {0} plugins that come with Anvil.",
                       standard));
            bullet(facts.own == 0 ? std::string(tr("Keeps your settings, your approvals and anvil.toml."))
                                  : trn("Keeps your {0} plugin, its settings, your approvals and anvil.toml.|"
                                        "Keeps your {0} plugins, their settings, your approvals and anvil.toml.",
                                        static_cast<long long>(facts.own)));
            if (facts.own > 0 && facts.misfits.empty()) {
                state_row(mui::Glyph::On, trn("Your {0} plugin says it works with Anvil {1}.|All {0} of your plugins say they work with Anvil {1}.",
                                              static_cast<long long>(facts.own), {view.to}));
            } else if (!facts.misfits.empty()) {
                state_row(mui::Glyph::Attention,
                          trn("{0} of your plugins doesn't say it works with Anvil {1}: {2}. It may not load after the update.|"
                              "{0} of your plugins don't say they work with Anvil {1}: {2}. They may not load after the update.",
                              static_cast<long long>(facts.misfits.size()), {view.to, join(facts.misfits)}),
                          kWarn);
            }
        };
        if (two && ImGui::BeginTable("update-columns", 2, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_PadOuterX)) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            new_in();
            ImGui::TableNextColumn();
            what();
            ImGui::EndTable();
        } else {
            new_in();
            ImGui::Spacing();
            what();
        }
        ImGui::Dummy(ImVec2(0, std::round(6 * px)));
        const bool blocked = view.state == UpdateState::Blocked;
        if (blocked) state_row(mui::Glyph::Attention, tr("EU4 is running from this folder. Close the game, then update."), kWarn);
        ImGui::BeginDisabled(blocked || read_only());
        if (primary_button((trf("Update to {0}", {view.to}) + "###update").c_str())) start_update();
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (::anvil::ui::ghost_button(tr("Not now"))) update_not_now(view.to);
        weak_wrapped(blocked ? trf("The running game keeps Anvil {0} until you close it.", {view.from})
                             : trf("Takes a few seconds. Until then the game starts with Anvil {0}.", {view.from}));
        if (text_button(update_changes_open_ ? tr("Hide the file changes") : tr("Show the file changes"))) {
            update_changes_open_ = !update_changes_open_;
        }
        if (update_changes_open_) {
            weak_wrapped(trf("In {0}", {u8(game_)}));
            begin_mono();
            for (const std::string& change : facts.changes) wrapped(change);
            end_mono();
        }
        end_card();
        break;
    }
    case UpdateState::Running: {
        const UpdateCounts counts = update_counts();
        begin_card("update");
        mui::heading(trf("Updating Anvil to {0}", {view.to}).c_str());
        weak_wrapped(u8(game_));
        ImGui::Dummy(ImVec2(0, std::round(4 * px)));
        const float done = counts.steps == 0 ? 0.0f : static_cast<float>(counts.done) / static_cast<float>(counts.steps);
        ImGui::ProgressBar(done, ImVec2(-FLT_MIN, std::round(6 * px)), "");
        ImGui::Dummy(ImVec2(0, std::round(4 * px)));
        // The steps in the order they run; version.dll is written last, so an update
        // stopped on its way leaves the game starting with the Anvil it had.
        const auto row_of = [&](const std::string& text, bool is_done, Part part) {
            step_row(text, is_done, !is_done && !counts.checking && counts.now == static_cast<int>(part));
        };
        step_row(tr("The game is not running"), true, false);
        if (counts.files > 0) {
            row_of(trf("Anvil's other files: {0} of {1}", {std::to_string(counts.files_done), std::to_string(counts.files)}),
                   counts.files_done == counts.files, Part::File);
        }
        if (counts.plugins > 0) {
            row_of(trf("Plugins that come with Anvil: {0} of {1}", {std::to_string(counts.plugins_done), std::to_string(counts.plugins)}),
                   counts.plugins_done == counts.plugins, Part::Plugin);
        }
        if (counts.manager) row_of(tr("Anvil Manager in the game folder"), counts.manager_done, Part::Manager);
        if (counts.dll) row_of("version.dll", counts.dll_done, Part::Dll);
        step_row(tr("Check of the installed files"), false, counts.checking);
        ImGui::Spacing();
        weak_wrapped(tr("Don't close this window. The Manager's button on the taskbar shows the progress too."));
        end_card();
        break;
    }
    case UpdateState::Done: {
        begin_banner("update", Tone::Good);
        title_with_tag(trf("Anvil {0} is installed", {view.to}), tr("updated just now"), false);
        wrapped(tr("The game starts with it from now on."));
        if (facts.own > 0) {
            weak_wrapped(trn("Your {0} plugin, its settings and your approvals are as they were.|"
                             "Your {0} plugins, their settings and your approvals are as they were.",
                             static_cast<long long>(facts.own)));
        }
        weak_wrapped(tr("Nothing changes in the game until you play."));
        if (update_notes_open_) {
            ImGui::Spacing();
            if (facts.notes.empty()) weak_wrapped(tr("This release has no notes for players."));
            for (const std::string& note : facts.notes) bullet(note);
        }
        ImGui::Spacing();
        if (::anvil::ui::tonal_button((trf("What's new in {0}", {view.to}) + "###notes").c_str())) update_notes_open_ = !update_notes_open_;
        ImGui::SameLine();
        if (ImGui::Button(tr("Close"))) {
            update_done_from_.clear();
            update_notes_open_ = false;
        }
        end_banner(Tone::Good);
        break;
    }
    case UpdateState::Newer: {
        const Installation& inst = *snapshot_->installation;
        begin_banner("update", Tone::Warn);
        title_with_tag(tr("The game folder has a newer Anvil"), trf("{0} installed", {view.from}), true);
        weak_wrapped(trf("Anvil {0} is installed. This Manager carries {1}.", {view.from, view.to}));
        wrapped(trf("Installing from this Manager would go back to {0}.", {view.to}));
        const bool other_manager = inst.manager_copy && !runs_from(exe_, game_);
        if (other_manager) {
            weak_wrapped(trf("Use the Manager of {0} instead: its copy is in the game folder, and the Start menu opens that one.", {view.from}));
        }
        ImGui::Spacing();
        const std::optional<update::Pin> pin = shown_pin();
        // The pinned Manager carries an Anvil as new as the folder's: it is the one to use here.
        const std::optional<Version> pinned = pin ? Version::parse(pin->version) : std::nullopt;
        const std::optional<Version> in_folder = Version::parse(view.from);
        const bool pinned_manager = pinned && in_folder && !(*pinned < *in_folder) && update::pin_is_newer(*pin, ANVIL_VERSION);
        if (pinned_manager) {
            weak_wrapped(trf("Anvil Manager {0} is out: it carries Anvil {0}.", {pin->version}));
            ImGui::BeginDisabled(pin_run_.has_value());
            if (::anvil::ui::tonal_button(trf("Update Anvil Manager to {0}", {pin->version}).c_str())) start_pin_update(false);
            ImGui::EndDisabled();
            ImGui::SameLine();
        }
        if (other_manager && !pinned_manager && ::anvil::ui::tonal_button(tr("Open the Manager in the game folder"))) open_game_manager();
        if (other_manager && !pinned_manager) ImGui::SameLine();
        // Going back is quiet, in the bad colour, and its dialog confirms it.
        ImGui::BeginDisabled(read_only());
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, mui::with_alpha(mui::kBad, 0.12f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, mui::with_alpha(mui::kBad, 0.20f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Text, mui::kBad);
        if (ImGui::Button(trf("Go back to {0}...", {view.to}).c_str())) start_plan(false);
        ImGui::PopStyleColor(5);
        ImGui::EndDisabled();
        end_banner(Tone::Warn);
        break;
    }
    }
    ImGui::Spacing();
}

void ManagerApp::draw_rollback_card(const std::string& installed, const std::string& from) {
    ImGui::Spacing();
    begin_banner("rollback", Tone::Bad);
    title_with_tag(trf("Anvil went back to {0}", {installed}), from + " → " + installed, true);
    const bool withdrawn = snapshot_ && snapshot_->installation && snapshot_->installation->rolled_back_withdrawn;
    wrapped(withdrawn ? trf("The Anvil team withdrew Anvil {0}, so Anvil {1} stays the one that starts.", {from, installed})
                      : trf("{0} stopped twice before the main menu.", {from}));
    weak_wrapped(trf("{0} isn't offered again until a newer version is out.", {from}));
    if (!withdrawn) {
        ImGui::Spacing();
        if (::anvil::ui::tonal_button(tr("Open the crash report"))) {
            page_ = "Crashes";
            crash_selected_.clear();  // the newest report
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(read_only());
        if (ImGui::Button((trf("Try {0} again", {from}) + "###retry").c_str())) ask_switch({from, installed, true});
        ImGui::EndDisabled();
    }
    end_banner(Tone::Bad);
    ImGui::Spacing();
}

void ManagerApp::ask_switch(VersionSwitch s) {
    switch_ = std::move(s);
    open_switch_ = true;
}

void ManagerApp::draw_switch_modal() {
    if (open_switch_) ImGui::OpenPopup("###switch");
    open_switch_ = false;
    next_modal(36);
    const std::string title = !switch_        ? std::string()
                              : switch_->retry ? trf("Try {0} at the next start?", {switch_->version})
                                               : trf("Go back to {0} at the next start?", {switch_->version});
    if (!begin_dialog("###switch", title)) return;
    if (switch_) {
        wrapped(switch_->retry ? trf("If it stops twice again, Anvil goes back to {0}.", {switch_->from})
                               : trf("{0} stays on disk. You can return to it here.", {switch_->from}));
    }
    const DialogAnswer answer = dialog_row(tr("Cancel"), switch_ && switch_->retry ? tr("Try at the next start") : tr("Go back"),
                                           ActStyle::Primary, switch_.has_value() && !read_only());
    if (answer != DialogAnswer::None) {
        ImGui::CloseCurrentPopup();
        std::optional<VersionSwitch> s = std::move(switch_);
        switch_.reset();
        if (answer == DialogAnswer::Act && s) switch_version(*s);
    }
    ImGui::EndPopup();
}

void ManagerApp::switch_version(const VersionSwitch& s) {
    if (screenshot_) return;  // the screenshot mode writes nothing
    const std::string what = s.retry ? trf("Anvil couldn't switch to {0}", {s.version}) : trf("Anvil couldn't go back to {0}", {s.version});
    // The game may have started since the dialog opened: it reads current.toml at its start.
    if (!may_write_now(tr("Nothing changed"))) return;
    const std::string error = switch_shown_version(game_, s.version, s.retry);
    // The version left is still offered (spec §8: the Manager's card is a check the player starts),
    // as after Not now: a row of Needs a look rather than the card.
    if (error.empty() && !s.retry) update_not_now(s.from);
    refresh();
    if (error.empty()) return;
    std::optional<Elevation> retry;
    if (error.find("(error 5)") != std::string::npos) {
        Elevation e;
        e.step.kind = ElevatedStep::Kind::SwitchVersion;
        e.step.game = game_;
        e.step.version = s.version;
        e.step.retry = s.retry;
        e.what = what;
        retry = std::move(e);
    }
    failed(what, error, std::move(retry));
}

void ManagerApp::update_not_now(std::string version) {
    settings_.update_not_now = std::move(version);
    if (screenshot_) return;  // the screenshot mode writes nothing
    std::string error;
    save_manager_settings(settings_, error);
}

void ManagerApp::start_update() {
    if (update_run_ || !snapshot_ || !snapshot_->installation || !package_) return;
    if (!may_write_now(tr("Nothing changed"))) return;
    const Installation& inst = *snapshot_->installation;
    Plan plan = plan_install(*package_, inst, game_, exe_, false);
    if (!plan.refused.empty()) {
        failed(tr("Anvil was not fully installed"), plan.refused);
        return;
    }
    auto progress = std::make_shared<UpdateProgress>();
    std::map<std::string, size_t> plugin_steps;  // the steps left of each plugin that comes with Anvil
    for (const Step& step : plan.steps) {
        std::string plugin;
        switch (part_of(step, package_->standard_plugins, plugin)) {
        case Part::Plugin: ++plugin_steps[plugin]; break;
        case Part::File: ++progress->counts.files; break;
        case Part::Manager: progress->counts.manager = true; break;
        case Part::Dll: progress->counts.dll = true; break;
        }
    }
    progress->counts.plugins = plugin_steps.size();
    progress->counts.steps = plan.steps.size();
    log_to_folder(ANVIL_LOG_INFO, "Manager: updating Anvil " + inst.dll_version + " to " + package_->version);
    UpdateRun run;
    run.from = inst.dll_version;
    run.game = game_;
    run.progress = progress;
    run.worker = std::async(std::launch::async, [progress, plugin_steps, package = &*package_, plan = std::move(plan), game = game_,
                                                 exe = exe_]() mutable {
        ApplyResult total;
        for (const Step& step : plan.steps) {
            // One step at a time, so the card counts them; apply_plan still checks
            // each path and waits for the crash helper of a game that just ended.
            std::string plugin;
            const Part part = part_of(step, package->standard_plugins, plugin);
            {
                std::lock_guard lock(progress->mutex);
                progress->counts.now = static_cast<int>(part);
            }
            Plan one;
            one.steps.push_back(step);
            const ApplyResult result = apply_plan(*package, one, game, exe);
            std::lock_guard lock(progress->mutex);
            total.manager_left = total.manager_left || result.manager_left;
            if (!result.ok) {
                total.ok = false;
                total.error = result.error;
                total.access_denied = result.access_denied;
                total.helper_running = result.helper_running;
                progress->result = total;
                progress->finished = true;
                return;
            }
            ++total.done;
            UpdateCounts& counts = progress->counts;
            ++counts.done;
            switch (part) {
            case Part::Plugin:
                if (--plugin_steps[plugin] == 0) ++counts.plugins_done;
                break;
            case Part::File: ++counts.files_done; break;
            case Part::Manager: counts.manager_done = true; break;
            case Part::Dll: counts.dll_done = true; break;
            }
        }
        {
            std::lock_guard lock(progress->mutex);
            progress->counts.checking = true;
        }
        const Installation after = inspect_installation(*package, game, exe);
        std::lock_guard lock(progress->mutex);
        progress->intact = after.intact() && after.dll_version == package->version && after.manager_current;
        progress->result = total;
        progress->finished = true;
    });
    update_run_ = std::move(run);
    update_changes_open_ = false;
}

void ManagerApp::poll_update() {
    using namespace std::chrono_literals;
    if (!update_run_ || update_run_->worker.wait_for(0s) != std::future_status::ready) return;
    update_run_->worker.get();
    const std::shared_ptr<UpdateProgress> progress = update_run_->progress;
    const std::string from = update_run_->from;
    const fs::path game = update_run_->game;
    update_run_.reset();
    refresh();
    const ApplyResult& result = progress->result;
    const std::string what = tr("Anvil was not fully installed");
    if (!result.ok) {
        log_to_folder(ANVIL_LOG_WARNING, "Manager: the update of Anvil " + from + " stopped: " + result.error);
        std::optional<Elevation> retry;
        if (result.access_denied) {
            // The elevated copy plans again from the folder as it is then.
            Elevation e;
            e.step.kind = ElevatedStep::Kind::Plan;
            e.step.game = game;
            e.what = what;
            // Done for that folder, unless the player chose another meanwhile.
            e.done = [this, from, game](const ElevatedResult&) {
                if (game_ == game) update_done_from_ = from;
            };
            retry = std::move(e);
        }
        failed(what,
               result.error + (result.done > 0 ? "\n\n" + std::string(tr("The steps before it are done; run it again once "
                                                                        "the cause is fixed."))
                                               : std::string()),
               std::move(retry));
        return;
    }
    if (!progress->intact) {
        log_to_folder(ANVIL_LOG_WARNING, "Manager: after the update of Anvil " + from + " some files differ from the package");
        failed(what, tr("After the update some files still differ from this Manager's package. Repair... writes them again."));
        return;
    }
    log_to_folder(ANVIL_LOG_INFO, "Manager: updated Anvil " + from + " to " + package_->version);
    update_done_from_ = from;
    update_notes_open_ = false;
}

ManagerApp::~ManagerApp() {
    // The worker reads the package, which goes with this app: wait for it first.
    if (update_run_ && update_run_->worker.valid()) update_run_->worker.wait();
}

void ManagerApp::open_game_manager() {
    const fs::path manager = game_ / kManagerExe;
    const auto started = reinterpret_cast<INT_PTR>(
        ShellExecuteW(window_, L"open", manager.c_str(), nullptr, game_.c_str(), SW_SHOWNORMAL));
    if (started <= 32) {
        show_message(tr("The Manager did not start"), trf("Windows could not open {0}.", {u8(manager)}));
        return;
    }
    // Two Managers of one folder would both write it: this one makes way.
    close_ = true;
}

}  // namespace anvil::manager
