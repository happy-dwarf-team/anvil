#include "manager_app.hpp"
#include "window_chrome.hpp"

#include "core/anvil_toml_edit.hpp"
#include "core/crash_history.hpp"
#include "core/game_build.hpp"
#include "core/versions.hpp"
#include "core/log.hpp"
#include "core/playset.hpp"
#include "core/semver.hpp"
#include "core/start_plan.hpp"
#include "core/trusted_list.hpp"
#include "core/withdrawn_kept.hpp"
#include "update/update.hpp"
#include "files.hpp"
#include "i18n/cjk_font.hpp"
#include "i18n/translate.hpp"
#include "mods.hpp"
#include "problem_report.hpp"
#include "sidebar.hpp"
#include "start_menu.hpp"
#include "ui.hpp"
#include "ui/list_origin.hpp"
#include "ui/log_view.hpp"
#include "ui/origin_view.hpp"
#include "ui/plugin_widgets.hpp"
#include "ui/settings_order.hpp"
#include "ui/team_list.hpp"

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include <algorithm>
#include <thread>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string_view>
#include <vector>

namespace anvil::manager {
namespace mui = ::anvil::ui;
namespace {

namespace fs = std::filesystem;
using namespace ui;
using i18n::N_;
using i18n::tr;
using i18n::trf;
using i18n::trn;
using ::anvil::ui::checkbox;
using ::anvil::ui::glyph_item;
using ::anvil::ui::kBackground;
using ::anvil::ui::kBodyPx;
using ::anvil::ui::kLine;
using ::anvil::ui::kOnEmber;
using ::anvil::ui::kText;
using ::anvil::ui::kTextWeak;

LocalTime local_time_now() {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    return {t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute};
}

// The `language` setting of the overlay in that game folder, when it names one.
std::optional<i18n::Language> overlay_language(const fs::path& game) {
    const SettingsFileResult schema = load_settings(versions::installed_standard_plugins(game / "anvil") / "anvil-overlay" / "settings.toml");
    if (!schema.file) return std::nullopt;
    const PlayerSettings player = load_player_settings(*schema.file, game / "anvil" / "data" / "anvil-overlay" / "settings.toml");
    for (const Setting& setting : schema.file->settings) {
        if (setting.name != "language" || setting.type != SettingType::Enum) continue;
        const SettingValue value = player.values[setting.id].value_or(setting.default_value);
        if (value.integer < 0 || static_cast<size_t>(value.integer) >= setting.options.size()) return std::nullopt;
        return i18n::language_of_setting(setting.options[static_cast<size_t>(value.integer)].name);
    }
    return std::nullopt;
}

// The player's language (#158, lab#93): ANVIL_LANGUAGE, the overlay's
// `language` setting, EU4's settings in the game's user folder, then Steam's
// or Windows' Chinese, Japanese or Korean, with or without Mei: at the first
// start Mei is not installed yet.
void follow_language(const fs::path& game) {
    if (!i18n::forced_language() && !game.empty()) {
        if (const auto language = overlay_language(game)) {
            i18n::set_language(*language);
            return;
        }
    }
    i18n::set_language(i18n::choose_manager_language(eu4_user_dir(game)).language);
}

// The problems of a check to show a player. On a build Anvil does not know,
// every symbol differs and says nothing the first line and the reason do not.
std::span<const cli::Problem> shown_problems(const cli::CheckReport& report) {
    const std::span<const cli::Problem> all(report.problems);
    return report.exe_build.empty() ? all.first(std::min<size_t>(all.size(), 1)) : all;
}

// `text` with its middle cut when it is wider than `width`.
std::string fitted(const std::string& text, float width) {
    if (ImGui::CalcTextSize(text.c_str()).x <= width) return text;
    const std::wstring wide = widen(text);
    for (size_t keep = wide.size(); keep > 8; --keep) {
        const std::string cut = narrow(wide.substr(0, keep / 2) + L"..." + wide.substr(wide.size() - (keep - keep / 2)));
        if (ImGui::CalcTextSize(cut.c_str()).x <= width) return cut;
    }
    return text;
}

// The game's version in a known build's id ("eu4-1.37.5-steam-win64" gives "1.37.5"); the id itself otherwise.
std::string build_version(const std::string& build) {
    constexpr std::string_view prefix = "eu4-";
    if (!build.starts_with(prefix)) return build;
    const size_t end = build.find('-', prefix.size());
    return build.substr(prefix.size(), end == std::string::npos ? std::string::npos : end - prefix.size());
}

bool is_standard(const Package& package, const std::string& id) {
    return std::find(package.standard_plugins.begin(), package.standard_plugins.end(), id) != package.standard_plugins.end();
}

// The screenshot mode's stand-in for the team's list (--origin): each case
// of the origin card, until the list's reader fills them (ADR 0016).
std::optional<mui::OriginFacts> sample_origin(std::string_view name) {
    mui::OriginFacts o;
    o.repository = "https://github.com/example/fixture-plugin";
    o.commit = "3f9c2a71d04be5c8a6e1f0b2d9c7e4a5b6c8d0e1";
    const auto listed = [&](mui::ListBasis basis) {
        o.level = mui::SourceLevel::Verified;
        o.basis = basis;
    };
    if (name == "reviewed") listed(mui::ListBasis::Reviewed);
    else if (name == "baseline") listed(mui::ListBasis::Baseline);
    else if (name == "declared") o.level = mui::SourceLevel::Declared;
    else if (name == "none") o = mui::OriginFacts{};
    else if (name == "standard") o.standard = true;
    else if (name == "update-not-listed") {
        o.level = mui::SourceLevel::Declared;
        o.update_not_listed = "2.2.0";
        o.keeps_running = "2.1.0";
    } else if (name.starts_with("withdrawn")) {
        listed(mui::ListBasis::Reviewed);
        mui::Withdrawal w;
        w.date = "2026-12-05";
        w.kind = name.find("security") != std::string_view::npos ? mui::WithdrawalKind::Security
                 : name.find("crash") != std::string_view::npos  ? mui::WithdrawalKind::Crash
                 : name.find("gameplay") != std::string_view::npos ? mui::WithdrawalKind::Gameplay
                                                                  : mui::WithdrawalKind::Other;
        w.reason = "Crashes on load with some mods that replace the map.";
        w.kept = name.ends_with("-kept");
        o.withdrawn = w;
    } else if (name == "blocked") {
        o = mui::OriginFacts{};
        o.blocked = mui::Blocked{"2026-12-07", "Sends Steam session files to a remote server."};
    } else {
        return std::nullopt;
    }
    return o;
}

// A plugin changes the game when it says so or when any of its modules does.
bool changes_game(const Manifest& m) {
    return m.affects_gameplay ||
           std::any_of(m.modules.begin(), m.modules.end(), [](const Module& mod) { return mod.affects_gameplay; });
}

bool listed(const std::vector<std::string>& list, const std::string& id) {
    return std::find(list.begin(), list.end(), id) != list.end();
}

constexpr const char* kTroubleshootingUrl = "https://anvil.happydwarf.dev/docs/troubleshooting/#if-anvil-does-not-run-at-all";
// A plan's changes are listed open up to this many; more are folded.
constexpr size_t kOpenChangesUpTo = 8;

std::string megabytes(uint64_t bytes) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f", static_cast<double>(bytes) / (1 << 20));
    return text;
}

// The file name of a pinned zip's URL, and where it comes from
// ("github.com/happy-dwarf-team/<repo>").
std::string zip_file_name(const CatalogPlugin& plugin) { return plugin.zip.url.substr(plugin.zip.url.rfind('/') + 1); }
std::string zip_source(const CatalogPlugin& plugin) {
    constexpr size_t scheme = std::string_view("https://").size();
    return plugin.zip.url.substr(scheme, plugin.zip.url.find("/releases/") - scheme);
}

// The screenshot mode reads no manager.toml and asks nothing: no release question, no check.
ManagerSettings screenshot_settings() {
    ManagerSettings settings;
    settings.asked_releases = true;
    return settings;
}

}  // namespace

ManagerApp::ManagerApp(HWND window, std::optional<Package> package, std::string package_error, fs::path game,
                       std::optional<Screenshot> screenshot, Relaunched relaunched)
    : window_(window), package_(std::move(package)), package_error_(std::move(package_error)), exe_(own_exe_path()),
      settings_(screenshot ? screenshot_settings() : load_manager_settings()), benchmark_(window, settings_),
      screenshot_(std::move(screenshot)), relaunched_(std::move(relaunched)) {
    const fs::path steam = steam_root_from_registry();
    if (!steam.empty()) steam_games_ = find_steam_games(steam);
    gog_game_ = find_gog_game();
    if (game.empty() && runs_from(exe_, exe_.parent_path()) && inspect_game_folder(exe_.parent_path()).error.empty()) {
        game = exe_.parent_path();  // the copy in <EU4>\AnvilManager.exe
    }
    if (game.empty() && !screenshot_) game = settings_.game_folder;
    if (game.empty() && steam_games_.size() + (gog_game_ ? 1 : 0) == 1) {
        game = gog_game_ ? *gog_game_ : steam_games_.front();
    }
    follow_language(game);
    catalog_ = load_embedded_catalog(catalog_error_);
    if (screenshot_) {
        // The From mods line's sample cases; nothing is fetched in this mode.
        if (screenshot_->list == "fetched") list_requests_.state.fetched_at = LocalTime{2026, 12, 2, 18, 2};
        if (screenshot_->list == "failed") list_requests_.state.error = trf("cannot reach {0} (error {1})", {"GitHub", "12007"});
        if (screenshot_->list == "unsigned") list_requests_.state.signature_refused = catalog_signature_refused_ = true;
    }
    if (!relaunched_.updated_from.empty() && !screenshot_) {
        // The Manager before this one is exiting: its renamed copy goes once it has (self_update.hpp).
        std::thread([exe = exe_, from = relaunched_.updated_from] { remove_old_manager(exe, from); }).detach();
        if (relaunched_.retry_elevated) {
            retry_elevated_due_ = true;
        } else if (!relaunched_.staged.empty()) {
            // The pin's update staged this version; the card says so once more, here. A Manager-only
            // update staged nothing, and the game folder keeps its Anvil (#857).
            pin_end_.state = UpdateState::Done;
            pin_end_.to = relaunched_.staged;
            pin_end_.manager_restarted = true;
        }
    }
    if (!game.empty() && package_) choose_game(game);
    if (!screenshot_ && GetEnvironmentVariableW(L"ANVIL_MANAGER_SETTINGS", nullptr, 0) > 0) {
        log_to_folder(ANVIL_LOG_WARNING, "Manager: ANVIL_MANAGER_SETTINGS is set: its settings are " +
                                             u8(net::manager_settings_file()) + ", not the player's manager.toml");
    }
    if (checks_updates()) check_for_updates();
    else log_to_folder(ANVIL_LOG_INFO, team_list_not_requested_log(ANVIL_VERSION));
}

LocalTime ManagerApp::shown_now() const {
    if (screenshot_ && screenshot_->list == "fetched") return LocalTime{2026, 12, 2, 19, 30};
    return local_time_now();
}

void ManagerApp::check_for_updates() {
    if (screenshot_) return;  // nothing is fetched in the screenshot mode
    if (!pin_pending_.valid() && !pin_) check_pin();
    if (!catalog_pending_.valid()) {
        catalog_by_check_ = true;
        catalog_pending_ = std::async(std::launch::async, fetch_catalog, seen_floor(trusted::CatalogFile::Plugins));
    }
}

void ManagerApp::get_current_list() {
    if (catalog_pending_.valid()) return;
    catalog_by_check_ = false;
    catalog_pending_ = std::async(std::launch::async, fetch_catalog, seen_floor(trusted::CatalogFile::Plugins));
}

ManagerApp::CatalogInputs ManagerApp::catalog_inputs() const {
    CatalogInputs in;
    if (!snapshot_) return in;
    if (const auto& report = snapshot_->report) {
        for (const cli::GamePlugin& plugin : report->plugins) {
            if (plugin.report.manifest) in.local.emplace_back(plugin.report.manifest->id, plugin.report.manifest->version.to_string());
        }
        for (const cli::GameModPlugin& plugin : report->mod_plugins) in.mods.push_back(plugin.id);
    }
    const auto& installation = snapshot_->installation;
    if (installation && installation->installed()) in.anvil_version = installation->dll_version;
    in.build = snapshot_->folder.build;
    return in;
}

std::vector<const CatalogPlugin*> ManagerApp::catalog_updates_here() const {
    if (!catalog_ || !snapshot_ || !snapshot_->report) return {};
    const CatalogInputs in = catalog_inputs();
    return catalog_updates(*catalog_, in.build, in.anvil_version, in.local, in.mods);
}

std::string ManagerApp::steam_elsewhere_text() const {
    return trf("Steam starts EU4 from {0}, not from this folder: the Manager cannot start the game here.", {u8(steam_elsewhere_)});
}

void ManagerApp::choose_game(const fs::path& dir) {
    game_ = dir.lexically_normal();
    gog_ = is_gog_folder(game_);
    steam_elsewhere_ = gog_ ? fs::path() : steam_starts_instead(steam_games_, game_);
    follow_language(game_);
    snapshot_.reset();
    plugins_.reset();
    crash_selected_.clear();
    crash_summaries_.clear();
    // The update card's Done and facts are the old folder's.
    update_done_from_.clear();
    if (!pin_run_ && snapshot_generation_ > 0) pin_end_ = {};  // not the relaunched Manager's first folder
    update_facts_.reset();
    update_changes_open_ = update_notes_open_ = false;
    crash_text_.clear();
    // A catalog download asked for in the folder before ends unused: its zip is
    // not offered for this one (downloaded() needs download_).
    download_.reset();
    set_log_text({});
    running_checked_ = {};
    running_started_ = 0;
    running_elsewhere_.clear();
    anvil_missed_ = false;
    launcher_opened_ = false;
    withdrawn_due_ = true;
    list_due_ = true;  // the team's list approves here once the folder is read (opt-in on)
    list_approved_.clear();
    holds_lifted_.clear();
    overrule_.reset();
    // The overlay's choice of this folder counts while the Manager has none (spec §9).
    overlay_choice_ = read_overlay_choice();
    if (checks_updates()) check_for_updates();
    if (settings_.game_folder != game_ && !screenshot_) {
        settings_.game_folder = game_;
        std::string error;
        save_manager_settings(settings_, error);
    }
    refresh();
}

void ManagerApp::refresh() {
    // During an update the folder is half written; poll_update reads it again at its end.
    if (game_.empty() || !package_ || update_run_) return;
    if (pending_.valid()) pending_.wait();
    const std::string build = screenshot_ ? screenshot_->build : std::string();
    pending_ = std::async(std::launch::async, [game = game_, package = &*package_, exe = exe_, build] {
        Snapshot snapshot;
        snapshot.folder = inspect_game_folder(game);
        if (!snapshot.folder.error.empty()) return snapshot;
        if (!build.empty()) snapshot.folder.build = build;  // a fixture's eu4.exe
        snapshot.installation = inspect_installation(*package, game, exe);
        std::error_code ec;
        if (fs::is_directory(game / "anvil", ec)) {
            cli::GameOptions options;
            options.game_dir = game;
            if (!build.empty()) options.build_of = [build](std::string_view) { return build.c_str(); };
            snapshot.report = cli::check_game(options);
        }
        snapshot.last_start = read_last_start(game / "anvil" / "data" / "anvil" / "last-start.toml");
        snapshot.crashes = crash_report_names(game / "anvil" / "crashes");
        // The last start crashed when the newest report is younger than the record
        // that start wrote (Overview's "Since last time").
        if (!snapshot.crashes.empty()) {
            const auto report_time = fs::last_write_time(game / "anvil" / "crashes" / widen(snapshot.crashes.front() + ".json"), ec);
            const bool has_report = !ec;
            const auto start_time = fs::last_write_time(game / "anvil" / "data" / "anvil" / "last-start.toml", ec);
            snapshot.last_start_crashed = has_report && (ec || report_time >= start_time);
        }
        return snapshot;
    });
}

// ADR 0026 point 17: a withdrawn version staged in the folder and not started yet is dropped before the game
// starts it. It waits for the folder to be read and for the first check of its game's processes, which the pin
// often arrives before. Not while EU4 runs from the folder: its updater does the same at its next check.
void ManagerApp::drop_withdrawn_due() {
    if (!withdrawn_due_ || screenshot_ || game_.empty() || !pin_ || !pin_->ok()) return;
    if (running_checked_ == std::chrono::steady_clock::time_point{} || running_ || read_only()) return;
    withdrawn_due_ = false;
    // The list of a verified pin stays in the folder, where the loader reads it at the next start.
    if (pin_->sequence > 0) {
        const std::string unkept = update::note_withdrawn(game_, pin_->sequence, pin_->withdrawn);
        if (!unkept.empty()) log_to_folder(ANVIL_LOG_WARNING, "Manager: cannot keep the list of withdrawn Anvil versions: " + unkept);
    }
    if (pin_->withdrawn.empty()) return;
    std::string dropped;
    const std::string why = update::drop_withdrawn(game_, pin_->withdrawn, dropped);
    if (!why.empty()) {
        log_to_folder(ANVIL_LOG_WARNING, "Manager: the Anvil team withdrew the staged version, but it cannot be dropped: " + why);
    } else if (!dropped.empty()) {
        log_to_folder(ANVIL_LOG_INFO, "Manager: the Anvil team withdrew Anvil " + dropped +
                                          "; it was staged and not started, so the game keeps the version before it");
        refresh();
    }
}

void ManagerApp::poll() {
    using namespace std::chrono;
    if (pending_.valid() && pending_.wait_for(0s) == std::future_status::ready) {
        snapshot_ = pending_.get();
        ++snapshot_generation_;
        crash_summaries_.folder_refreshed();  // a report the game was still writing is read again
        translations_.clear();   // a plugin installed or updated may bring other translations
        follow_language(game_);  // the overlay's setting may be new: the folder was installed or changed
        rebuild_plugins();       // its sources point into the new report
        overlay_choice_ = read_overlay_choice();  // the player may have chosen in the game meanwhile
        if (retry_elevated_due_) {
            // --retry-elevated: this Manager's package into the folder as administrator, once.
            retry_elevated_due_ = false;
            install_carried_as_administrator();
        }
    }
    if (pin_pending_.valid() && pin_pending_.wait_for(0s) == std::future_status::ready) {
        pin_ = pin_pending_.get();
        pin_checked_at_ = local_time_now();
        if (!pin_->log.empty()) log_to_folder(pin_->ok() ? ANVIL_LOG_INFO : ANVIL_LOG_WARNING, "Manager: the Anvil pin: " + pin_->log);
        if (!pin_->ok()) log_to_folder(ANVIL_LOG_WARNING, "Manager: the Anvil pin was not read: " + pin_->message);
        if (pin_->ok() && pin_->sequence > 0) record_seen(trusted::CatalogFile::Anvil, pin_->sequence);
        withdrawn_due_ = true;
    }
    // The folder read first: it says whether the opt-in is on.
    if (catalog_pending_.valid() && (snapshot_ || !pending_.valid()) &&
        catalog_pending_.wait_for(0s) == std::future_status::ready) {
        CatalogFetch fetch = catalog_pending_.get();
        catalog_error_ = fetch.error;
        catalog_signature_refused_ = fetch.signature_refused;
        if (!fetch.signature_log.empty()) {
            log_to_folder(fetch.signature_refused ? ANVIL_LOG_WARNING : ANVIL_LOG_INFO,
                          "catalog: GET " + trusted::catalog_fetch_url(trusted::CatalogFile::Plugins) + " -> " +
                              fetch.signature_log);
        }
        if (fetch.catalog) {
            catalog_ = std::move(fetch.catalog);
            catalog_fetched_ = true;
            trusted::note_accepted(trusted::CatalogFile::Plugins, fetch.sequence);
            record_seen(trusted::CatalogFile::Plugins, fetch.sequence);
        }
        // With the opt-in on, this request's list is the one that approves: no second request of it.
        const bool opt_in = snapshot_ && snapshot_->report && snapshot_->report->choices.anvil_toml.trusted_list;
        if (opt_in) optin_requested_ = list_due_ = true;
        take_list(list_requests_.take(fetch.list, opt_in              ? TeamListConsent::OptIn
                                                  : catalog_by_check_ ? TeamListConsent::ReleaseCheck
                                                                      : TeamListConsent::GetCurrentList,
                                      trusted::run_copies(), local_time_now(), seen_floor(trusted::CatalogFile::Trusted)));
    }
    // A download that arrives while the folder is read again or a step runs as
    // administrator waits for them, rather than being refused and lost.
    if (download_pending_.valid() && !pending_.valid() && !elevated_pending_.valid() &&
        download_pending_.wait_for(0s) == std::future_status::ready) {
        downloaded(download_pending_.get());
    }
    if (elevated_pending_.valid() && elevated_pending_.wait_for(0s) == std::future_status::ready) {
        elevated(elevated_pending_.get());
    }
    poll_update();
    poll_pin();
    const auto now = steady_clock::now();
    // The screenshot mode draws the folder alone: another game running on this machine would change the
    // picture and show its private path.
    if (!game_.empty() && !screenshot_ && now - running_checked_ > 1500ms) {
        running_checked_ = now;
        const bool was = running_;
        GameProcesses processes = game_processes(game_);
        running_ = processes.here;
        running_elsewhere_ = std::move(processes.elsewhere);
        if (running_) {
            launcher_opened_ = false;  // the note did its job
            anvil_missed_ = false;
            if (processes.here_started != 0) running_started_ = processes.here_started;
            // Without a record of the last start, this start loads what the files hold now.
            if (!was && snapshot_ && !snapshot_->last_start) plugins_take_effect();
        }
        if (was && !running_) {
            // Anvil opens anvil.log first thing once Windows loads its version.dll: a game that ended without
            // writing it ran without Anvil (issue #253). A benchmark series starts the game itself.
            const bool benchmark = benchmark_.busy() || benchmark_busy_;
            anvil_missed_ = !benchmark && anvil_installed() &&
                            anvil_missed_game(file_written(game_ / "anvil" / "anvil.log"), running_started_);
            running_started_ = 0;
        }
        // The game may have written logs and crash reports; a benchmark series
        // is read once it ends, not between its starts.
        if (was && !running_ && !benchmark_.busy()) refresh();
    }
    if (benchmark_busy_ && !benchmark_.busy()) refresh();
    benchmark_busy_ = benchmark_.busy();
    drop_withdrawn_due();
    holds_step();
    list_step();
    // The Manager's lines for anvil.log go into the folder only while no game of it runs (ADR 0013 point 6),
    // once the first check of its processes is made, and never between the starts of a benchmark series.
    const bool checked = running_checked_ != std::chrono::steady_clock::time_point{};
    folder_log_.flush(game_, screenshot_.has_value() || !checked || running_ || benchmark_.busy());
}

void ManagerApp::log_to_folder(AnvilLogLevel level, const std::string& message) {
    if (screenshot_) return;  // the screenshot mode writes nothing
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started_).count();
    folder_log_.add(manager_log_line(level, ms, message));
}

void ManagerApp::list_step() {
    using namespace std::chrono;
    if (screenshot_) return;  // nothing is fetched or written in the screenshot mode
    if (optin_fetch_.valid() && optin_fetch_.wait_for(0s) == std::future_status::ready) {
        const TeamListTaken taken = list_requests_.finish(optin_fetch_.get(), trusted::run_copies(), local_time_now(),
                                                          seen_floor(trusted::CatalogFile::Trusted));
        take_list(taken);
    }
    if (list_approving_.valid() && list_approving_.wait_for(0s) == std::future_status::ready) {
        const ListApprovalRun run = list_approving_.get();
        if (!run.error.empty()) log_to_folder(ANVIL_LOG_WARNING, "team's list: " + run.error);
        for (const ListApproved& a : run.approved) {
            log_to_folder(ANVIL_LOG_INFO, list_approval_line(a) + "; it loads when the game starts");
            list_approved_.push_back(a);
        }
        for (const ListApproved& a : run.failed) log_to_folder(ANVIL_LOG_WARNING, list_approval_line(a));
        if (!run.approved.empty() || !run.failed.empty()) refresh();
    }
    if (!list_due_ || list_requests_.busy() || list_approving_.valid() || elevated_pending_.valid() || update_run_) return;
    // The folder read, its processes checked: the Manager approves only while the game of the folder
    // does not run and no benchmark series is on (ADR 0013 point 6).
    const bool checked = running_checked_ != steady_clock::time_point{};
    if (game_.empty() || !snapshot_ || !snapshot_->report || pending_.valid() || !checked || running_ ||
        benchmark_.busy()) {
        return;
    }
    const cli::GameReport& report = *snapshot_->report;
    if (!report.choices.anvil_toml.trusted_list) {
        list_due_ = false;
        return;
    }
    // An Anvil before 1.29 does not know the list: what it approved would show as the player's.
    if (const std::string locked = list_locked(); !locked.empty()) {
        list_due_ = false;
        log_to_folder(ANVIL_LOG_INFO, "team's list: nothing approved: " + locked);
        return;
    }
    const std::shared_ptr<const trusted::List> list = trusted::run_copies().approving();
    if (list == nullptr) {
        if (optin_requested_) {
            list_due_ = false;  // the request of this start brought nothing: no retry
            return;
        }
        if (catalog_pending_.valid()) return;  // it brings the list too
        optin_requested_ = true;
        if (list_requests_.begin(TeamListConsent::OptIn)) optin_fetch_ = std::async(std::launch::async, fetch_team_list);
        return;
    }
    list_due_ = false;
    const fs::path user = report.user_dir.empty() ? eu4_user_dir(game_) : fs::path(widen(report.user_dir));
    list_approving_ = std::async(std::launch::async, [game = game_, user, ids = report.inventory.local_ids(), list] {
        return approve_listed(game, user, ids, *list);
    });
}

void ManagerApp::holds_step() {
    using namespace std::chrono;
    if (screenshot_ || game_.empty() || !snapshot_ || !snapshot_->report || pending_.valid()) return;
    if (holds_generation_ == snapshot_generation_) return;
    // The folder read and its processes checked: written only while the game of the folder does not run and
    // no benchmark series or elevated step is on (ADR 0013 point 6); a later snapshot tries again.
    const bool checked = running_checked_ != steady_clock::time_point{};
    if (!checked || running_ || benchmark_.busy() || elevated_pending_.valid() || list_approving_.valid() || update_run_) return;
    holds_generation_ = snapshot_generation_;
    // An Anvil before 1.29 refuses a trust.toml with [[held]], and with it every plugin from a mod; it holds
    // nothing either. A later snapshot, after Anvil is updated, writes the holds.
    if (!list_locked().empty()) return;
    std::error_code ec;
    if (!fs::is_directory(game_ / "anvil", ec) || !snapshot_->report->cannot_check.empty()) return;
    if (game_running(game_)) {
        running_ = true;
        return;
    }
    // While catalog/keys.json lists no key, no fetched copy verifies: the built-in copy holds (ADR 0021).
    const std::shared_ptr<const trusted::List> list = trusted::run_copies().holding();
    HoldsPlan plan;
    std::string error;
    if (!update_holds(game_ / "anvil" / "trust.toml", holdable_plugins(*snapshot_->report), marks_of(*list), plan, error)) {
        log_to_folder(ANVIL_LOG_WARNING, "team's list: no hold was written into trust.toml: " + error);
        return;
    }
    for (const HoldChange& change : plan.added) log_to_folder(ANVIL_LOG_WARNING, hold_added_line(change));
    for (const HoldChange& change : plan.lifted) {
        log_to_folder(ANVIL_LOG_INFO, hold_lifted_line(change));
        // The entry says it once (A5): on its page for the rest of this run.
        const std::string date = change.cleared ? change.cleared->date : std::string();
        const std::string reason = change.cleared ? change.cleared->reason : std::string();
        holds_lifted_[change.hold.id] = reason.empty() ? trf("The Anvil team took back its mark on {0}.", {date})
                                                       : trf("The Anvil team took back its mark on {0}: {1}", {date, reason});
    }
    for (const Hold& hold : plan.dropped) log_to_folder(ANVIL_LOG_INFO, hold_dropped_line(hold));
    if (plan.changed()) refresh();
}

void ManagerApp::set_list_opt_in(bool on) {
    // The game may have started since the page was drawn: it writes the switch then (one writer, ADR 0013 point 6).
    if (game_.empty() || !may_write_now(tr("Nothing changed"))) return;
    if (const std::string locked = list_locked(); on && !locked.empty()) {
        failed(tr("Nothing changed"), locked);
        return;
    }
    std::string error;
    const fs::path toml = game_ / "anvil" / "anvil.toml";
    if (!set_trusted_list(toml, on, error)) {
        std::optional<Elevation> retry;
        if (error.find("error 5)") != std::string::npos) {
            retry = write_retry(
                kPlayerToml, read_text_file(toml, 4u << 20),
                [on](const fs::path& copy, std::string& e) { return set_trusted_list(copy, on, e); },
                tr("anvil.toml was not changed"), [this, on](const ElevatedResult&) { list_opt_in_written(on); });
        }
        failed(tr("anvil.toml was not changed"), error, std::move(retry));
        return;
    }
    list_opt_in_written(on);
    refresh();
}

void ManagerApp::list_opt_in_written(bool on) {
    log_to_folder(ANVIL_LOG_INFO, on ? "the player turned on Approve from the team's list (trusted_list in anvil.toml)"
                                     : "the player turned off Approve from the team's list (trusted_list in anvil.toml); "
                                       "its approvals stay");
    if (on) {
        offer_id_.clear();  // the offer of the switch is answered
        // Turning it on requests the list and approves at once (ADR 0016 point 24).
        if (list_requests_.begin(TeamListConsent::TurnOn)) optin_fetch_ = std::async(std::launch::async, fetch_team_list);
        list_due_ = true;
    }
}

void ManagerApp::take_list(const TeamListTaken& taken) {
    log_to_folder(taken.level, taken.log);
    if (taken.approved_nothing) {
        // Offline, or a list that does not validate: plugins wait for the player (ADR 0016 point 18).
        list_due_ = false;
        log_to_folder(ANVIL_LOG_INFO, mui::kTeamListApprovedNothing);
    }
    if (!taken.replaced) return;
    record_seen(trusted::CatalogFile::Trusted, taken.sequence);
    refresh();  // the source levels and warnings of the Plugins page come from the freshest copy
}

int64_t ManagerApp::seen_floor(trusted::CatalogFile file) const {
    return game_.empty() ? 0 : trusted::read_catalog_seen(game_ / "anvil").of(file);
}

void ManagerApp::record_seen(trusted::CatalogFile file, int64_t sequence) {
    if (sequence <= 0 || game_.empty() || screenshot_ || running_ || game_running(game_)) return;
    std::error_code ec;
    if (!fs::is_directory(game_ / "anvil", ec)) return;  // no install: nothing to record in
    std::string error;
    if (!trusted::record_catalog_seen(game_ / "anvil", file, sequence, error)) {
        log_to_folder(ANVIL_LOG_WARNING, "cannot record " + std::string(trusted::plain_name(file)) + "'s sequence " +
                                             std::to_string(sequence) + " in catalog-seen.toml: " + error);
    }
}

// A benchmark series locks every page but its own; a zip dropped or downloaded
// meanwhile must not change the plugins between its starts.
FolderActivity ManagerApp::folder_activity(bool needs_anvil) const {
    FolderActivity a;
    a.series = benchmark_.busy();
    a.game_running = running_;
    a.elevating = elevated_pending_.valid();
    a.updating = update_run_.has_value();
    // A list approval writes trust.toml from its own thread: no other write meanwhile.
    a.reading = pending_.valid() || list_approving_.valid();
    a.anvil_read = !needs_anvil || (snapshot_ && snapshot_->report);
    return a;
}

bool ManagerApp::read_only() const { return write_block(folder_activity()) != WriteBlock::None; }

bool ManagerApp::may_write_now(const char* title, bool needs_anvil) {
    const WriteCheck check = check_write_now(folder_activity(needs_anvil), [this] { return !game_.empty() && game_running(game_); });
    if (check.game_seen_now) running_ = true;  // the pages lock at once, not at the next poll
    if (check.block == WriteBlock::None) return true;
    show_message(title, write_block_reason(check.block));
    return false;
}

bool ManagerApp::anvil_installed() const {
    return snapshot_ && snapshot_->installation && snapshot_->installation->dll == Installation::Dll::Anvil;
}

void ManagerApp::show_work() {
    // The window's title and its taskbar button show the running work (Forge 2, §6.1).
    if (screenshot_) return;
    if (pin_run_) {
        ui::set_window_work(window_, tr("Updating Anvil"));
        ui::set_taskbar_progress(window_, ui::TaskbarState::Normal, pin_progress_fraction());
    } else if (update_run_) {
        const UpdateCounts counts = update_counts();
        ui::set_window_work(window_, tr("Updating Anvil"));
        ui::set_taskbar_progress(window_, ui::TaskbarState::Normal,
                                 counts.steps == 0 ? 0.0 : static_cast<double>(counts.done) / static_cast<double>(counts.steps));
    } else if (const std::optional<double> series = benchmark_.series_progress()) {
        ui::set_window_work(window_, tr("Benchmark series running"));
        ui::set_taskbar_progress(window_, ui::TaskbarState::Normal, *series);
    } else {
        ui::set_window_work(window_, "");
        ui::set_taskbar_progress(window_, ui::TaskbarState::None);
    }
}

void ManagerApp::draw() {
    poll();
    show_work();
    if (shot_dialog_.starts_with("send-") && settled()) {
        // send-<status>[-tomorrow]: the receiver's answer under the Send button;
        // send-unreadable: post_report's error for an answer whose status it cannot read.
        const std::string rest = shot_dialog_.substr(5);
        const bool tomorrow = rest.ends_with("-tomorrow");
        SendOutcome outcome;
        if (rest == "unreadable") {
            // 12150: ERROR_WINHTTP_HEADER_NOT_FOUND.
            outcome.error = trf("no readable answer from bench.happydwarf.dev (error {0})", {"12150"});
        } else {
            outcome.status = std::atoi(rest.c_str());
            outcome.body = tomorrow ? R"({"message":"","retry":"tomorrow"})" : R"({"message":""})";
        }
        page_ = "Benchmark";
        benchmark_.show_send_outcome(game_, outcome);
        shot_dialog_.clear();
    }
    if (shot_dialog_ == "denied" && settled()) {
        // An install Windows refused, with the offer to retry it as administrator.
        const std::string what = tr("Anvil was not fully installed");
        Elevation e;
        e.step.game = game_;
        e.what = what;
        failed(what, std::string(kManagerExe) + ": " + trf("{0} (error {1})", {tr("cannot copy the Manager"), "5"}),
               std::move(e));
        shot_dialog_.clear();
    }
    if (shot_dialog_ == "denied-approve" && settled()) {
        // An approval Windows refused before it changed anything, with the same offer.
        const std::string what = tr("The plugin was not approved");
        Elevation e;
        e.step.kind = ElevatedStep::Kind::Approve;
        e.step.game = game_;
        e.what = what;
        failed(what, trf("Windows refused access to {0} (error {1}); nothing was changed", {u8(game_ / "anvil"), "5"}),
               std::move(e));
        shot_dialog_.clear();
    }
    if (shot_dialog_.starts_with("not-now:") && settled()) {
        // not-now:<reading|elevating|running|series>: the write gate's refusal of a zip dropped then.
        const std::string why = shot_dialog_.substr(8);
        const WriteBlock block = why == "reading"     ? WriteBlock::Reading
                                 : why == "elevating" ? WriteBlock::Elevating
                                 : why == "series"    ? WriteBlock::Series
                                                      : WriteBlock::GameRunning;
        show_message(tr("Not now"), write_block_reason(block));
        shot_dialog_.clear();
    }
    if ((shot_dialog_ == "try-again" || shot_dialog_ == "go-back") && settled()) {
        // With --update rolled or kept: the confirmation of the card's or the Installation card's switch.
        const UpdateView view = update_view();
        if (shot_dialog_ == "try-again") ask_switch({view.to, view.from, true});
        if (shot_dialog_ == "go-back") ask_switch({view.from, view.to, false});
        shot_dialog_.clear();
    }
    if (shot_dialog_ == "elevating" && settled()) {
        shot_elevating_ = true;
        shot_dialog_.clear();
    }
    if (shot_dialog_ == "approve" && settled() && snapshot_ && snapshot_->report) {
        // The approval prompt of the selected plugin from a mod, as its [Approve...] opens it.
        for (const cli::GameModPlugin& m : snapshot_->report->mod_plugins) {
            if (m.id == plugins_tab_.selected && can_approve_shown(m)) {
                approve_ = m;
                approve_ack_ = false;
                open_approve_ = true;
            }
        }
        shot_dialog_.clear();
    }
    if (shot_dialog_.starts_with("download:") && settled() && catalog_) {
        // The catalog plugin's [Install...] prompt (or its refusal of a withdrawn pin).
        for (const CatalogPlugin& plugin : catalog_->plugins) {
            if (plugin.id == shot_dialog_.substr(9)) {
                page_ = "Catalog";
                download_ = plugin;
                open_download_ = true;
            }
        }
        shot_dialog_.clear();
    }
    if (shot_dialog_.starts_with("list-") && settled() && snapshot_ && snapshot_->report) {
        const std::string& selected = plugins_tab_.selected;
        if (shot_dialog_ == "list-on") plugins_tab_.ask(mui::list_on_confirm());
        if (shot_dialog_ == "list-off") {
            size_t approved = 0;
            for (const cli::GameModPlugin& m : snapshot_->report->mod_plugins) approved += m.approved_by == "list" ? 1 : 0;
            plugins_tab_.ask(mui::list_off_confirm(std::max<size_t>(approved, 1)));
        }
        if (shot_dialog_ == "list-failed") {
            list_requests_.optin_error = list_requests_.state.error.empty() ? std::string("12007") : list_requests_.state.error;
        }
        for (const cli::GameModPlugin& m : snapshot_->report->mod_plugins) {
            if (m.id != selected) continue;
            if (shot_dialog_ == "list-offer") {
                offer_id_ = m.id;
                offer_version_ = m.version;
            }
            if (shot_dialog_ == "list-approved") list_approved_.push_back(ListApproved{0, m.id, m.version, m.mod, m.hash, ""});
        }
        shot_dialog_.clear();
    }
    if (shot_dialog_.starts_with("zip:") && settled() && snapshot_) {
        open_zip(fs::path(widen(shot_dialog_.substr(4))));
        shot_dialog_.clear();
    }
    if (shot_dialog_ == "load-anyway" && settled() && plugins_) {
        // The selected plugin's [Load it anyway...] (ADR 0016 A4), on a fixture with its hold (fixture.py --held).
        for (size_t i = 0; i < plugins_->model.plugins.size(); ++i) {
            if (plugins_->model.plugins[i].id == plugins_tab_.selected) ask_load_anyway(i);
        }
        shot_dialog_.clear();
    }
    if (shot_dialog_ == "mark-cleared" && settled()) {
        // The banner of a hold the team's list lifted in this run (A5), which the screenshot mode never writes.
        holds_lifted_[plugins_tab_.selected] =
            trf("The Anvil team took back its mark on {0}: {1}", {"2026-12-09", "The report was about another plugin with the same id."});
        shot_dialog_.clear();
    }
    if (!shot_dialog_.empty() && settled() && snapshot_ && snapshot_->installation && package_) {
        const bool uninstall = shot_dialog_ == "uninstall";
        if (!uninstall || snapshot_->installation->installed()) start_plan(uninstall);
        shot_dialog_.clear();
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    // The window is the whole client area, so it has no border or rounded corners of its own;
    // the sidebar and the page fill it, and the page scrolls on its own.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("Anvil Manager", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar |
                     ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(3);
    // The sidebar only once there is a game to start and pages to show.
    const bool shell = package_ && !game_.empty() && !(snapshot_ && !snapshot_->folder.error.empty());
    if (shell) {
        // Below about 900 px at 100 % the sidebar folds to a rail of icons, so the
        // Plugins list and its detail keep their room (docs/ui-design-system.md, "Shell").
        const float font = ImGui::GetFontSize();
        const bool rail = viewport->WorkSize.x < font * 53.0f;
        ImGui::PushStyleColor(ImGuiCol_ChildBg, kBackground);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, std::round(10 * font / kBodyPx)));
        ImGui::BeginChild("sidebar", ImVec2(std::round(font * (rail ? 3.3f : 12.0f)), 0), ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar);
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
        draw_sidebar(rail);
        ImGui::EndChild();
        // Its edge: one line of the separators' colour.
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(max.x - 0.5f, min.y), ImVec2(max.x - 0.5f, max.y), ImGui::GetColorU32(kLine));
        ImGui::SameLine(0, 0);
    }
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    // A page's padding is 20 by 24 px (Forge 2 §6.2).
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(::anvil::ui::px(24)), std::round(::anvil::ui::px(20))));
    ImGui::BeginChild("page", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (!package_) {
        ::anvil::ui::title("Anvil Manager " ANVIL_VERSION);
        banner("broken", Tone::Bad, trf("This AnvilManager.exe is broken: {0}. Download it again from {1}.", {package_error_, net::kReleasesUrl}));
    } else if (!shell) {
        ::anvil::ui::title("Anvil Manager " ANVIL_VERSION);
        draw_first_run();
    } else {
        draw_page();
    }
    ImGui::EndChild();
    draw_modals();
    ImGui::End();
}

void ManagerApp::draw_sidebar(bool rail) {
    const float px = ImGui::GetFontSize() / kBodyPx;
    const float pad = std::round((rail ? 8 : 12) * px);
    const ImGuiStyle& style = ImGui::GetStyle();

    // Play EU4: the window's main action, on top of everything else.
    const bool no_game = snapshot_ && !snapshot_->folder.error.empty();  // nothing here to start
    // It yields to the update card (Forge 2 §6.2): plain while an update is offered, runs or failed, and
    // off while it runs.
    const UpdateView update = update_view();
    const bool yields = update.state == UpdateState::Ready || update.state == UpdateState::Blocked ||
                        update.state == UpdateState::Running || update.state == UpdateState::Failed;
    ImGui::SetCursorPosX(pad);
    ImGui::BeginDisabled(running_ || no_game || benchmark_.busy() || !steam_elsewhere_.empty() ||
                         update.state == UpdateState::Running);
    const fs::path gog_start = gog_ ? gog_program(game_) : fs::path();
    const char* play_word = running_ ? tr("EU4 is running") : tr("Play EU4");
    const std::string play = rail ? std::string("###play") : std::string(play_word) + "###play";
    const float play_width = ImGui::GetContentRegionAvail().x - pad;
    const ImVec2 play_size(play_width, ImGui::GetFrameHeight() + style.FramePadding.y);
    if (yields ? ImGui::Button(play.c_str(), play_size) : primary_button(play.c_str(), play_size)) {
        const bool started = launch_game(gog_start);
        launcher_opened_ = started && gog_;
        if (!started && gog_) {
            show_message(tr("The Paradox launcher did not start"), trf("Windows could not open {0}.", {u8(gog_start)}));
        } else if (!started) {
            show_message(tr("Steam did not start"), tr("Windows could not open steam://rungameid/236850. Is Steam installed?"));
        }
    }
    if (rail) {
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        draw_play_glyph(ImGui::GetWindowDrawList(), ImVec2((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f),
                        ImGui::GetTextLineHeight() * 0.62f, ImGui::GetColorU32(yields ? kText : kOnEmber));
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        const std::string tip = !steam_elsewhere_.empty() ? steam_elsewhere_text()
                                : gog_ ? tr("Opens the Paradox launcher, as GOG does. Press Play there.")
                                       : tr("Starts the game through Steam");
        if (rail) {
            ImGui::SetTooltip("%s\n%s", play_word, tip.c_str());
        } else {
            ImGui::SetTooltip("%s", tip.c_str());
        }
    }

    // What waits for the player, in one line under Play (Forge 2 §6.2).
    const mui::LookCounts look = plugins_ ? mui::look_counts(plugins_->model) : mui::LookCounts{};
    if (!rail) {
        ImGui::Dummy(ImVec2(0, std::round(2 * px)));
        ImGui::SetCursorPosX(pad);
        const Tone tone = look.total() == 0 ? Tone::Good : look.bad ? Tone::Bad : Tone::Warn;
        const float g = std::round(::anvil::ui::meta_size() * 0.9f);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ::anvil::ui::begin_meta();
        const float line = ImGui::GetTextLineHeight();
        ::anvil::ui::tone_glyph(ImGui::GetWindowDrawList(), ImVec2(at.x, at.y + std::round((line - g) * 0.5f)), g, tone);
        ImGui::SetCursorPosX(pad + g + std::round(6 * px));
        ImGui::PushStyleColor(ImGuiCol_Text, kTextWeak);
        ImGui::PushTextWrapPos(ImGui::GetWindowWidth() - pad);
        ImGui::TextWrapped("%s", look.total() == 0 ? tr("Nothing waits for you")
                                                   : trn("{0} plugin needs a look|{0} plugins need a look",
                                                         static_cast<long long>(look.total()))
                                                         .c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        ::anvil::ui::end_meta();
    }
    ImGui::Dummy(ImVec2(0, std::round(8 * px)));

    // The pages in three groups parted by a gap: what a player uses, the tools, About.
    // While a benchmark series runs, every page but Benchmark is locked.
    // While an Anvil update runs, every page but Overview, where its card is (no series starts meanwhile).
    const bool locked = benchmark_.busy();
    const bool updating = update.state == UpdateState::Running;
    if (locked) page_ = "Benchmark";
    if (updating) page_ = "Overview";
    const size_t updates = snapshot_ ? catalog_updates_here().size() : 0;
    const size_t crashed = snapshot_ && snapshot_->last_start_crashed ? 1 : 0;
    const auto entry = [&](NavEntry e) {
        ImGui::BeginDisabled((locked && std::string_view(e.id) != "Benchmark") || (updating && std::string_view(e.id) != "Overview"));
        if (nav_item(e, page_ == e.id, rail)) page_ = e.id;
        ImGui::EndDisabled();
    };
    const auto gap = [&] {
        if (rail) {
            ImGui::Dummy(ImVec2(0, std::round(4 * px)));
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            ImGui::GetWindowDrawList()->AddLine(ImVec2(at.x + pad, at.y), ImVec2(at.x + w - pad, at.y), ImGui::GetColorU32(kLine));
            ImGui::Dummy(ImVec2(0, std::round(5 * px)));
        } else {
            ImGui::Dummy(ImVec2(0, std::round(12 * px)));
        }
    };
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, std::round(2 * px)));
    // An Anvil update this Manager offers counts on Overview, where its card is.
    entry({N_("Overview"), NavIcon::Overview, update.offered() ? size_t{1} : size_t{0}, false,
           update.offered() ? trf("Anvil {0} is ready to install", {update.to}) : std::string()});
    // What waits for the player rides on the entry (ui-guidelines §5): plugins
    // to approve, and updates in the catalog (ADR 0006).
    entry({N_("Plugins"), NavIcon::Plugins, look.total(), true,
           look.total() > 0 ? trf("Plugins: {0} need approval, {1} withdrawn or harmful",
                                  {std::to_string(look.waits), std::to_string(look.warned)})
                            : std::string(),
           look.bad});
    entry({N_("Catalog"), NavIcon::Catalog, updates, false,
           updates > 0 && rail ? std::string(tr("Catalog")) + " (" + std::to_string(updates) + ")" : std::string()});
    gap();
    entry({N_("Crashes"), NavIcon::Crashes, crashed, false, crashed > 0 ? std::string(tr("The game crashed last time")) : std::string()});
    entry({N_("Benchmark"), NavIcon::Benchmark});
    entry({N_("Log"), NavIcon::Log});
    gap();
    entry({N_("About"), NavIcon::About});
    ImGui::PopStyleVar();

    // The foot names the game and the installed Anvil; the game's Change... is on Overview.
    if (rail) return;
    const std::string build = snapshot_ && snapshot_->folder.error.empty() ? snapshot_->folder.build : std::string();
    const std::string game = "EU4" + (build.empty() ? std::string() : " " + build_version(build)) + ", " + (gog_ ? "GOG" : "Steam");
    const Installation* inst = snapshot_ && snapshot_->installation ? &*snapshot_->installation : nullptr;
    const std::string anvil_words = inst != nullptr && inst->dll == Installation::Dll::Anvil
                                        ? "Anvil " + (update.state == UpdateState::None ? inst->dll_version : update.state == UpdateState::Done ? update.to : update.from) +
                                              (update.offered() ? std::string(" · ") + tr("update ready") : std::string())
                                    : inst != nullptr ? std::string(tr("Anvil is not installed"))
                                                      : std::string();
    ::anvil::ui::begin_meta();
    const float lines = ImGui::GetTextLineHeightWithSpacing() * (anvil_words.empty() ? 1.0f : 2.0f);
    const float bottom = ImGui::GetWindowHeight() - style.WindowPadding.y - lines - std::round(4 * px);
    if (ImGui::GetCursorPosY() < bottom) ImGui::SetCursorPosY(bottom);
    ImGui::SetCursorPosX(pad);
    ImGui::TextColored(::anvil::ui::kTextDim, "%s", game.c_str());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", u8(game_).c_str());
    if (!anvil_words.empty()) {
        ImGui::SetCursorPosX(pad);
        ImGui::TextColored(::anvil::ui::kTextDim, "%s", anvil_words.c_str());
    }
    ::anvil::ui::end_meta();
}

void ManagerApp::draw_page() {
    draw_notices();
    if (page_ != "Overview") ::anvil::ui::title(tr(page_.c_str()));  // Overview's headline is its title
    if (!snapshot_) {
        weak(tr("Reading the game folder..."));
        return;
    }
    if (page_ == "Catalog") {
        draw_catalog_tab();
    } else if (page_ == "Plugins") {
        draw_plugins_tab();
    } else if (page_ == "Benchmark") {
        draw_benchmark_tab();
    } else if (page_ == "Crashes") {
        draw_crashes_tab();
    } else if (page_ == "Log") {
        draw_log_tab();
    } else if (page_ == "About") {
        draw_about_tab();
    } else {
        page_ = "Overview";
        draw_overview_tab();
    }
}

// What concerns every page: the game's build, a game that runs, a series that
// runs. Each notice is a banner with its action inside (docs/ui-design-system.md, "Banner").
void ManagerApp::draw_notices() {
    const float before = ImGui::GetCursorPosY();
    if (snapshot_ && snapshot_->folder.error.empty() && snapshot_->folder.build.empty()) {
        // What happens, then the core's diagnosis: the cause with the step that fixes it,
        // and the DLLs of other programs next to eu4.exe when it names them (design §6).
        begin_banner("unknown-build", Tone::Warn);
        ::anvil::ui::strong_wrapped(tr("Plugins that hook the game won't load with this eu4.exe."));
        for (const i18n::Message& part : i18n::unknown_build_parts(snapshot_->folder.unknown_build)) {
            if (!part.empty()) wrapped(i18n::text(part));
        }
        if (snapshot_->folder.gog && !snapshot_->folder.gog_version.empty()) {
            weak(trf("GOG calls this version {0}.", {snapshot_->folder.gog_version}));
        }
        end_banner(Tone::Warn);
    }
    if (launcher_opened_ && !running_) {
        banner("launcher", Tone::Info,
               tr("The Paradox launcher opens: press Play there and Anvil loads with the game. On its first start it shows Paradox's EULA before Play. Only you can accept it; it comes from the launcher, not from Anvil."));
    }
    if (benchmark_.busy()) {
        banner("series", Tone::Warn, tr("A start-up benchmark series is running: EU4 starts and quits by itself. The other "
                                        "pages are locked until the series ends."));
    } else if (running_) {
        banner("running", Tone::Warn, tr("EU4 is running from this folder. Close the game to change Anvil, plugins or "
                                         "settings; until then the Manager only shows them."));
    } else if (!running_elsewhere_.empty() && anvil_installed()) {
        // Steam starts its own copy whatever folder the Manager shows (issue #253).
        const fs::path& other = running_elsewhere_.front();
        begin_banner("elsewhere", Tone::Warn);
        wrapped(trf("EU4 is running from {0}, not from the folder Anvil is installed in.", {u8(other)}));
        if (text_button(tr("Switch to that folder"))) {
            const fs::path chosen = other;  // choose_game clears running_elsewhere_
            choose_game(chosen);
        }
        end_banner(Tone::Warn);
    }
    if (!steam_elsewhere_.empty() && !running_ && running_elsewhere_.empty() && !benchmark_.busy()) {
        // Play is off: steam://rungameid would start Steam's own folder, not this one.
        begin_banner("steam-elsewhere", Tone::Info);
        wrapped(steam_elsewhere_text());
        if (text_button(tr("Switch to that folder"))) {
            const fs::path chosen = steam_elsewhere_;  // choose_game sets steam_elsewhere_ again
            choose_game(chosen);
        }
        end_banner(Tone::Info);
    }
    if (anvil_missed_ && !running_ && !benchmark_.busy()) {
        begin_banner("missed", Tone::Warn);
        wrapped(tr("The game ran, but Anvil did not load."));
        if (text_button(tr("What to check"))) open_url(kTroubleshootingUrl);
        end_banner(Tone::Warn);
    }
    if (!manager_settings_error().empty()) {
        banner("settings-error", Tone::Bad, trf("The Manager's settings were not saved: {0}", {manager_settings_error()}));
    }
    if (ImGui::GetCursorPosY() > before) ImGui::Spacing();
}

void ManagerApp::draw_first_run() {
    if (snapshot_ && !snapshot_->folder.error.empty()) {
        banner("folder-error", Tone::Bad, u8(game_) + ": " + snapshot_->folder.error + ".");
        ImGui::Spacing();
    }
    wrapped(tr("Choose the Europa Universalis IV folder: the one with eu4.exe."));
    ImGui::Spacing();
    // One card per copy Steam or GOG lists; the first one's Use is the view's main action.
    bool first = true;
    const auto use = [&](const char* store, const fs::path& game) {
        ImGui::PushID(u8(game).c_str());
        begin_card("game");
        const char* label = tr("Use");
        ImGui::TextUnformatted(store);
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - ::anvil::ui::button_width(label)));
        if (first ? primary_button(label) : ImGui::Button(label)) choose_game(game);
        weak_wrapped(u8(game));
        end_card();
        first = false;
        ImGui::PopID();
    };
    if (!steam_games_.empty()) {
        weak(tr("Steam has the game here:"));
        for (const fs::path& game : steam_games_) use("Steam", game);
        ImGui::Spacing();
    }
    if (gog_game_) {
        weak(tr("GOG has the game here:"));
        use("GOG", *gog_game_);
        ImGui::Spacing();
    }
    if (steam_games_.empty() && !gog_game_) state_row(anvil::ui::Glyph::Off, tr("Neither Steam nor GOG lists the game."), kTextWeak);
    if (ImGui::Button(tr("Choose the folder..."))) {
        if (const auto dir = pick_folder(window_, game_)) choose_game(*dir);
    }
}

// Overview (Forge 2 §6.3): the state in one headline, the counts, what needs a
// look, what is new since the last start, what the next start does and the
// installation. It took the Anvil page's place and its content.
void ManagerApp::draw_overview_tab() {
    const Installation& inst = *snapshot_->installation;
    const std::string& version = package_->version;
    const bool installed = inst.dll == Installation::Dll::Anvil;
    const auto& report = snapshot_->report;
    const mui::Snapshot* model = nullptr;
    if (report && report->cannot_check.empty()) {
        if (!plugins_) rebuild_plugins();
        if (plugins_) model = &plugins_->model;
    }
    const mui::LookCounts look = model != nullptr ? mui::look_counts(*model) : mui::LookCounts{};
    size_t loads = 0, with_anvil = 0;
    std::vector<std::string> changers, waiting;
    if (model != nullptr) {
        for (const mui::PluginSnap& p : model->plugins) {
            if (p.next.loads) {
                ++loads;
                if (p.origin == mui::Origin::WithAnvil) ++with_anvil;
                if (p.changes_game) changers.push_back(p.name);
            }
            if (mui::waits_for_approval(p)) waiting.push_back(p.name);
        }
    }
    const std::string& build = snapshot_->folder.build;
    const std::string game_words =
        "EU4" + (build.empty() ? std::string() : " " + build_version(build)) + " (" + (gog_ ? "GOG" : "Steam") + ")";

    // 1. The headline: the state's icon in a 48 px square, the title and one line.
    // An installation that differs from this Manager's package (files, version, the
    // Manager's copy) is one more thing to look at: its banner follows the headline.
    const bool nothing = inst.intact() && inst.dll_version == version && inst.manager_current;
    const bool unchecked = installed && report && !report->cannot_check.empty();
    // The update card's state; its versions are the ones the page names (the screenshot mode makes them up).
    const UpdateView update = update_view();
    const std::string installed_version = update.state == UpdateState::None ? inst.dll_version
                                          : update.state == UpdateState::Done ? update.to
                                                                              : update.from;
    const size_t to_look = look.total() + ((installed && !nothing) || update.offered() ? 1 : 0);
    Tone tone = Tone::Good;
    std::string headline;
    if (running_) {
        tone = Tone::Info;
        headline = tr("EU4 is running");
    } else if (!installed) {
        tone = Tone::Warn;
        headline = tr("Anvil is not installed");
    } else if (unchecked) {
        tone = Tone::Bad;
        headline = tr("Cannot check the plugins");
    } else if (to_look == 0) {
        headline = tr("Ready to play");
    } else {
        tone = look.bad ? Tone::Bad : Tone::Warn;
        headline = trn("Ready, with {0} thing to look at|Ready, with {0} things to look at", static_cast<long long>(to_look));
    }
    const std::string line =
        unchecked   ? report->cannot_check
        : installed ? trn("Anvil {1} is installed for {2}. {0} plugin loads at the next start.|"
                          "Anvil {1} is installed for {2}. {0} plugins load at the next start.",
                          static_cast<long long>(loads), {installed_version, game_words})
        : inst.harmony
            ? trf("{0} starts with Harmony. Install Anvil to load plugins.", {game_words})
            : trf("{0} starts as usual (vanilla). Install Anvil to load plugins.", {game_words});
    {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float square = std::round(mui::px(48));
        draw->AddRectFilled(at, ImVec2(at.x + square, at.y + square),
                            ImGui::GetColorU32(::anvil::ui::with_alpha(::anvil::ui::tone_color(tone), 0.14f)), mui::px(10));
        const float g = std::round(mui::px(26));
        ::anvil::ui::tone_glyph(draw, ImVec2(at.x + std::round((square - g) * 0.5f), at.y + std::round((square - g) * 0.5f)), g, tone);
        ImGui::SetCursorScreenPos(ImVec2(at.x + square + std::round(mui::px(16)), at.y));
        ImGui::BeginGroup();
        ImGui::PushFont(::anvil::ui::g_title_font, ::anvil::ui::title_size());
        ImGui::TextUnformatted(headline.c_str());
        ImGui::PopFont();
        weak_wrapped(line);
        ImGui::EndGroup();
        const float bottom = at.y + square;
        if (ImGui::GetCursorScreenPos().y < bottom) ImGui::Dummy(ImVec2(0, bottom - ImGui::GetCursorScreenPos().y));
        ImGui::Spacing();
    }

    // 2. After a rollback (ADR 0026 point 7), its card first.
    const bool rolled_shot = screenshot_ && screenshot_->update == "rolled";
    const std::string rolled_from = rolled_shot ? update.to : installed ? inst.rolled_back_from : std::string();
    if (!rolled_from.empty()) draw_rollback_card(rolled_shot ? update.from : inst.current_version, rolled_from);

    // The update card while the folder has an Anvil of another version (after Not now, a row
    // of Needs a look); else installing, repairing or replacing, while there is something to do.
    if (update.state != UpdateState::None && update.state != UpdateState::Later) {
        draw_update_card(update);
    } else if (update.state == UpdateState::None && !nothing) {
        draw_install_state();
    }

    if (updates_now() == ::anvil::update::Updates::Ask) draw_updates_question();

    // A row of a pane: the icon's square, a bold title, a weak line and one button at the right.
    const auto row = [&](const char* id, Tone row_tone, const std::string& row_title, const std::string& row_line, const char* action,
                         bool tonal) {
        ImGui::PushID(id);
        const float avail = ImGui::GetContentRegionAvail().x;
        const float button = action != nullptr ? mui::button_width(action) : 0.0f;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ::anvil::ui::draw_icon_square(ImGui::GetWindowDrawList(), at, row_tone);
        const float indent = ::anvil::ui::banner_indent();
        ImGui::SetCursorScreenPos(ImVec2(at.x + indent, at.y));
        ImGui::BeginGroup();
        const float wrap = ImGui::GetCursorPosX() + std::max(mui::px(120), avail - indent - button - mui::px(16));
        ::anvil::ui::strong_wrapped(row_title.c_str(), wrap);
        if (!row_line.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, kTextWeak);
            ::anvil::ui::text_wrapped_at(row_line, wrap);
            ImGui::PopStyleColor();
        }
        ImGui::EndGroup();
        const float bottom = std::max(ImGui::GetItemRectMax().y, at.y + ::anvil::ui::icon_square_size());
        bool clicked = false;
        if (action != nullptr) {
            ImGui::SetCursorScreenPos(ImVec2(at.x + avail - button, at.y + std::round((::anvil::ui::icon_square_size() - ImGui::GetFrameHeight()) * 0.5f)));
            clicked = tonal ? ::anvil::ui::tonal_button(action) : ImGui::Button(action);
        }
        ImGui::SetCursorScreenPos(ImVec2(at.x, bottom));
        ImGui::Dummy(ImVec2(0, std::round(mui::px(6))));
        ImGui::PopID();
        return clicked;
    };

    // 3. Three counts.
    if (installed && model != nullptr) {
        const float gap = std::round(mui::px(12));
        const float width = std::floor((ImGui::GetContentRegionAvail().x - gap * 2) / 3);
        const auto tile = [&](const char* id, Tone tile_tone, size_t n, const std::string& label) {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ::anvil::ui::kPanel);
            ImGui::PushStyleColor(ImGuiCol_Border, kLine);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(mui::px(16)), std::round(mui::px(14))));
            ImGui::BeginChild(id, ImVec2(width, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_Borders,
                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ::anvil::ui::draw_icon_square(ImGui::GetWindowDrawList(), at, tile_tone);
            ImGui::SetCursorScreenPos(ImVec2(at.x + ::anvil::ui::banner_indent(), at.y));
            ImGui::BeginGroup();
            ImGui::PushFont(::anvil::ui::g_title_font, ::anvil::ui::title_size());
            ImGui::TextUnformatted(std::to_string(n).c_str());
            ImGui::PopFont();
            weak_wrapped(label);
            ImGui::EndGroup();
            ImGui::EndChild();
        };
        tile("count-loads", Tone::Good, loads, trn("plugin loads|plugins load", static_cast<long long>(loads)));
        ImGui::SameLine(0, gap);
        tile("count-changes", Tone::Info, changers.size(), trn("changes the game|change the game", static_cast<long long>(changers.size())));
        ImGui::SameLine(0, gap);
        tile("count-looks", look.total() == 0 ? Tone::Good : look.bad ? Tone::Bad : Tone::Warn, look.total(),
             trn("needs a look|need a look", static_cast<long long>(look.total())));
        ImGui::Spacing();
    }

    // 4. Needs a look: the update put aside with Not now first, then one row per plugin, with
    // what it means and what still happens.
    {
        const std::vector<mui::LookItem> items = model != nullptr ? mui::needs_look(*model) : std::vector<mui::LookItem>{};
        const bool later = update.state == UpdateState::Later;
        if (!items.empty() || later) {
            ::anvil::ui::section(tr("Needs a look"));
            begin_card("looks");
            if (later && row("update", Tone::Info,
                             update.pin ? trf("Anvil {0} is out", {update.to}) : trf("Anvil {0} is ready to install", {update.to}),
                             update.pin ? trf("You have {0}.", {update.from})
                                        : trf("This Manager carries it. The game still starts with {0}.", {update.from}),
                             tr("Update..."), true)) {
                update_not_now(std::string());
            }
            for (const mui::LookItem& item : items) {
                const mui::PluginSnap& p = model->plugins[item.index];
                const std::string name = p.name + " " + item.version;
                Tone row_tone = Tone::Warn;
                std::string row_title, row_line;
                switch (item.why) {
                    case mui::LookItem::Why::Harmful:
                        row_tone = Tone::Bad;
                        row_title = trf("{0} is known to be harmful", {p.name});
                        row_line = p.next.loads ? tr("The Anvil team marks it harmful. It loads until you disable it.")
                                                : tr("The Anvil team marks it harmful. It doesn't load.");
                        break;
                    case mui::LookItem::Why::WithdrawnSecurity:
                        row_tone = Tone::Bad;
                        row_title = trf("{0} was withdrawn", {name});
                        row_line = tr("The Anvil team pulled it for a security problem. It still loads until you disable it.");
                        break;
                    case mui::LookItem::Why::Withdrawn:
                        row_title = trf("{0} was withdrawn", {name});
                        row_line = tr("The Anvil team pulled it. It still loads until you disable it.");
                        break;
                    case mui::LookItem::Why::Waits:
                        row_title = trf("{0} waits for your approval", {name});
                        row_line = mui::list_would_approve(p.source)
                                       ? tr("It is on the Anvil team's list. Approve it, or let the list approve listed versions for you.")
                                       : tr("It isn't on the team's list. It doesn't load until you approve it.");
                        break;
                }
                const std::string key = mui::entry_key(*model, item.index);
                if (row(key.c_str(), row_tone, row_title, row_line, tr("Review"), true)) {
                    page_ = "Plugins";
                    plugins_tab_.selected = key;
                }
            }
            end_card();
            ImGui::Spacing();
        }
    }

    // 5. Since last time: the last start's crash, plugin updates in the catalog, a newer Anvil.
    ::anvil::ui::section(tr("Since last time"));
    begin_card("since");
    bool any = false;
    if (snapshot_->last_start_crashed && !snapshot_->crashes.empty()) {
        any = true;
        const std::string& newest = snapshot_->crashes.front();
        const std::optional<CrashSummary>& crash = crash_summaries_.get(game_ / "anvil" / "crashes", newest);
        std::string when = crash && !crash->time.empty() ? crash->time : newest;
        const bool named = crash && (!crash->summary.empty() || !crash->plugins.empty());
        const std::string where = named ? i18n::text(i18n::crash_message(crash->level, crash->plugins, crash->summary)) : std::string();
        if (row("crash", Tone::Info, tr("The game crashed last time"), where.empty() ? when : when + " · " + where, tr("Open the report"), false)) {
            page_ = "Crashes";
            crash_selected_.clear();  // the newest report
        }
    }
    if (catalog_) {
        const CatalogInputs in = catalog_inputs();
        for (const CatalogPlugin* plugin : catalog_updates_here()) {
            std::string have;
            for (const auto& [id, local] : in.local) {
                if (id == plugin->id) have = local;
            }
            any = true;
            if (row(("catalog-" + plugin->id).c_str(), Tone::Info, trf("{0} {1} is in the catalog", {plugin->name, plugin->version}),
                    have.empty() ? std::string() : trf("You have {0}.", {have}), tr("Open the catalog"), false)) {
                page_ = "Catalog";
            }
        }
    }
    if (const ::anvil::update::Pin* pin = pin_offer();
        pin != nullptr && !update.pin && ::anvil::update::pin_is_newer(*pin, version) && update.state != UpdateState::Newer &&
        pin->version != inst.rolled_back_from) {
        any = true;
        if (row("release", Tone::Info, trf("Anvil {0} is out", {pin->version}), trf("This Manager carries {0}.", {version}),
                tr("Update the Manager"), false) && !pin_run_ && !update_run_) {
            start_pin_update(false);
        }
    }
    if (!any) weak(tr("Nothing new since the last start."));
    end_card();
    ImGui::Spacing();

    // 6. At the next start: what loads and what Anvil does first (the lines that
    // stood above the Plugins list).
    if (installed && report) {
        ::anvil::ui::section(tr("At the next start"));
        begin_card("next-start");
        const auto next_row = [&](Tone row_tone, const std::string& text) {
            const float g = std::round(ImGui::GetTextLineHeight() * 0.8f);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ::anvil::ui::tone_glyph(ImGui::GetWindowDrawList(), ImVec2(at.x, at.y + std::round((ImGui::GetTextLineHeight() - g) * 0.5f)), g, row_tone);
            ImGui::SetCursorScreenPos(ImVec2(at.x + g + std::round(mui::px(10)), at.y));
            wrapped(text);
        };
        if (!report->cannot_check.empty()) {
            next_row(Tone::Bad, trf("Cannot check the plugins: {0}", {report->cannot_check}));
        } else if (!report->choices.anvil_toml.enabled) {
            next_row(Tone::Warn, tr("anvil.toml says enabled = false: no plugin loads."));
        } else {
            next_row(Tone::Good, trn("{0} plugin loads, {1} of them part of Anvil|{0} plugins load, {1} of them part of Anvil",
                                     static_cast<long long>(loads), {std::to_string(with_anvil)}));
            if (!changers.empty()) {
                next_row(Tone::Info, trn("{0} changes the game: {1}|{0} change the game: {1}", static_cast<long long>(changers.size()),
                                         {join(changers)}));
            }
            if (!waiting.empty()) {
                next_row(Tone::Warn, trn("{0} waits for approval: {1}|{0} wait for approval: {1}", static_cast<long long>(waiting.size()),
                                         {join(waiting)}));
            }
            next_row(report->choices.anvil_toml.trusted_list ? Tone::Info : Tone::Good,
                     report->choices.anvil_toml.trusted_list ? tr("The team's list approves listed versions from mods")
                                                              : tr("The team's list approves nothing for you (the switch is off)"));
        }
        // The next start as its plan says it (ADR 0014): safe mode, and what it writes first.
        if (report->next_start.safe_mode) next_row(Tone::Warn, tr("The next start would be in safe mode"));
        const StartWrites& writes = report->plan.writes;
        for (const PlannedCopy& copy : writes.copies) next_row(Tone::Info, trf("The next start first makes the approved copy of {0}.", {copy.id}));
        for (const PlannedPlayerFile& file : writes.player_files) {
            next_row(Tone::Info, trf("The next start first writes your choices for {0} in the format of this Anvil; it copies the files it "
                                     "replaces to anvil/data/anvil/backup.",
                                     {file.plugin}));
        }
        if (!writes.remove.empty()) next_row(Tone::Info, tr("The next start first removes approved copies that are no longer approved."));
        ImGui::Spacing();
        weak_wrapped(tr("In multiplayer every player needs the same plugins that change the game."));
        if (ImGui::Button(tr("Open Plugins"))) page_ = "Plugins";
        end_card();
        ImGui::Spacing();
    }

    // 7. Installation: the facts, then Repair..., Open the folder and, quiet at the right, Uninstall...
    ::anvil::ui::section(tr("Installation"));
    begin_card("installation");
    const std::string folder = u8(game_);
    if (begin_facts("installed")) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextColored(kTextWeak, "%s", tr("Game"));
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(("EU4" + (build.empty() ? std::string() : " " + build_version(build)) + ", " + (gog_ ? "GOG" : "Steam")).c_str());
        if (!build.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("eu4.exe: %s", build.c_str());
        if (snapshot_->folder.error.empty() && build.empty()) {
            ImGui::SameLine();
            glyph_item(anvil::ui::Glyph::Attention);  // a build Anvil does not know: the banner above says more
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(running_ || benchmark_.busy() || updating());
        if (ImGui::SmallButton(tr("Change..."))) {
            if (const auto dir = pick_folder(window_, game_)) choose_game(*dir);
        }
        ImGui::EndDisabled();
        fact(tr("Folder"), folder);
        if (inst.unwritable) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TableNextColumn();
            ImGui::PushStyleColor(ImGuiCol_Text, ::anvil::ui::tone_color(Tone::Warn));
            wrapped(tr("Only an administrator can change this folder, so while EU4 runs, Anvil can't write its log "
                       "or crash reports and can't start without plugins after failed starts."));
            ImGui::PopStyleColor();
        }
        fact("Anvil", !installed                    ? std::string("-")
                      : inst.dll_version != version ? trf("{0} · this Manager carries {1}", {inst.dll_version, version})
                                                    : inst.dll_version);
        // The version current.toml keeps, and the way back to it (ADR 0026 point 7).
        const bool kept_shot = screenshot_ && screenshot_->update == "kept";
        const std::string kept = kept_shot ? update.from : installed && !inst.previous_withdrawn ? inst.previous_version : std::string();
        if (!kept.empty()) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextColored(kTextWeak, "%s", tr("Kept to go back to"));
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(kept.c_str());
            ImGui::SameLine();
            ImGui::BeginDisabled(read_only() || running_ || updating());
            if (text_button((trf("Go back to {0}...", {kept}) + "###go-back").c_str())) {
                ask_switch({kept, kept_shot ? update.to : inst.current_version, false});
            }
            ImGui::EndDisabled();
            if (!kept_shot && inst.rollback_off) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TableNextColumn();
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextColored(kTextWeak, "%s",
                                   trf("Only an administrator can change this game folder, so Anvil doesn't go back to {0} by itself if {1} fails to start. Go back asks for administrator rights.",
                                       {kept, inst.current_version}).c_str());
                ImGui::PopTextWrapPos();
            }
        }
        fact(tr("Loader"), inst.dll == Installation::Dll::Anvil     ? tr("version.dll is in place")
                           : inst.dll == Installation::Dll::Missing ? tr("no version.dll")
                           : inst.harmony                           ? tr("version.dll is Harmony's")
                                                                    : tr("version.dll is not Anvil's"));
        if (inst.harmony_parked && installed) {
            // EU4 Harmony, set aside for Anvil, and the way back to it (design §2).
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextColored(kTextWeak, "Harmony");
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(tr("set aside"));
            ImGui::SameLine();
            ImGui::BeginDisabled(read_only() || running_ || updating());
            if (text_button(tr("Switch to Harmony..."))) start_switch_to_harmony();
            ImGui::EndDisabled();
        }
        if (report && report->cannot_check.empty()) {
            const ::anvil::ui::TeamListLine list = ::anvil::ui::team_list_line(list_requests_.state, shown_now(), ANVIL_VERSION);
            fact(tr("Team's list"), list.text + " · " +
                                        (report->choices.anvil_toml.trusted_list ? tr("Approving from it: on") : tr("Approving from it: off")));
        }
        end_facts();
    }
    if (inst.manager_copy) {
        if (start_menu_game_ != game_) {  // read once per game, and again after a change here
            start_menu_game_ = game_;
            in_start_menu_ = link_starts(start_menu_link(), game_ / kManagerExe);
        }
        if (in_start_menu_) {
            state_row(anvil::ui::Glyph::On, tr("Anvil Manager is in the Start menu."));
        } else if (text_button(tr("Add to the Start menu"))) {
            std::string error;
            if (write_link(start_menu_link(), game_ / kManagerExe, error)) {
                in_start_menu_ = true;
            } else {
                failed(tr("The Start menu entry was not added"), error);
            }
        }
    }
    ImGui::Spacing();
    ImGui::BeginDisabled(read_only() || nothing);
    if (ImGui::Button(tr("Repair..."))) start_plan(false);
    ImGui::EndDisabled();
    if (nothing && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tr("nothing to repair"));
    ImGui::SameLine();
    if (ImGui::Button(tr("Open the folder"))) open_folder(game_);
    // Uninstalling: quiet and at the right, and asked in its dialog (with what to remove too).
    const char* uninstall = tr("Uninstall...");
    ImGui::SameLine();
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - mui::button_width(uninstall);
    if (right > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(right);
    ImGui::BeginDisabled(read_only() || (!installed && !inst.anvil_folder && !inst.manager_copy));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ::anvil::ui::with_alpha(::anvil::ui::kBad, 0.12f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ::anvil::ui::with_alpha(::anvil::ui::kBad, 0.20f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, ::anvil::ui::kBad);
    if (ImGui::Button(uninstall)) start_plan(true);
    ImGui::PopStyleColor(5);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tr("Without version.dll the game starts vanilla at once."));
    draw_updates_block();
    end_card();
}

// What is installed when it is not this Manager's Anvil, complete: one banner
// with what to do about it (docs/ui-design-system.md, "Banner").
void ManagerApp::draw_install_state() {
    const Installation& inst = *snapshot_->installation;
    const std::string& version = package_->version;
    const auto installed_version = Version::parse(inst.dll_version);
    const auto own_version = Version::parse(version);
    const bool newer_installed = installed_version && own_version && *own_version < *installed_version;

    // What is installed, in one banner with what to do about it (docs/ui-design-system.md, "Banner").
    Tone tone = Tone::Info;
    std::string state;
    switch (inst.dll) {
    case Installation::Dll::Missing:
        state = inst.anvil_folder ? tr("Anvil is not installed (no version.dll). The anvil folder still has your "
                                       "plugins and settings: installing brings them back.")
                                  : tr("Anvil is not installed. The game starts as usual (vanilla).");
        break;
    case Installation::Dll::Foreign:
        tone = Tone::Warn;
        if (inst.legacy_over_anvil()) {
            // Its instructions may say to install it again (lab#104).
            state = trf("{0} replaced Anvil's version.dll. Your plugins and settings are still in the anvil "
                        "folder: replace {0} again to bring Anvil back.",
                        {inst.legacy_name()});
        } else if (!inst.legacy.empty()) {
            state = trf("{0} is installed in this folder. Anvil replaces it: its files move to {1}, and "
                        "uninstalling Anvil can put them back.",
                        {inst.legacy_name(), kLegacyBackup});
        } else if (inst.harmony) {
            state = tr("Harmony is installed in this game folder, and only one of the two can run at a time. Installing "
                       "Anvil sets Harmony aside; you can switch back to it.");
        } else {
            state = tr("version.dll in the game folder is not Anvil's. Another mod or tool may use it: "
                       "Anvil replaces it only if you say so.");
        }
        break;
    case Installation::Dll::Anvil:
        if (inst.dll_version != version) {
            tone = newer_installed ? Tone::Warn : Tone::Info;
            state = trf("Anvil {0} is installed. This Manager carries Anvil {1}.", {inst.dll_version, version});
        } else if (inst.intact()) {
            tone = Tone::Good;
            state = trf("Anvil {0} is installed and complete.", {version});
        } else {
            tone = Tone::Warn;
            state = trf("Anvil {0} is installed, but some of its files differ from its package:", {version});
        }
        break;
    }
    ImGui::Spacing();
    begin_banner("state", tone);
    wrapped(state);
    if (inst.dll != Installation::Dll::Foreign && !inst.legacy.empty()) {
        // A replace that was interrupted (M2, #541): installing finishes it.
        wrapped(trf("{0} is installed in this folder. Anvil replaces it: its files move to {1}, and "
                    "uninstalling Anvil can put them back.",
                    {inst.legacy_name(), kLegacyBackup}));
    }
    if (inst.dll == Installation::Dll::Anvil && inst.dll_version != version && newer_installed) {
        wrapped(trf("The installed Anvil is newer: installing this one would go back to {0}. "
                    "Use the Manager of the newer release instead.",
                    {version}));
    }
    if (inst.manager_copy && !inst.manager_current && !runs_from(exe_, game_)) {
        weak_wrapped(tr("AnvilManager.exe in the game folder is another version than this one: installing replaces it."));
    }
    if (inst.dll == Installation::Dll::Anvil && inst.dll_version == version && !inst.intact()) {
        // The files, folded: a damaged install can list dozens.
        std::vector<std::string> files;
        for (const auto& path : inst.missing) {
            if (path != kPlayerToml) files.push_back(trf("{0} is missing", {path}));
        }
        for (const auto& path : inst.differing) files.push_back(trf("{0} differs", {path}));
        for (const auto& path : inst.extra) files.push_back(trf("{0} does not belong to Anvil", {path}));
        if (ImGui::TreeNode("files", "%s", trf("Show the files ({0})", {std::to_string(files.size())}).c_str())) {
            for (const std::string& file : files) bullet(file);
            ImGui::TreePop();
        }
    }
    // What installing does, then the button, which opens the dialog that lists the changes ("..." in its label).
    weak_wrapped(trf("Copies version.dll, the standard plugins ({0}) and this Manager into the game folder. Your anvil.toml, "
                     "plugins and their settings stay.",
                     {join(package_->standard_plugins)}));
    ImGui::BeginDisabled(read_only());
    const std::string label = !inst.legacy.empty()                 ? trf("Replace {0}...", {inst.legacy_name()})
                              : inst.dll != Installation::Dll::Anvil ? trf("Install Anvil {0}...", {version})
                              : inst.dll_version != version         ? trf("Install this Anvil {0}...", {version})
                                                                    : std::string(tr("Repair..."));
    const bool unknown_dll = inst.dll == Installation::Dll::Foreign && inst.legacy.empty() && !inst.harmony;
    if (unknown_dll) checkbox(tr("Replace the other version.dll"), &replace_foreign_dll_);
    const bool nothing = inst.intact() && inst.dll_version == version && inst.manager_current;
    ImGui::BeginDisabled(nothing || (unknown_dll && !replace_foreign_dll_));
    // Installing or repairing is the view's main action while there is something to do.
    if (nothing ? ImGui::Button((label + "###install").c_str()) : primary_button((label + "###install").c_str())) start_plan(false);
    ImGui::EndDisabled();
    if (nothing) {
        ImGui::SameLine();
        weak(tr("nothing to repair"));
    }
    ImGui::EndDisabled();
    end_banner(tone);
    ImGui::Spacing();
}

mui::OriginFacts ManagerApp::shown_origin(const trusted::HashFacts& facts, const std::string& hash) const {
    if (screenshot_ && !screenshot_->origin.empty()) {
        if (std::optional<mui::OriginFacts> sample = sample_origin(screenshot_->origin)) return *sample;
    }
    return mui::origin_of(facts, hash, read_withdrawn_kept(game_ / "anvil"));
}

const std::string& ManagerApp::plugin_text(const fs::path& folder, const std::string& english) const {
    const std::string code = i18n::language_code(i18n::language());
    if (english.empty() || folder.empty() || code == "en") return english;
    auto it = translations_.find({folder, code});
    if (it == translations_.end()) {
        it = translations_.emplace(std::pair{folder, code}, load_plugin_translation(folder, code).translation).first;
    }
    if (!it->second) return english;
    const auto found = it->second->text.find(english);
    return found != it->second->text.end() ? found->second : english;
}

void ManagerApp::draw_catalog_tab() {
    const auto& report = snapshot_->report;
    wrapped(gog_ ? tr("Plugins of the Anvil team. Install puts one in anvil/plugins.")
                 : tr("Plugins of the Anvil team. Install puts one in anvil/plugins; a plugin from the Steam Workshop comes "
                      "with its mod instead."));
    // Where the list comes from, and the link that asks GitHub again.
    ImGui::BeginDisabled(catalog_pending_.valid());
    if (text_button(tr("Get the current list"))) get_current_list();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (catalog_pending_.valid()) weak(tr("asking GitHub..."));
    else if (!catalog_fetched_) weak(trf("The list of Manager {0}.", {ANVIL_VERSION}));
    else weak(catalog_by_check_ ? tr("The list from GitHub, read with the release check.") : tr("The list from GitHub."));
    if (checks_updates()) {
        weak_wrapped(tr("Anvil checks for updates, so the Manager reads this list from the anvil repository when it "
                        "starts (Updates on Overview turns it off). A plugin's zip is downloaded from its GitHub "
                        "release only when you click, and installed only if its SHA-256 equals the list's."));
    } else {
        weak_wrapped(tr("Nothing is downloaded until you click: the list from the anvil repository on GitHub, and a plugin's "
                        "zip from its GitHub release, installed only if its SHA-256 equals the list's."));
    }
    if (catalog_signature_refused_) {
        banner("refused", Tone::Bad, tr("The list from GitHub didn't pass Anvil's signature check, so it wasn't used."));
    } else if (!catalog_error_.empty()) {
        banner("refused", Tone::Bad, trf("The list was refused: {0}", {catalog_error_}));
    }
    if (!catalog_) return;
    if (!report) banner("no-anvil", Tone::Info, tr("Install Anvil first, then its plugins."));
    if (download_pending_.valid() && download_) weak(trf("Downloading {0}...", {zip_file_name(*download_)}));
    ImGui::Spacing();

    const CatalogInputs in = catalog_inputs();
    const std::string& build = in.build;
    const bool steam = !gog_;
    const float line = ImGui::GetTextLineHeight();
    const float indent = line + ImGui::GetStyle().ItemInnerSpacing.x * 2;

    // A card per plugin, as the Plugins list draws an entry: its state's glyph,
    // the name in semibold, then what it does, its state and its actions.
    for (const CatalogPlugin& plugin : catalog_->plugins) {
        const CatalogStatus status = catalog_status(plugin, build, in.anvil_version, in.local, in.mods);
        const auto installed = Version::parse(status.installed);
        const auto pinned = Version::parse(plugin.version);
        const bool newer_installed = installed && pinned && *pinned < *installed;
        const bool problem = !status.for_build || !status.anvil_ok;
        ImGui::PushID(plugin.id.c_str());
        begin_card("plugin");
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        if (problem) {
            anvil::ui::draw_glyph(draw, at, line, anvil::ui::Glyph::Attention);
        } else if (status.current(plugin)) {
            anvil::ui::draw_glyph(draw, at, line, anvil::ui::Glyph::On);
        } else if (status.update(plugin)) {
            anvil::ui::draw_pending_dot(draw, ImVec2(at.x + line * 0.5f, at.y + line * 0.5f), line * 0.22f);
        } else {
            anvil::ui::draw_glyph(draw, at, line, status.installed.empty() ? anvil::ui::Glyph::Off : anvil::ui::Glyph::On);
        }
        ImGui::Indent(indent);
        anvil::ui::strong(plugin.name.c_str());
        ImGui::SameLine();
        weak(plugin.version);
        if (plugin.affects_gameplay) {
            ImGui::SameLine();
            tag(tr("changes the game"), true);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", tr("It changes the game. Anvil keeps it out of ironman and multiplayer games unless you allow it there."));
            }
        }
        const char* code = i18n::language_code(i18n::language());
        if (!plugin.summary.empty()) wrapped(plugin.summary_in(code));
        if (!plugin.note.empty()) weak_wrapped(plugin.note_in(code));

        // Its state: an exception in its colour, the usual in weak text.
        bool can_install = report && report->cannot_check.empty();
        if (!status.for_build) {
            colored_wrapped(kWarn, build.empty() ? std::string(tr("It runs only on a game build Anvil knows."))
                                                 : trf("Not made for this game's build; it runs on {0}.", {join(plugin.builds)}));
            can_install = false;
        } else if (!status.anvil_ok) {
            colored_wrapped(kWarn, trf("It needs Anvil {0}: run the Manager of a newer Anvil first.", {plugin.anvil}));
            can_install = false;
        }
        if (status.current(plugin)) {
            weak_wrapped(tr("Installed."));
        } else if (status.update(plugin)) {
            colored_wrapped(kInfo, trf("Version {0} is installed; {1} is available.", {status.installed, plugin.version}));
        } else if (!status.installed.empty()) {
            weak_wrapped(trf("Version {0} is installed.", {status.installed}));
        } else {
            weak_wrapped(tr("Not installed."));
        }
        if (status.from_mod) {
            weak_wrapped(status.installed.empty()
                             ? tr("An enabled mod carries it (see From mods on the Plugins page). A copy installed here would load instead.")
                             : tr("An enabled mod carries it too; the copy in anvil/plugins loads."));
        }

        // Its actions: Install or Update as a button, the links as text buttons.
        if (!status.current(plugin) && !newer_installed) {
            ImGui::BeginDisabled(!can_install || read_only() || download_pending_.valid());
            if (ImGui::Button(status.installed.empty() ? tr("Install...") : tr("Update..."))) {
                download_ = plugin;
                open_download_ = true;
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
        }
        if (text_button(tr("Open its page"))) open_url(plugin.page);
        if (!plugin.workshop.empty() && steam) {
            ImGui::SameLine();
            if (text_button(tr("Subscribe on Steam Workshop"))) open_url(plugin.workshop);
        }
        ImGui::Unindent(indent);
        end_card();
        ImGui::PopID();
    }
}

// The footer of the Load anyway question (ADR 0016 A4).
std::string load_anyway_footer() {
    return tr("A plugin runs inside the game with full access to your PC. Anvil loads it at every start until you "
              "remove it, stop loading it, or the team takes its mark back.");
}

void ManagerApp::draw_approve_modal() {
    next_modal(40);
    // The question both apps ask (src/ui/plugins_host.hpp): the title, the card, the chips and Details (design §14).
    std::optional<mui::Confirm> question;
    if (approve_ && snapshot_ && snapshot_->report && approve_->offered().manifest) {
        const Manifest& offered = *approve_->offered().manifest;
        question = mui::approve_confirm(mod_entry_of(*snapshot_->report, *approve_), offered.name.empty() ? offered.id : offered.name,
                                        shown_origin(approve_->list, approve_->hash));
    }
    // A hash the team marks harmful: approving it is loading it anyway. A hold of it, or one the copy that may
    // hold would set, is written overruled (ADR 0016 A4), so the next write of holds does not keep it out.
    const bool load_anyway = question && mui::known_harmful(question->prompt->origin);
    std::string overrule_why;
    if (load_anyway) {
        overrule_why = why_to_overrule(approve_->hash, snapshot_->report->choices.trust, *trusted::run_copies().holding());
        question->title = trf("Load {0} {1} anyway?", {question->prompt->name, question->prompt->version});
        question->prompt->place = mui::OriginPlace::Overrule;
        question->prompt->footer = load_anyway_footer();
        // An Anvil before 1.29 refuses a trust.toml with [[held]] and holds nothing: the approval alone loads it.
        if (!list_locked().empty()) overrule_why.clear();
    }
    if (!begin_dialog_captioned("###approve", question ? question->title : std::string())) return;
    if (!question) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const cli::GameModPlugin& p = *approve_;
    const cli::CheckReport& offered = p.offered();  // of an update, the new files and not the copy that loads
    const Manifest& m = *offered.manifest;
    const mui::PluginPrompt& prompt = *question->prompt;
    if (const std::string link = mui::draw_prompt_top(prompt, &approve_ack_); !link.empty()) open_url(link);
    // What stays under the card: a mod that presents itself as another, a conflict, a skip.
    // The catalog knows a plugin's name too; the team's list, the plugins the catalog does not have.
    const CatalogPlugin* claimed = catalog_ ? impersonated_plugin(*catalog_, m.id, m.name, m.repository, p.workshop_id) : nullptr;
    if (claimed != nullptr) {
        banner("impersonated", Tone::Bad,
               trf("It presents itself as {0}, but it is not the Workshop item the catalog lists for {0}. "
                   "Its name, authors and repository are what the mod says: Anvil cannot check them.",
                   {claimed->name}));
    } else {
        for (const std::string& line : question->lines) banner("impersonated", Tone::Bad, line);
    }
    if (p.state == ModPluginState::Conflict) weak_wrapped(tr("Other enabled mods have a plugin with this id; this approval picks this one."));
    if (!offered.skip_reason.empty()) {
        banner("skip", Tone::Bad, trf("Anvil would still skip it: {0}", {i18n::text(offered.skip_why)}));
    }
    mui::draw_prompt_bottom(prompt);
    // Approving copies the plugin and removes its other approved copies: not
    // under a running game, which may have loaded one of them.
    const DialogAnswer answer = mui::prompt_buttons(prompt, approve_ack_, !read_only());
    if (answer == DialogAnswer::Act && !may_write_now(tr("Nothing changed"))) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        approve_.reset();
        return;
    }
    if (answer == DialogAnswer::Act) {
        // A listed version approved by hand with the opt-in off: the result offers it (design §14).
        const bool offer = mui::offers_list(snapshot_->report->choices.anvil_toml.trusted_list, prompt.origin) &&
                           list_locked().empty();
        const auto approved = [this, offer, id = p.id, version = p.version] {
            offer_id_ = offer ? id : std::string();
            if (offer) offer_version_ = version;
        };
        std::string error;
        bool denied = false;
        const fs::path user = eu4_user_dir(game_);
        if (!approve_shown_plugin(game_, user, *snapshot_->report, p, error, &denied, overrule_why)) {
            std::optional<Elevation> retry;
            if (denied) {
                // The elevated copy reads the playset again and approves only the files the player saw.
                Elevation e;
                e.step.kind = ElevatedStep::Kind::Approve;
                e.step.game = game_;
                e.step.user_dir = user;
                e.step.plugin_id = p.id;
                e.step.mod = p.descriptor;
                e.step.plugin_hash = p.hash;
                e.step.hold_why = overrule_why;
                e.what = tr("The plugin was not approved");
                e.done = [approved](const ElevatedResult&) { approved(); };
                retry = std::move(e);
            }
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            approve_.reset();
            failed(tr("The plugin was not approved"), error, std::move(retry));
            refresh();
            return;
        }
        approved();
        if (load_anyway) {
            log_to_folder(ANVIL_LOG_WARNING, "the player approved " + p.id + " " + p.version + " from mod '" + p.mod +
                                                 "' and loads it anyway, although the Anvil team's list marks it as harmful");
        }
        approve_.reset();
        refresh();
        ImGui::CloseCurrentPopup();
    } else if (answer == DialogAnswer::Cancel) {
        approve_.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void ManagerApp::ask_load_anyway(size_t i) {
    const mui::PluginSnap& p = plugins_->model.plugins[i];
    if (!p.hold || !p.hold->holds()) return;
    const PluginSource& src = plugins_->sources[i];
    OverruleQuestion q;
    q.id = p.id;
    q.version = p.version;
    q.hash = p.hold->hash;
    q.why = p.hold->why;
    q.title = trf("Load {0} {1} anyway?", {p.name, p.version});
    mui::PluginPrompt& prompt = q.prompt;
    prompt.place = mui::OriginPlace::Overrule;
    prompt.name = p.name;
    prompt.version = p.version;
    const std::string authors = src.manifest ? join(src.manifest->authors) : std::string();
    if (src.mod != nullptr) prompt.byline = mui::prompt_byline(authors, src.mod->mod);
    const mui::OriginFacts* warned = mui::warned_origin(p);
    prompt.origin = warned != nullptr ? *warned : p.source;
    prompt.changes_game = p.changes_game;
    prompt.modules = p.modules.size();
    prompt.details = {{tr("ID"), p.id}, {tr("Files hash"), q.hash}};
    if (src.mod != nullptr) prompt.details.insert(prompt.details.begin() + 1, {tr("Mod"), mui::mod_detail(src.mod->mod, src.mod->workshop_id)});
    prompt.footer = load_anyway_footer();
    overrule_ = std::move(q);
    overrule_ack_ = false;
    open_overrule_ = true;
}

void ManagerApp::stop_loading(size_t i) {
    const mui::PluginSnap& p = plugins_->model.plugins[i];
    if (!p.hold || p.hold->holds()) return;
    if (const std::string locked = list_locked(); !locked.empty()) {
        failed(tr("Nothing changed"), locked);
        return;
    }
    if (!may_write_now(tr("Nothing changed"))) return;
    const Overrule o{p.id, p.hold->hash, p.hold->why, false};
    const std::string line = "the player stopped loading " + p.id + " " + p.version +
                             ", which the Anvil team's list marks as harmful; it does not load from the next start";
    std::string error;
    bool denied = false;
    if (!overrule_hold(game_, o, error, &denied)) {
        std::optional<Elevation> retry;
        if (denied) {
            Elevation e;
            e.step.kind = ElevatedStep::Kind::Overrule;
            e.step.game = game_;
            e.step.plugin_id = o.id;
            e.step.plugin_hash = o.hash;
            e.step.hold_why = o.why;
            e.step.overrule = false;
            e.what = tr("Nothing changed");
            e.done = [this, line](const ElevatedResult&) { log_to_folder(ANVIL_LOG_INFO, line); };
            retry = std::move(e);
        }
        failed(tr("Nothing changed"), error, std::move(retry));
        refresh();
        return;
    }
    log_to_folder(ANVIL_LOG_INFO, line);
    refresh();
}

void ManagerApp::draw_overrule_modal() {
    next_modal(40);
    if (!begin_dialog_captioned("###overrule", overrule_ ? overrule_->title : std::string())) return;
    if (!overrule_) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const mui::PluginPrompt& prompt = overrule_->prompt;
    if (const std::string link = mui::draw_prompt_top(prompt, &overrule_ack_); !link.empty()) open_url(link);
    mui::draw_prompt_bottom(prompt);
    const DialogAnswer answer = mui::prompt_buttons(prompt, overrule_ack_, !read_only());
    if (answer == DialogAnswer::Act) {
        const OverruleQuestion q = std::move(*overrule_);
        overrule_.reset();
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        if (const std::string locked = list_locked(); !locked.empty()) {
            failed(tr("Nothing changed"), locked);
            return;
        }
        if (!may_write_now(tr("Nothing changed"))) return;
        const Overrule o{q.id, q.hash, q.why, true};
        const std::string line = "the player chose to load " + q.id + " " + q.version +
                                 " anyway, although the Anvil team's list marks it as harmful (Load it anyway)";
        std::string error;
        bool denied = false;
        if (!overrule_hold(game_, o, error, &denied)) {
            std::optional<Elevation> retry;
            if (denied) {
                Elevation e;
                e.step.kind = ElevatedStep::Kind::Overrule;
                e.step.game = game_;
                e.step.plugin_id = o.id;
                e.step.plugin_hash = o.hash;
                e.step.hold_why = o.why;
                e.step.overrule = true;
                e.what = tr("Nothing changed");
                e.done = [this, line](const ElevatedResult&) { log_to_folder(ANVIL_LOG_WARNING, line); };
                retry = std::move(e);
            }
            failed(tr("Nothing changed"), error, std::move(retry));
        } else {
            log_to_folder(ANVIL_LOG_WARNING, line);
        }
        refresh();
        return;
    }
    if (answer == DialogAnswer::Cancel) {
        overrule_.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void ManagerApp::draw_benchmark_tab() {
    BenchmarkContext context;
    context.game = game_;
    context.gog = gog_;
    if (snapshot_->report && snapshot_->report->cannot_check.empty()) context.report = &*snapshot_->report;
    if (snapshot_->installation && snapshot_->installation->dll == Installation::Dll::Anvil) {
        context.installed_anvil = snapshot_->installation->dll_version;
    }
    context.exe_build = snapshot_->folder.build;
    context.exe_sha256 = snapshot_->folder.exe_sha256;
    context.generation = snapshot_generation_;
    benchmark_.draw(context);
}

void ManagerApp::draw_crashes_tab() {
    const fs::path folder = game_ / "anvil" / "crashes";
    if (text_button(tr("Open the crashes folder"))) open_folder(folder);
    ImGui::Spacing();
    if (snapshot_->crashes.empty()) {
        state_row(anvil::ui::Glyph::On, tr("No crash reports. When the game crashes with Anvil, a report is written here (the last 10 are kept)."));
        return;
    }
    const auto summary = [&](const std::string& name) -> const std::optional<CrashSummary>& {
        return crash_summaries_.get(folder, name);
    };
    const auto what = [](const CrashSummary& crash) {
        const bool named = !crash.summary.empty() || !crash.plugins.empty();
        return named ? i18n::text(i18n::crash_message(crash.level, crash.plugins, crash.summary)) : std::string(tr("a crash"));
    };
    // A selected report that is gone from the folder (a newer crash rotated it
    // out, or it was deleted) gives way to the newest one.
    if (std::find(snapshot_->crashes.begin(), snapshot_->crashes.end(), crash_selected_) == snapshot_->crashes.end()) {
        crash_selected_.clear();
    }
    if (crash_selected_.empty()) {
        crash_selected_ = snapshot_->crashes.front();
        crash_text_ = read_text_file(folder / widen(crash_selected_ + ".txt"), 1 << 20).value_or(tr("(the report's text cannot be read)"));
    }

    // The list, as the Plugins list draws its entries: a glyph, the time, and what crashed under it.
    const float line = ImGui::GetTextLineHeight();
    const float list_width = std::clamp(ImGui::GetContentRegionAvail().x * 0.34f, ImGui::GetFontSize() * 14, ImGui::GetFontSize() * 22);
    ImGui::BeginChild("list", ImVec2(list_width, 0), ImGuiChildFlags_Borders);
    for (const std::string& name : snapshot_->crashes) {
        const std::optional<CrashSummary>& crash = summary(name);
        const float pad = ImGui::GetStyle().FramePadding.y;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float right = at.x + ImGui::GetContentRegionAvail().x;
        if (::anvil::ui::list_row(("##" + name).c_str(), name == crash_selected_, 2)) {
            crash_selected_ = name;
            crash_text_ = read_text_file(folder / widen(name + ".txt"), 1 << 20).value_or(tr("(the report's text cannot be read)"));
        }
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const float x = ::anvil::ui::row_text_x(at);
        anvil::ui::draw_glyph(draw, ImVec2(::anvil::ui::row_glyph_x(at), at.y + pad), line, anvil::ui::Glyph::CannotLoad);
        ::anvil::ui::draw_strong(draw, ImVec2(x, at.y + pad), ImGui::GetColorU32(kText),
                                 crash && !crash->time.empty() ? crash->time.c_str() : name.c_str());
        const std::string sub = fitted(crash ? what(*crash) : std::string(tr("The report cannot be read.")), right - x);
        draw->AddText(ImVec2(x, at.y + pad + line), ImGui::GetColorU32(kTextWeak), sub.c_str());
    }
    ImGui::EndChild();
    ImGui::SameLine();

    // The detail: what crashed in a banner with its actions, then the report.
    ImGui::BeginChild("report", ImVec2(0, 0), ImGuiChildFlags_Borders);
    if (const std::optional<CrashSummary>& crash = summary(crash_selected_)) {
        // The detail's header, as the Plugins detail names its plugin: semibold at the text's size.
        strong(crash->time.empty() ? crash_selected_.c_str() : crash->time.c_str());
        ImGui::Spacing();
        begin_banner("crash", Tone::Bad);
        wrapped(what(*crash));
        if (!crash->plugins.empty()) wrapped(trf("Plugins involved: {0}", {join(crash->plugins)}));
        if (crash->before_game_ready) weak(tr("Before the game was ready."));
        if (!crash->issues.empty()) {
            if (primary_button(tr("Report it to the plugin's author"))) open_url(crash->issues);
            ImGui::SameLine();
        }
        if (text_button(tr("Copy the report"))) copy_to_clipboard(window_, crash_text_);
        end_banner(Tone::Bad);
        ImGui::Spacing();
        ::anvil::ui::code_text("##text", crash_text_, ImVec2(-1, -1));
    } else {
        banner("unreadable", Tone::Bad, tr("The report cannot be read."));
    }
    ImGui::EndChild();
}

void ManagerApp::set_log_text(std::string text) {
    log_text_ = std::move(text);
    log_lines_ = anvil::ui::split_log(log_text_);
}

void ManagerApp::draw_log_tab() {
    bool& previous = log_previous_;
    bool reload = log_text_.empty();
    // Which log, then what to do with it.
    const char* sources[] = {tr("Last start"), tr("The start before")};
    const bool enabled[] = {true, true};
    const int shown = log_report_ ? -1 : previous ? 1 : 0;
    if (const int chosen = anvil::ui::segmented("source", sources, enabled, nullptr, 2, shown, false); chosen >= 0) {
        previous = chosen == 1;
        reload = true;
    }
    ImGui::SameLine();
    if (text_button(tr("Reload"))) reload = true;
    ImGui::SameLine();
    if (text_button(tr("Copy"))) copy_to_clipboard(window_, log_text_);
    ImGui::SameLine();
    if (text_button(tr("Open the folder"))) open_folder(game_ / "anvil");
    if (reload) {
        log_report_ = false;
        const fs::path file = game_ / "anvil" / (previous ? "anvil.prev.log" : "anvil.log");
        std::string text = read_text_tail(file, 2000, 512 << 10);
        if (text.empty()) text = trf("({0} is empty or missing: Anvil writes it when the game starts)", {u8(file.filename())});
        set_log_text(std::move(text));
    }

    // The problem report (issue #186): what the bug forms ask for, with private paths shortened, shown where the
    // log was so the player sees what the clipboard holds.
    ImGui::Spacing();
    begin_card("report");
    strong(tr("Report a problem"));
    if (log_report_) {
        weak_wrapped(report_copied_ ? tr("The report is in the clipboard. Nothing is uploaded.")
                                    : tr("The clipboard could not be opened."));
        weak_wrapped(tr("Check it before you post it. If a plugin is skipped or named in a crash, report it to that "
                        "plugin's author instead."));
    } else {
        weak_wrapped(tr("For an issue: versions, the game build, the plugins and why one is skipped, and the end of "
                        "anvil.log, with your folders and Windows user name left out."));
    }
    if (ImGui::Button(tr("Copy a problem report"))) {
        set_log_text(make_problem_report());
        log_report_ = true;
        report_copied_ = copy_to_clipboard(window_, log_text_);
    }
    ImGui::SameLine();
    if (text_button(tr("Open an Anvil issue"))) open_url("https://github.com/happy-dwarf-team/anvil/issues/new/choose");
    end_card();

    // The lines, filtered by the level chips; the report has no levels and so no chips.
    ImGui::Spacing();
    anvil::ui::log_chips(log_lines_, log_filter_);
    anvil::ui::log_lines("lines", log_lines_, log_filter_, false);
}

std::string ManagerApp::make_problem_report() const {
    ProblemReportInput input;
    input.manager_version = ANVIL_VERSION;
    input.installation = snapshot_->installation;
    input.exe_sha256 = snapshot_->folder.exe_sha256;
    input.build = snapshot_->folder.build;
    input.gog = snapshot_->folder.gog;
    input.gog_version = snapshot_->folder.gog_version;
    if (snapshot_->report) input.game = &*snapshot_->report;
    if (!snapshot_->crashes.empty()) input.newest_crash = load_crash_summary(game_ / "anvil" / "crashes", snapshot_->crashes.front());
    input.log_name = "anvil.log";
    input.log_tail = read_text_tail(game_ / "anvil" / "anvil.log", kProblemReportLogLines, kProblemReportLogBytes);
    input.steam_folders = steam_games_.size();
    input.gog_folder = gog_game_.has_value();
    for (size_t i = 0; i < steam_games_.size(); ++i) {
        if (same_file(steam_games_[i], game_)) input.chosen_steam = i;
    }
    input.chosen_gog = gog_game_ && same_file(*gog_game_, game_);
    input.running_elsewhere = running_elsewhere_.size();
    input.anvil_missed = anvil_missed_;

    const auto environment = [](const wchar_t* name) {
        wchar_t value[512];
        const DWORD n = GetEnvironmentVariableW(name, value, static_cast<DWORD>(std::size(value)));
        return n > 0 && n < std::size(value) ? std::wstring(value, n) : std::wstring();
    };
    input.folders.push_back({game_, "<game>"});
    if (snapshot_->report && !snapshot_->report->user_dir.empty()) {
        input.folders.push_back({fs::path(widen(snapshot_->report->user_dir)), "<eu4 user folder>"});
    }
    if (const std::wstring profile = environment(L"USERPROFILE"); !profile.empty()) input.folders.push_back({profile, "<user folder>"});
    input.user_name = u8(environment(L"USERNAME"));
    return problem_report(input);
}

void ManagerApp::draw_about_tab() {
    wrapped(trf("Anvil Manager {0} installs Anvil {1}, the native plugin loader for Europa Universalis IV 1.37.5, and "
                "manages its plugins.",
                {ANVIL_VERSION, package_->version}));
    weak_wrapped(tr("Unofficial community project, not affiliated with Paradox Interactive. MIT License."));
    if (text_button(tr("Anvil on GitHub"))) open_url("https://github.com/happy-dwarf-team/anvil");
    ImGui::Spacing();
    ::anvil::ui::section(tr("Third-party code"));
    weak_wrapped(trf("Dear ImGui, miniz, toml++ and Zydis (MIT License). Their license texts are in "
                     "anvil/versions/{0}/docs/third-party after installing.", {ANVIL_VERSION}));
    weak_wrapped(trf("Chinese, Japanese and Korean text uses subsets of Source Han Sans by Adobe (SIL Open Font License "
                     "1.1, Reserved Font Name 'Source'). The license is in anvil/versions/{0}/docs/third-party after "
                     "installing.", {ANVIL_VERSION}));
}

void ManagerApp::start_plan(bool uninstall) {
    const Installation& inst = *snapshot_->installation;
    PendingPlan pending;
    pending.uninstall = uninstall;
    pending.plan = uninstall ? plan_uninstall(*package_, inst, remove_everything_, restore_backup_)
                             : plan_install(*package_, inst, game_, exe_, may_replace_dll());
    plan_ = std::move(pending);
    open_plan_ = true;
}

void ManagerApp::start_switch_to_harmony() {
    PendingPlan pending;
    pending.to_harmony = true;
    pending.plan = plan_switch_to_harmony(*snapshot_->installation);
    plan_ = std::move(pending);
    open_plan_ = true;
}

bool ManagerApp::may_replace_dll() const {
    return replace_foreign_dll_ || (snapshot_ && snapshot_->installation && snapshot_->installation->harmony);
}

void ManagerApp::run_plan() {
    const PendingPlan pending = std::move(*plan_);
    plan_.reset();
    if (!may_write_now(tr("Nothing changed"))) return;
    const bool replace_dll = may_replace_dll();  // of the folder the plan was made from
    const auto done = [this, uninstall = pending.uninstall, to_harmony = pending.to_harmony](bool left, bool scheduled) {
        if (to_harmony) {
            show_message(tr("Done"), tr("The game starts with Harmony from now on."));
        } else {
            plan_done(uninstall, left, scheduled);
        }
    };
    const ApplyResult result = apply_plan(*package_, pending.plan, game_, exe_);
    refresh();
    if (!result.ok) {
        const std::string what = pending.to_harmony  ? tr("The switch to Harmony did not finish")
                                 : pending.uninstall ? tr("Anvil was not fully uninstalled")
                                                     : tr("Anvil was not fully installed");
        std::optional<Elevation> retry;
        if (result.access_denied) {
            // The options the player chose; the elevated copy plans again from the folder as it is then.
            Elevation e;
            e.step.kind = ElevatedStep::Kind::Plan;
            e.step.game = game_;
            e.step.uninstall = pending.uninstall;
            e.step.everything = remove_everything_;
            e.step.restore_backup = restore_backup_;
            e.step.replace_foreign_dll = replace_dll;
            e.step.to_harmony = pending.to_harmony;
            e.what = what;
            e.done = [done](const ElevatedResult& r) { done(r.manager_left, r.manager_scheduled); };
            retry = std::move(e);
        }
        failed(what,
               result.error + (result.done > 0 ? "\n\n" + std::string(tr("The steps before it are done; run it again once "
                                                                        "the cause is fixed."))
                                               : std::string()),
               std::move(retry));
        return;
    }
    done(result.manager_left, false);
}

void ManagerApp::plan_done(bool uninstall, bool manager_left, bool removed_at_restart) {
    if (uninstall) {
        remove_link(start_menu_link(), game_ / kManagerExe);
        start_menu_game_.clear();
    }
    if (!uninstall) {
        show_message(tr("Done"), trf("Anvil {0} is installed. Start the game to load your plugins.", {package_->version}));
    } else if (manager_left && removed_at_restart) {
        show_message(tr("Done"), tr("Anvil is uninstalled. AnvilManager.exe in the game folder goes when Windows restarts."));
        close_after_message_ = true;
    } else if (manager_left) {
        const bool scheduled = remove_after_exit(game_ / kManagerExe);
        show_message(tr("Done"), scheduled ? tr("Anvil is uninstalled. The Manager closes now and removes its copy in "
                                                "the game folder.")
                                           : tr("Anvil is uninstalled. Delete AnvilManager.exe in the game folder "
                                                "yourself once the Manager is closed."));
        close_after_message_ = true;
    } else {
        show_message(tr("Done"), tr("Anvil is uninstalled. The game starts vanilla."));
    }
}

void ManagerApp::open_zip(const fs::path& file) {
    if (!may_write_now(tr("Not now"), true)) return;
    std::string error;
    auto zip = ZipArchive::open_file(file, error);
    if (!zip) {
        show_message(tr("Not a plugin zip"), u8(file.filename()) + ": " + error);
        return;
    }
    check_zip(std::move(*zip), u8(file.filename()), nullptr);
}

void ManagerApp::check_zip(ZipArchive zip, std::string name, const CatalogPlugin* pin) {
    wchar_t temp[MAX_PATH + 1] = {};
    GetTempPathW(MAX_PATH + 1, temp);
    zip_check_ = check_plugin_zip(zip, game_, temp, package_->standard_plugins);
    if (pin != nullptr && zip_check_->error.empty()) zip_check_->error = check_pinned_manifest(*pin, zip_check_->id, zip_check_->version);
    // A pin whose folder the team's list withdraws or blocks is not installed (design §15).
    if (pin != nullptr && zip_check_->error.empty()) {
        zip_check_->error = pinned_hash_refusal(zip_check_->hash, *trusted::run_copies().freshest());
    }
    zip_ = std::move(zip);
    zip_name_ = std::move(name);
    zip_anyway_ = false;
    zip_ack_ = false;
    open_zip_ = true;
}

void ManagerApp::downloaded(ZipDownload download) {
    const std::optional<CatalogPlugin> plugin = std::move(download_);
    download_.reset();
    if (!plugin) return;
    if (!download.error.empty()) {
        show_message(tr("The plugin was not installed"), zip_file_name(*plugin) + ": " + download.error);
        return;
    }
    if (!may_write_now(tr("Not now"), true)) return;
    std::string error;
    auto zip = ZipArchive::open(std::move(download.bytes), error);
    if (!zip) {
        show_message(tr("Not a plugin zip"), zip_file_name(*plugin) + ": " + error);
        return;
    }
    check_zip(std::move(*zip), zip_file_name(*plugin), &*plugin);
}

void ManagerApp::install_zip() {
    if (!may_write_now(tr("Nothing changed"))) return;
    const PluginInstallResult result = install_plugin_zip(*zip_, *zip_check_, game_);
    const std::string id = zip_check_->id;
    std::optional<Elevation> retry;
    if (!result.ok && result.access_denied && !zip_check_->hash.empty()) {
        // The bytes the player confirmed; the elevated copy checks them again and installs only them.
        Elevation e;
        e.step.kind = ElevatedStep::Kind::PluginZip;
        e.step.game = game_;
        e.step.plugin_id = id;
        e.step.plugin_hash = zip_check_->hash;
        e.zip = zip_->bytes();
        e.what = tr("The plugin was not installed");
        e.done = [this, id](const ElevatedResult& r) {
            show_message(tr("Done"), trf("{0} is installed in {1}. It loads when the game starts.", {id, "anvil/plugins/" + r.folder}));
        };
        retry = std::move(e);
    }
    zip_.reset();
    zip_check_.reset();
    refresh();
    if (!result.ok) {
        failed(tr("The plugin was not installed"), result.error, std::move(retry));
        return;
    }
    show_message(tr("Done"), trf("{0} is installed in {1}. It loads when the game starts.",
                                 {id, "anvil/plugins/" + u8(result.folder.filename())}));
}

void ManagerApp::dropped(const fs::path& file) {
    if (_wcsicmp(file.extension().c_str(), L".zip") != 0) {
        show_message(tr("Not a zip"), tr("Drop a plugin's zip (<id>-<version>.zip) here to install it."));
        return;
    }
    open_zip(file);
}

void ManagerApp::show_message(std::string title, std::string text) {
    message_title_ = std::move(title);
    message_text_ = std::move(text);
    elevation_.reset();
    open_message_ = true;
}

void ManagerApp::failed(const std::string& what, const std::string& error, std::optional<Elevation> retry) {
    show_message(what, error + (retry ? "\n\n" + std::string(tr("Windows refused access to the game folder. The Manager can "
                                                                "run this step again as administrator: Windows asks you "
                                                                "first, and the rest of the Manager keeps running as you."))
                                      : std::string()));
    elevation_ = std::move(retry);
}

std::optional<ManagerApp::Elevation> ManagerApp::write_retry(const std::string& target, const std::optional<std::string>& base,
                                                             const std::function<bool(const fs::path&, std::string&)>& edit,
                                                             std::string what, std::function<void(const ElevatedResult&)> done) {
    if (!write_target_problem(target).empty()) return std::nullopt;
    wchar_t temp[MAX_PATH + 1] = {};
    if (GetTempPathW(MAX_PATH + 1, temp) == 0) return std::nullopt;
    // A folder of its own, so the edit's temporary file lands beside the copy.
    const fs::path folder = fs::path(temp) / (L"AnvilManager-edit-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                              std::to_wstring(GetTickCount64()));
    if (!CreateDirectoryW(folder.c_str(), nullptr)) return std::nullopt;
    const fs::path copy = folder / fs::path(widen(target)).filename();
    std::string error;
    std::optional<Elevation> retry;
    if ((!base || write_file_atomic(copy, *base, error)) && edit(copy, error)) {
        std::error_code ec;
        Elevation e;
        e.step.kind = ElevatedStep::Kind::WriteFile;
        e.step.game = game_;
        e.step.target = target;
        e.step.expected_sha256 = base ? sha256_bytes(base->data(), base->size()) : std::string();
        e.step.remove = !fs::exists(copy, ec);
        if (const auto content = e.step.remove ? std::optional<std::string>("") : read_text_file(copy, 4u << 20)) {
            e.step.content = *content;
            e.what = std::move(what);
            e.done = std::move(done);
            retry = std::move(e);
        }
    }
    remove_tree(folder);
    return retry;
}

void ManagerApp::run_as_administrator(Elevation e) {
    // Only this step runs elevated, in a copy of its own; this Manager waits for it.
    elevating_ = std::move(e);
    elevated_pending_ = std::async(std::launch::async, [window = window_, step = elevating_->step,
                                                         zip = std::move(elevating_->zip)] { return run_elevated(window, step, zip); });
}

void ManagerApp::elevated(ElevatedRun run) {
    std::optional<Elevation> step = std::move(elevating_);
    elevating_.reset();
    refresh();
    if (!step) return;
    if (run.cancelled) {
        show_message(tr("Nothing changed"), tr("Windows did not run the step as administrator."));
    } else if (!run.result) {
        failed(step->what, run.error);
    } else if (!run.result->ok) {
        failed(step->what, run.result->error);
    } else if (step->done) {
        step->done(*run.result);
    }
}

void ManagerApp::draw_modals() {
    if (open_plan_) ImGui::OpenPopup("###plan");
    if (open_zip_) ImGui::OpenPopup("###zip");
    if (open_approve_) ImGui::OpenPopup("###approve");
    if (open_overrule_) ImGui::OpenPopup("###overrule");
    if (open_download_) ImGui::OpenPopup("###download");
    if (open_message_) ImGui::OpenPopup("###message");
    open_plan_ = open_zip_ = open_message_ = open_approve_ = open_download_ = open_overrule_ = false;
    draw_plan_modal();
    draw_zip_modal();
    draw_download_modal();
    draw_approve_modal();
    draw_overrule_modal();
    draw_plugins_confirm();
    draw_switch_modal();

    next_modal(36);
    if (begin_dialog("###message", message_title_)) {
        wrapped(message_text_);
        // [OK] [Retry as administrator]: the one that only closes first.
        const DialogAnswer answer = elevation_ ? dialog_row(tr("OK"), tr("Retry as administrator")) : dialog_row(nullptr, tr("OK"));
        if (elevation_ && answer == DialogAnswer::Act && !may_write_now(tr("Nothing changed"))) {
            // The game started since the step was refused: it is now the folder's only writer.
            elevation_.reset();
            ImGui::CloseCurrentPopup();
        } else if (elevation_ && answer == DialogAnswer::Act) {
            std::optional<Elevation> e = std::move(elevation_);
            elevation_.reset();
            run_as_administrator(std::move(*e));
            ImGui::CloseCurrentPopup();
        } else if (answer != DialogAnswer::None) {
            ImGui::CloseCurrentPopup();
            if (close_after_message_) close_ = true;
        }
        ImGui::EndPopup();
    }

    // While the step runs as administrator, Windows' question first: no
    // buttons, and the pages behind it are read-only (read_only()).
    const bool elevating = elevated_pending_.valid() || shot_elevating_;
    if (elevating && !ImGui::IsPopupOpen("###elevating")) ImGui::OpenPopup("###elevating");
    next_modal(36);
    if (begin_dialog("###elevating", tr("Running as administrator"))) {
        wrapped(tr("Only this step runs as administrator, once you answer Windows. The rest of the Manager keeps "
                   "running as you."));
        if (!elevating) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void ManagerApp::draw_plan_modal() {
    next_modal(40);
    // Drawn every frame, also before the first snapshot, on the first-run screen
    // and without a package: the title reads them only while a plan is shown.
    const bool shown = plan_ && package_ && snapshot_ && snapshot_->installation;
    const bool same = shown && snapshot_->installation->installed() && snapshot_->installation->dll_version == package_->version;
    const std::string title = !shown            ? std::string()
                              : plan_->to_harmony ? std::string(tr("Switch to Harmony"))
                              : plan_->uninstall ? std::string(tr("Uninstall Anvil"))
                              : same             ? trf("Repair Anvil {0}", {package_->version})
                                                 : trf("Install Anvil {0}", {package_->version});
    if (!begin_dialog("###plan", title)) return;
    if (!shown) {  // no plan, or the folder read again has no installation to plan for
        plan_.reset();
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    // Uninstalling asks here what goes with Anvil; each answer plans again.
    if (plan_->uninstall) {
        const Installation& now = *snapshot_->installation;
        bool again = checkbox(tr("Remove my data too"), &remove_everything_);
        ::anvil::ui::checkbox_note(tr("Your plugins, their settings and data, crash reports and logs."));
        if (remove_everything_) {
            banner("remove-everything", Tone::Warn,
                   tr("They are deleted, not moved to the Recycle Bin: this cannot be undone. Installing Anvil again starts "
                      "without them."));
        }
        if (now.harmony_parked && now.dll != Installation::Dll::Foreign) {
            again |= checkbox(tr("Start the game with Harmony again"), &restore_backup_);
        } else if (now.backup) {
            again |= checkbox(trf("Restore {0} from the backup", {now.backup->name}).c_str(), &restore_backup_);
            if (restore_backup_ && now.backup->name != "version.dll") {
                weak_wrapped(trf("Saves made with Mei may show garbled text in {0}.", {now.backup->name}));
            }
        }
        if (again) plan_->plan = plan_uninstall(*package_, now, remove_everything_, restore_backup_);
        ImGui::Spacing();
    }
    const Plan& plan = plan_->plan;
    if (!plan.refused.empty()) banner("refused", Tone::Bad, plan.refused);
    for (const std::string& note : plan.notes) bullet(note);
    if (plan.steps.empty() && plan.refused.empty()) wrapped(tr("Nothing to change."));
    if (!plan.steps.empty()) {
        // The folder on a line of its own, wrapped at its separators; the changes
        // under it, open while they are few enough to read at once.
        weak_wrapped(trf("In {0}", {u8(game_)}));
        ImGui::SetNextItemOpen(plan.steps.size() <= kOpenChangesUpTo, ImGuiCond_Appearing);
        if (ImGui::TreeNode("changes", "%s", trn("{0} change|{0} changes", static_cast<long long>(plan.steps.size())).c_str())) {
            for (const Step& step : plan.steps) bullet(i18n::format(step_text(step.kind), {step.path, step.to}));
            ImGui::TreePop();
        }
    }
    const Installation& inst = *snapshot_->installation;
    const bool repair = inst.installed() && inst.dll_version == package_->version;
    const char* go = plan_->to_harmony ? tr("Switch") : plan_->uninstall ? tr("Uninstall") : repair ? tr("Repair") : tr("Install");
    const DialogAnswer answer = dialog_row(tr("Cancel"), go, ActStyle::Primary, !plan.steps.empty() && plan.refused.empty() && !read_only());
    if (answer == DialogAnswer::Act) {
        ImGui::CloseCurrentPopup();
        run_plan();
    } else if (answer == DialogAnswer::Cancel) {
        plan_.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void ManagerApp::draw_download_modal() {
    next_modal(40);
    const std::string title = download_ ? trf("Install {0}", {download_->name}) : std::string();
    if (!begin_dialog("###download", title)) return;
    if (!download_ || download_pending_.valid()) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const CatalogPlugin& plugin = *download_;
    // A pin the team's list withdrew after this catalog was made is refused
    // before anything is downloaded (design §15).
    if (const std::optional<trusted::Withdrawal> withdrawn =
            withdrawn_pin(plugin.id, plugin.version, plugin.zip.sha256, *trusted::run_copies().freshest())) {
        ::anvil::ui::strong_wrapped(trf("Can't install {0} {1}.", {plugin.name, plugin.version}).c_str());
        wrapped(withdrawn_pin_text(withdrawn->kind));
        const DialogAnswer refused = dialog_row(tr("Close"), tr("Get the current list"));
        if (refused == DialogAnswer::Act) get_current_list();
        if (refused != DialogAnswer::None) {
            download_.reset();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
        return;
    }
    wrapped(trf("Download {0} ({1} MB) from {2}?", {zip_file_name(plugin), megabytes(plugin.zip.size), zip_source(plugin)}));
    weak_wrapped(trf("It is installed only if its SHA-256 is {0}, the one in the list. Before that you see what it holds and "
                     "what anvil check finds.",
                     {plugin.zip.sha256}));
    const DialogAnswer answer = dialog_row(tr("Cancel"), tr("Download"));
    if (answer == DialogAnswer::Act) {
        download_pending_ = std::async(std::launch::async, download_pinned_zip, plugin);
        ImGui::CloseCurrentPopup();
    } else if (answer == DialogAnswer::Cancel) {
        download_.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void ManagerApp::draw_zip_modal() {
    next_modal(40);
    if (!begin_dialog_captioned("###zip", tr("Install a plugin"))) return;
    if (!zip_check_) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const PluginZipCheck& check = *zip_check_;
    DialogAnswer answer = DialogAnswer::None;
    if (!check.error.empty() || !check.report.manifest) {
        weak_wrapped(zip_name_);
        banner("error", Tone::Bad, trf("This zip cannot be installed: {0}", {check.error.empty() ? check.report.cannot_check : check.error}));
        answer = dialog_row(tr("Cancel"), tr("Install"), ActStyle::Primary, false);
    } else {
        // The approval prompt's layout with the verb Install (design §15, "The zip install dialog").
        const Manifest& m = *check.report.manifest;
        mui::PluginPrompt prompt;
        prompt.place = mui::OriginPlace::Install;
        prompt.above = zip_name_;
        prompt.name = m.name.empty() ? m.id : m.name;
        prompt.version = check.version;
        if (!check.installed_folder.empty()) {
            prompt.old_version = check.installed_version;
            prompt.note = tr("Its settings and data stay.");
        }
        prompt.byline = mui::prompt_byline(join(m.authors), std::string());
        // What the freshest copy of the team's list says of the folder as it would be installed.
        prompt.origin = shown_origin(trusted::facts_of(check.hash, m.repository, *trusted::run_copies().freshest()), check.hash);
        prompt.changes_game = changes_game(m);
        prompt.modules = m.modules.size();
        prompt.hooks = check.report.has_symbols ? static_cast<size_t>(check.report.symbols) : 0;
        prompt.details = {{tr("ID"), m.id}};
        if (!check.hash.empty()) prompt.details.push_back({tr("Files hash"), check.hash});
        if (const std::string link = mui::draw_prompt_top(prompt, &zip_ack_); !link.empty()) open_url(link);
        bool can_install = true;
        if (!check.ignored.empty()) weak_wrapped(trf("Not installed (outside the plugin's folder in the zip): {0}", {join(check.ignored)}));
        const auto problems = shown_problems(check.report);
        if (!problems.empty()) {
            begin_banner("problems", Tone::Warn);
            for (const cli::Problem& problem : problems) {
                wrapped(problem.file + (problem.line > 0 ? ":" + std::to_string(problem.line) : std::string()) + ": " + problem.message);
            }
            end_banner(Tone::Warn);
        }
        if (check.would_skip) {
            begin_banner("skip", Tone::Bad);
            wrapped(trf("Anvil would not load it with this eu4.exe: {0}", {i18n::text(check.report.skip_why)}));
            checkbox(tr("Install it anyway"), &zip_anyway_);
            end_banner(Tone::Bad);
            can_install = zip_anyway_;
        }
        mui::draw_prompt_bottom(prompt);
        answer = mui::prompt_buttons(prompt, zip_ack_, can_install && !read_only());
    }
    if (answer == DialogAnswer::Act) {
        ImGui::CloseCurrentPopup();
        install_zip();
    } else if (answer == DialogAnswer::Cancel) {
        zip_.reset();
        zip_check_.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

}  // namespace anvil::manager
