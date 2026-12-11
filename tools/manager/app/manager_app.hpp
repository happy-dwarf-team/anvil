#pragma once

#include "benchmark_tab.hpp"
#include "cli/game.hpp"
#include "core/list_approval.hpp"
#include "core/crash_history.hpp"
#include "crash_summaries.hpp"
#include "core/discovery.hpp"
#include "core/last_start.hpp"
#include "core/plugin_translation.hpp"
#include "core/settings.hpp"
#include "elevation.hpp"
#include "game.hpp"
#include "install.hpp"
#include "platform.hpp"
#include "plugin_zip.hpp"
#include "plugins_snapshot.hpp"
#include "self_update.hpp"
#include "update/setting.hpp"
#include "update/update.hpp"
#include "write_gate.hpp"
#include "ui/log_view.hpp"
#include "ui/plugin_model.hpp"
#include "ui/plugins_host.hpp"
#include "ui/plugins_view.hpp"
#include "ui/setting_field.hpp"

#include <windows.h>

#include <chrono>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <string>
#include <vector>

namespace anvil::manager {

// Where a plugin from a mod comes from, in the player's words.
std::string mod_source(const cli::GameModPlugin& p);
// A plugin from a mod as the shared host logic reads it (src/ui/plugins_host.hpp).
anvil::ui::ModEntry mod_entry_of(const cli::GameReport& report, const cli::GameModPlugin& p);
// A step of an install plan in the player's words, with {0} for its path and
// {1} for where a move goes: "write {0}" (the install dialog and the update card).
const char* step_text(Step::Kind kind);

// The Manager's window contents (design §15, issue #59): one ImGui frame per
// draw(). Everything that reads the game folder at length (hashes, anvil
// check --game) runs on a worker thread; while that folder's eu4.exe runs,
// nothing that changes the folder is offered.
class ManagerApp {
public:
    // The screenshot mode (ADR 0013, point 13): the window is drawn from the
    // game folder as it is, and nothing is written or fetched: no manager.toml,
    // no release check. `build`, when set, is the game build eu4.exe is taken
    // for, so a fixture folder needs no real eu4.exe.
    struct Screenshot {
        std::string build;
        // A case of the origin card for the prompts and the selected plugin's detail
        // (--origin reviewed|baseline|declared|none|standard|update-not-listed|
        // withdrawn-security|withdrawn-crash|withdrawn-gameplay|withdrawn-other|withdrawn-crash-kept|blocked),
        // until the team's list's reader fills them; "" for what plugin.toml says.
        std::string origin;
        // The copy of the team's list the From mods line names (--list fetched|failed|unsigned); "" for the
        // built-in copy.
        std::string list;
        // Draw the release check's question on Overview (--ask-releases).
        bool ask_releases = false;
        // A state of the update card (--update ready|blocked|running|done|newer|later), whatever
        // the folder holds. Its versions are made up: the newest release of the package's
        // whats-new.json is the carried one, the installed one is a minor version older (newer
        // for "newer"). The card on the pin (ADR 0026, U3): pin-ready, pin-running,
        // pin-cancelled, pin-failed-<offline|damaged|denied|disk|list>, pin-done, pin-newer,
        // with a pinned version a minor version above the carried one. After a rollback (ADR 0026
        // point 7): rolled, the carried version gone back from to the older one; kept, the older one
        // kept to go back to (with --dialog try-again or go-back, its confirmation).
        std::string update;
        // The `updates` value the screenshot shows (--updates ask|off|notify|auto); "" for notify.
        std::string updates;
    };

    // How this Manager was started by the one before it (self_update.hpp): `--updated-from
    // <version>` names the Manager it replaced; `--retry-elevated` asks it to install its
    // package into the game folder as administrator at once (the pin's update hit a folder
    // Windows protects, and the player chose Retry as administrator).
    struct Relaunched {
        std::string updated_from;
        bool retry_elevated = false;
        std::string staged;  // the version the Manager before staged in the game folder; "" when none (#857)
    };

    ManagerApp(HWND window, std::optional<Package> package, std::string package_error, std::filesystem::path game,
               std::optional<Screenshot> screenshot = std::nullopt, Relaunched relaunched = {});

    void draw();
    // The running work in the window's title and on its taskbar button. draw() calls it, and the
    // main loop too while the window is hidden or minimized and draw() does not run.
    void show_work();
    // A file dropped on the window: a plugin zip.
    void dropped(const std::filesystem::path& file);
    bool should_close() const { return close_; }
    // An Anvil update runs (update card): the window does not close meanwhile.
    bool updating() const { return update_run_.has_value() || pin_run_.has_value(); }
    // Waits for an update's worker, which reads the package.
    ~ManagerApp();

    // For the screenshot mode: the game folder is read; the page to show (its
    // English name, as the sidebar's entries use) and the plugin to select.
    bool settled() const { return !pending_.valid() && (game_.empty() || snapshot_.has_value()); }
    void show_tab(std::string name) {
        if (!name.empty()) page_ = std::move(name);
    }
    void select_plugin(std::string id) { plugins_tab_.selected = std::move(id); }
    // The dialog to open once the folder is read: "install" (Overview's
    // Install, Replace or Repair) or "uninstall"; it opens only where its button would.
    // "send-<status>" or "send-<status>-tomorrow" opens the newest kept benchmark
    // report and shows the receiver's answer under Send (with "retry": "tomorrow");
    // "send-unreadable" shows post_report's error for an answer without a readable status.
    // "approve" opens the approval prompt of the selected plugin from a mod, when it waits;
    // "zip:<path>" the zip install dialog of that file. The team's list (design §15):
    // "list-on" and "list-off" its switch's confirmations, "list-offer" the offer after an
    // approval of the selected plugin, "list-approved" the line of a list approval of it
    // at this start, "list-failed" the strip's end after a failed request.
    void open_dialog(std::string name) { shot_dialog_ = std::move(name); }

private:
    // What the worker reads from the game folder.
    struct Snapshot {
        GameFolder folder;
        std::optional<Installation> installation;
        std::optional<cli::GameReport> report;  // when the anvil folder exists
        std::optional<LastStart> last_start;  // what the last start used (ADR 0013, point 8)
        std::vector<std::string> crashes;
        bool last_start_crashed = false;  // the newest crash report is of the last start
    };
    struct PendingPlan {
        bool uninstall = false;
        bool to_harmony = false;  // the switch to EU4 Harmony (design §2)
        Plan plan;
    };

    // What catalog_status needs from the snapshot.
    struct CatalogInputs {
        std::vector<std::pair<std::string, std::string>> local;  // (id, version) in anvil/plugins
        std::vector<std::string> mods;                          // ids of plugins from enabled mods
        std::string anvil_version;                              // "" when Anvil is not installed
        std::string build;
    };

    void choose_game(const std::filesystem::path& dir);
    std::string steam_elsewhere_text() const;  // why Play is off while steam_elsewhere_ is set
    // The release check and, with it, the catalog (ADR 0005, ADR 0006): once
    // per start and when the player turns the check on; what is already being
    // asked is not asked again.
    void check_for_updates();
    // "Get the current list": the catalog and the team's list, on the player's click.
    void get_current_list();
    CatalogInputs catalog_inputs() const;
    // The catalog plugins with an update for this game folder (ADR 0006).
    std::vector<const CatalogPlugin*> catalog_updates_here() const;
    void refresh();
    void drop_withdrawn_due();
    void poll();
    // What the folder write gate (write_gate.hpp) knows from the last poll.
    FolderActivity folder_activity(bool needs_anvil = false) const;
    // The pages draw their changes disabled while this holds.
    bool read_only() const;
    // Asked when the player clicks a change of the folder: looks for the game
    // again and, when the change may not happen now, says why under `title`.
    bool may_write_now(const char* title, bool needs_anvil = false);
    bool anvil_installed() const;  // the snapshot found Anvil's version.dll in game_

    // The shell (docs/ui-design-system.md, "Shell"): the sidebar with Play EU4
    // and the pages, then the page with the notices that concern every page.
    void draw_sidebar(bool rail);
    void draw_notices();
    void draw_page();
    void draw_overview_tab();
    void draw_install_state();
    void draw_catalog_tab();
    void draw_plugins_tab();
    void draw_benchmark_tab();
    void draw_crashes_tab();
    void draw_log_tab();
    void draw_about_tab();
    void draw_first_run();
    void draw_modals();
    void draw_plan_modal();
    void draw_zip_modal();
    void draw_download_modal();
    void draw_approve_modal();

    void start_plan(bool uninstall);
    void start_switch_to_harmony();
    // Another mod's version.dll may move aside: the player ticked it, or it is
    // Harmony's, which the install button names and only sets aside.
    bool may_replace_dll() const;
    void run_plan();

    // The update card (docs/ui-design-system.md, "Update card"): under Overview's
    // headline while the game folder has an Anvil of another version than this
    // Manager carries, and while it installs that one, step by step, on a worker.
    // With the pin (ADR 0026, U3) it offers the pinned release instead, while that is newer
    // than both the installed Anvil and the carried one; Cancelled and Failed are its own.
    enum class UpdateState { None, Ready, Blocked, Running, Done, Newer, Later, Cancelled, Failed };
    struct UpdateView {
        UpdateState state = UpdateState::None;
        std::string from;  // the Anvil in the game folder before
        std::string to;    // the one this Manager carries, or the pinned one
        bool pin = false;  // the pinned release, which anvil_update downloads and stages
        bool offered() const { return state == UpdateState::Ready || state == UpdateState::Blocked || state == UpdateState::Later; }
    };
    UpdateView update_view() const;
    // The update's steps as the card counts them; the worker fills them in.
    struct UpdateCounts {
        size_t steps = 0, done = 0;
        size_t plugins = 0, plugins_done = 0;  // folders of the plugins that come with Anvil
        size_t files = 0, files_done = 0;      // Anvil's other files below anvil/
        bool manager = false, manager_done = false;
        bool dll = false, dll_done = false;
        bool checking = false;  // every step done: the files are read again
        int now = -1;           // the part the running step writes (update_card.cpp's Part), -1 before the first
    };
    // What the card says of the snapshot it is drawn from.
    struct UpdateFacts {
        uint64_t generation = 0;
        std::string from, to;
        std::vector<std::string> changes;  // the plan's writes, as the install dialog words them
        size_t own = 0;                    // the player's plugins: anvil/plugins and from mods
        std::vector<std::string> misfits;  // those whose `anvil` range leaves out `to`
        std::vector<std::string> notes;    // the players' lines of the releases after `from` up to `to`
        bool pin = false;                  // of the pinned release: no plan, the pin's notes
    };
    const UpdateFacts& update_facts(const UpdateView& view);
    std::optional<UpdateFacts> update_facts_;
    struct UpdateProgress;  // shared with the worker (update_card.cpp)
    struct UpdateRun {
        std::string from;
        std::filesystem::path game;  // the folder it updates
        std::shared_ptr<UpdateProgress> progress;
        std::future<void> worker;
    };
    std::optional<UpdateRun> update_run_;
    std::string update_done_from_;  // the Done state: the version the folder had; "" when it is not shown
    bool update_changes_open_ = false;  // "Show the file changes"
    bool update_notes_open_ = false;    // Done's "What's new in ..."
    UpdateCounts update_counts() const;
    void draw_update_card(const UpdateView& view);
    // ADR 0026 point 7: after a rollback, "Try <new> again"; with a previous version kept,
    // "Go back to <previous>". Both switch current.toml for the next start, after a confirmation.
    struct VersionSwitch {
        std::string version;  // the version the next start loads
        std::string from;     // the one it replaces, which stays on disk
        bool retry = false;   // "Try <version> again"; else "Go back to <version>"
    };
    void draw_rollback_card(const std::string& installed, const std::string& from);
    void ask_switch(VersionSwitch s);
    void draw_switch_modal();
    void switch_version(const VersionSwitch& s);
    std::optional<VersionSwitch> switch_;
    bool open_switch_ = false;
    void start_update();
    void poll_update();
    // "Not now": the version put aside until another is offered ("" takes it back).
    void update_not_now(std::string version);
    void open_game_manager();

    // ADR 0026, U3 (pin_update.cpp): the `updates` setting (spec §9), its question and its
    // list (the update prototype's list B), the pin's check and the card's pinned release.
    struct OverlayChoice {
        std::optional<std::string> updates;        // anvil-overlay's `updates` in game_ ("automatic" for auto)
        std::optional<std::string> release_check;  // ... and its older `release_check`
    };
    OverlayChoice overlay_choice_;  // read with game_'s folder
    OverlayChoice read_overlay_choice() const;
    update::Updates updates_now() const;  // the Manager's value for game_
    bool checks_updates() const;          // notify or auto: the pin and the catalog at the start
    bool auto_available() const;          // this build knows a catalog signing key (ADR 0026 point 13)
    void choose_updates(update::Updates value);
    void draw_updates_question();
    void draw_updates_list();
    void draw_updates_block();  // Overview's Installation card: the list, the last check, Check now
    // The pin (catalog/anvil.json from main): at the start with notify or auto, and on Check now.
    void check_pin();
    std::future<ManagerUpdateCheck> pin_pending_;
    std::optional<ManagerUpdateCheck> pin_;
    std::optional<LocalTime> pin_checked_at_;
    bool withdrawn_due_ = false;  // the pin's withdrawn versions are still to be checked against this folder
    const update::Pin* pin_offer() const;  // the pin, when it is valid and pins a version
    // pin_offer(), or the screenshot mode's made-up pin (Screenshot::update "pin-...").
    std::optional<update::Pin> shown_pin() const;
    // The pin's update: anvil_update stages it beside the installed Anvil, then the pinned
    // Manager is downloaded and started in this one's place (ADR 0026 point 14).
    struct PinProgress;  // shared with the worker (pin_update.cpp)
    struct PinRun {
        std::string from, to;
        std::filesystem::path game;
        bool stage = true;            // false: only the Manager (the Newer card, Retry as administrator)
        bool retry_elevated = false;  // the new Manager installs as administrator at once
        bool manager = false;         // the pinned Manager is newer than this one: it follows
        std::string manager_sha256;
        std::shared_ptr<PinProgress> progress;
        std::future<void> worker;
    };
    std::optional<PinRun> pin_run_;
    struct PinEnd {
        UpdateState state = UpdateState::None;  // Done, Cancelled or Failed
        std::string from, to;
        update::Outcome failure;     // Failed: what anvil_update said
        std::string manager_error;   // Done: why this Manager stays (English, for the log and a report)
        bool manager_restarted = false;  // Done in the Manager the update started
    };
    PinEnd pin_end_;
    Relaunched relaunched_;
    bool retry_elevated_due_ = false;  // --retry-elevated, until the folder is read
    void start_pin_update(bool stage, bool retry_elevated = false);
    void poll_pin();
    double pin_progress_fraction() const;  // the bar of the running pin update, 0 to 1
    void draw_pin_card(const UpdateView& view, const UpdateFacts& facts);
    void open_zip(const std::filesystem::path& file);
    // A zip from the picker, a drop or the catalog; `pin` is the catalog
    // entry it was downloaded for, whose id and version it must hold.
    void check_zip(ZipArchive zip, std::string name, const CatalogPlugin* pin);
    void downloaded(ZipDownload download);
    void install_zip();
    // The Plugins tab (plugins_tab.cpp): drawn by anvil::ui::PluginsTab
    // (src/ui/plugins_view.hpp) with this app as its host.
    struct PluginsHost;
    friend struct PluginsHost;
    void rebuild_plugins();
    void plugins_take_effect();  // the game started from game_: it loads what the files hold now
    size_t plugin_index(std::string_view id) const;  // SIZE_MAX when not in plugins_
    void draw_setting_control(size_t i, size_t s, bool disabled);
    void draw_plugins_confirm();
    // The team's warnings (design §15, "The detail"): Revoke..., Keep using it,
    // and what a revocation did, under the card of the entry it was made in.
    void keep_withdrawn(const std::string& hash);
    std::string revoked_entry_, revoked_name_;
    // The offer after an approval of a listed version with the opt-in off (design §14).
    std::string offer_id_, offer_version_;
    void apply_edits(const std::vector<anvil::ui::Edit>& edits, anvil::ui::OnRefusal on_refusal);
    bool save_choices(size_t i, PlayerState state, bool values_only, bool& reread);
    std::string choices_locked() const;  // ADR 0023, point 17: "" when a plugin's choices can be changed here
    std::string list_locked() const;     // "" when the team's list may approve into this folder's trust.toml
    void ask_remove(const std::string& folder);
    void show_message(std::string title, std::string text);
    // "Retry as administrator" (design §15): the step Windows refused, run again
    // as administrator by a copy of the Manager of its own (elevation.hpp) while
    // this one stays as it is; `done` follows when it worked.
    struct Elevation {
        ElevatedStep step;
        std::vector<uint8_t> zip;  // PluginZip: the bytes the player confirmed
        std::string what;          // the title when it fails again ("The plugin was not installed")
        std::function<void(const ElevatedResult&)> done;
    };
    // A message for a step that failed; with `retry`, the step Windows refused
    // and the offer to run it again as administrator.
    void failed(const std::string& what, const std::string& error, std::optional<Elevation> retry = std::nullopt);
    // Runs `e` as administrator now (Windows asks the player first), as the message's Retry does.
    void run_as_administrator(Elevation e);
    // This Manager's package into the game folder as administrator, when the
    // installed Anvil is older than the one it carries (--retry-elevated, or
    // Retry as administrator on the pin's card when this Manager carries the pin).
    bool install_carried_as_administrator();
    // The retry of a refused write of one file below the game folder (`target`,
    // '/'-separated): `edit` runs on a copy of `base` (the file as the Manager
    // read it; nullopt: missing) in the temporary folder, and the elevated copy
    // writes what that gives while the file still holds `base`. nullopt when
    // the copy cannot be made or the edit fails on it.
    std::optional<Elevation> write_retry(const std::string& target, const std::optional<std::string>& base,
                                         const std::function<bool(const std::filesystem::path&, std::string&)>& edit,
                                         std::string what, std::function<void(const ElevatedResult&)> done);
    void elevated(ElevatedRun run);
    // What follows a plan that worked, as it ran here or as administrator.
    void plan_done(bool uninstall, bool manager_left, bool removed_at_restart);
    // What follows the opt-in's switch written to anvil.toml.
    void list_opt_in_written(bool on);
    // One switch or opt-in of the Plugins tab written to `toml` (anvil.toml or its copy).
    bool apply_toml_edit(const std::filesystem::path& toml, const anvil::ui::Edit& e, size_t i, std::string& error);
    std::string make_problem_report() const;
    void set_log_text(std::string text);

    HWND window_;
    std::optional<Package> package_;
    std::string package_error_;
    std::filesystem::path exe_;
    ManagerSettings settings_;
    BenchmarkTab benchmark_;
    bool benchmark_busy_ = false;  // in the last frame: the game folder is read again once a series ends
    std::vector<std::filesystem::path> steam_games_;
    std::optional<std::filesystem::path> gog_game_;

    std::filesystem::path game_;
    bool gog_ = false;  // game_ is a GOG install: Play, the Workshop and the benchmark's checks do without Steam
    std::filesystem::path steam_elsewhere_;  // a Steam game_ that Steam does not start: the folder Play would start instead
    bool launcher_opened_ = false;  // Play opened the Paradox launcher in a GOG install and the game has not started yet
    std::optional<Snapshot> snapshot_;
    uint64_t snapshot_generation_ = 0;  // +1 at every new snapshot
    std::future<Snapshot> pending_;
    bool running_ = false;
    std::chrono::steady_clock::time_point running_checked_{};
    uint64_t running_started_ = 0;  // when the game that runs from game_ started (FILETIME), 0 when not known
    std::vector<std::filesystem::path> running_elsewhere_;  // folders of an eu4.exe that is not game_'s (issue #253)
    bool anvil_missed_ = false;     // the last game from game_ ended without writing anvil.log

    std::filesystem::path start_menu_game_;  // the game in_start_menu_ was read for
    bool in_start_menu_ = false;             // the shortcut starts that game's copy of the Manager

    std::optional<PendingPlan> plan_;
    bool replace_foreign_dll_ = false;
    bool remove_everything_ = false;
    bool restore_backup_ = false;  // uninstall: put the newest legacy backup back (lab#104)

    std::optional<ZipArchive> zip_;
    std::string zip_name_;
    std::optional<PluginZipCheck> zip_check_;
    bool zip_anyway_ = false;
    bool zip_ack_ = false;      // the origin card's checkbox of a blocked hash
    bool approve_ack_ = false;  // the same in the approval prompt
    // The origin card of a folder hash from what the team's list says of it
    // (ADR 0016), or the screenshot mode's sample (Screenshot::origin).
    anvil::ui::OriginFacts shown_origin(const trusted::HashFacts& facts, const std::string& hash) const;

    // The Plugins tab's model, rebuilt from each snapshot; its sources point into snapshot_->report.
    std::optional<PluginsSnapshot> plugins_;
    anvil::ui::PluginsTab plugins_tab_;  // the selection, the search, the chips, the confirmation
    // "<plugin>/<setting>": what is being typed into a setting's field (src/ui/setting_field.hpp), and a key's name as typed.
    anvil::ui::FieldEdits setting_edits_;
    std::map<std::string, std::string> setting_texts_;
    // A text of the plugin in `folder` in the player's language from its
    // translations/ (design §5.4), or `english` itself. Each file is read
    // once per language.
    const std::string& plugin_text(const std::filesystem::path& folder, const std::string& english) const;
    mutable std::map<std::pair<std::filesystem::path, std::string>, std::optional<PluginTranslation>> translations_;
    std::string crash_selected_;
    std::string shot_dialog_;  // the screenshot mode's dialog, until it opens
    CrashSummaries crash_summaries_;  // the crash list's
    std::string crash_text_;
    std::string log_text_;
    std::vector<anvil::ui::LogLine> log_lines_;  // log_text_ in lines, rebuilt by set_log_text
    anvil::ui::LogFilter log_filter_;            // the Log page's level chips

    // The catalog (ADR 0002): the Manager's own list until the player fetches main's.
    std::optional<Catalog> catalog_;
    std::string catalog_error_;  // why the built-in list or the last fetch was refused
    bool catalog_signature_refused_ = false;  // the last fetch failed the signature check (ADR 0021)
    bool catalog_fetched_ = false;
    bool catalog_by_check_ = false;  // the fetch, pending or done, is the release check's and not a click
    std::future<CatalogFetch> catalog_pending_;
    std::optional<CatalogPlugin> download_;  // asked about, then downloading
    std::future<ZipDownload> download_pending_;
    bool open_download_ = false;


    // The team's list (ADR 0016): this run's requests for it and what they
    // brought (src/ui/team_list.hpp), for the From mods line and the strip; the
    // copies themselves are trusted::run_copies(). The request under the opt-in
    // rides on optin_fetch_; the catalog's request brings a list of its own.
    TeamListRequests list_requests_;
    LocalTime shown_now() const;  // the local time the From mods line compares with
    // Offers a reply to the run's copies, logs the request and, when the copy
    // in use changed, reads the folder again for its source levels and warnings.
    void take_list(const TeamListTaken& taken);
    // ADR 0021 point 4: this game folder's floor for `file` (catalog-seen.toml),
    // and an accepted envelope's sequence recorded there while no game of the
    // folder runs (ADR 0013's one-writer rule; the overlay records it meanwhile).
    int64_t seen_floor(trusted::CatalogFile file) const;
    void record_seen(trusted::CatalogFile file, int64_t sequence);
    // Approve from the team's list (ADR 0016 points 17, 24): the opt-in's
    // requests in this run and the approvals the list made. The Manager
    // approves once per folder it shows, at its start (or once the game of
    // that folder no longer runs), and again when the player turns the opt-in
    // on; it requests the list at most once for its start, and again on each
    // turn-on. Nothing is retried.
    std::future<TeamListFetch> optin_fetch_;
    bool optin_requested_ = false;  // the request for the Manager's start was made
    bool list_due_ = false;         // approvals still to run in game_
    std::future<ListApprovalRun> list_approving_;
    std::vector<ListApproved> list_approved_;  // approved by the list in game_ since it was chosen
    // Runs the steps above that can run now; called from poll().
    void list_step();
    // The player's switch on the From mods page (ADR 0016 point 24), after its
    // confirmation; while the game of the folder does not run.
    void set_list_opt_in(bool on);

    // Holds of harmful versions (ADR 0016 A2, A4, A5). The copy of the list that
    // may hold (trusted::Copies::holding) writes them into game_'s trust.toml
    // once for each snapshot of the folder, so at the Manager's start, after a
    // fetch and after a change, while no game of it runs. Load it anyway... and
    // Stop loading it overrule a hold.
    uint64_t holds_generation_ = 0;  // the snapshot the holds were last written for
    std::map<std::string, std::string> holds_lifted_;  // plugin id: the team took back its mark (in game_, this run)
    void holds_step();
    struct OverruleQuestion {
        std::string title, id, version, hash, why;
        anvil::ui::PluginPrompt prompt;
    };
    std::optional<OverruleQuestion> overrule_;
    bool overrule_ack_ = false;
    bool open_overrule_ = false;
    void ask_load_anyway(size_t i);
    void stop_loading(size_t i);
    void draw_overrule_modal();

    // The Manager's anvil.log lines (ADR 0016 point 30), written into game_'s
    // anvil/anvil.log only while no game of it runs.
    FolderLog folder_log_;
    std::chrono::steady_clock::time_point started_ = std::chrono::steady_clock::now();
    void log_to_folder(AnvilLogLevel level, const std::string& message);

    std::string message_title_;
    std::string message_text_;
    std::optional<Elevation> elevation_;  // offered by the message shown
    std::optional<Elevation> elevating_;  // runs as administrator now
    std::future<ElevatedRun> elevated_pending_;
    bool shot_elevating_ = false;  // the screenshot mode's waiting dialog
    bool open_message_ = false;
    bool open_plan_ = false;
    bool open_zip_ = false;
    bool open_approve_ = false;
    std::optional<cli::GameModPlugin> approve_;  // the plugin from a mod the approval modal asks about
    bool close_after_message_ = false;
    std::optional<Screenshot> screenshot_;
    std::string page_ = "Overview";  // the page shown, by its English name
    bool log_previous_ = false;
    bool log_report_ = false;   // the Log tab shows the problem report, which is in the clipboard
    bool report_copied_ = false;
    bool close_ = false;
};

}  // namespace anvil::manager
