// The ImGui side of anvil-overlay: the notices and the panel (design §15).
// Everything here runs under Shared::mutex, in the EndScene hook or, for
// input, in the window procedure.
#include <anvil/anvil.hpp>

#include "core/loader_files.hpp"
#include "core/semver.hpp"
#include "core/versions.hpp"
#include "core/withdrawn_kept.hpp"
#include "i18n/cjk_font.hpp"
#include "net/https.hpp"
#include "notices.hpp"
#include "overlay.hpp"
#include "plugins_model.hpp"
#include "release.hpp"
#include "updates.hpp"
#include "ui/fonts.hpp"
#include "ui/forge_widgets.hpp"
#include "ui/frame_recovery.hpp"
#include "ui/imgui_colors.hpp"
#include "ui/log_view.hpp"
#include "ui/plugin_widgets.hpp"
#include "ui/plugins_host.hpp"
#include "ui/plugins_view.hpp"
#include "ui/setting_field.hpp"
#include "ui/team_list.hpp"
#include "ui/whats_new_view.hpp"

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <backends/imgui_impl_dx9.h>
#include <backends/imgui_impl_win32.h>
#include <objbase.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <climits>
#include <cmath>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <set>
#include <thread>
#include <utility>
#include <vector>

IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND window, UINT message, WPARAM wparam, LPARAM lparam);

namespace overlay {
namespace {

using anvil::i18n::N_;
using anvil::i18n::tr;
using anvil::i18n::trf;
using anvil::i18n::trn;

enum class Tab { None, Plugins, Notices, WhatsNew, Crash, Log };

struct ShownNotice {
    Notice notice;
    ULONGLONG seen = 0;  // ms the player could see it (seen_ms), toward the notification time
    bool closed = false;
};

struct Ui {
    // ImGui
    IDirect3DDevice9* dx9_device = nullptr;  // the DX9 backend's device
    HWND win32_window = nullptr;             // the Win32 backend's window
    bool was_visible = false;
    double font_scale = 0.0;  // the scale the fonts were loaded for
    anvil::i18n::Language font_language = anvil::i18n::Language::English;  // and the language
    bool system_fonts = false;  // the CJK fonts of Windows are merged in
    ImGuiStyle base_style;

    // The badge in the main menu: the status it shows, read again at most once
    // a second and only when the core's generation moved.
    AnvilControlStatus badge_status{};
    ULONGLONG badge_refreshed = 0;
    std::optional<uint64_t> badge_generation;
    size_t waiting_for_build = 0;  // plugins_waiting_for_build at the start

    // Notices
    bool start_built = false;  // known_notices: when the game is ready
    bool look_built = false;   // look_notices: then, or when the team's list's request ends
    std::vector<ShownNotice> start;
    ULONGLONG last_frame = 0;  // the previous ui_frame, for seen_ms
    // The copy of the team's list whose holds were last written (ADR 0016 A2),
    // and the running plugins already told that a hold stops them.
    std::shared_ptr<const anvil::trusted::List> holds_from;
    std::set<std::string> held_next_told;
    std::vector<Notice> session;
    std::vector<bool> session_closed;  // per session notice: closed by the player in this session

    // The release check (release.hpp): once per start.
    bool release_started = false;     // the worker thread was started
    std::optional<anvil::net::Release> latest;  // GitHub's answer

    // Anvil's own updates (updates.hpp, anvil-update's service): the question
    // asked in this start; the offer the player closed in this start; the phase
    // whose notice is up; the pin's notes and the version they are of; whether
    // the loader's rollback is told in this start (once per version), and its
    // "Try <new> again" waiting for the confirmation.
    bool updates_questioned = false;
    bool update_offer_closed = false;
    // The catalog plugins' updates (ADR 0026 point 10): the state each was last shown in.
    std::map<std::string, uint32_t> plugin_update_states;
    uint32_t update_phase = ANVIL_UPDATE_IDLE;
    std::vector<std::string> update_notes;
    std::string update_notes_for;
    std::optional<bool> rollback_tell;
    bool rollback_off_told = false;  // anvil#865: once per start
    std::string rollback_from;  // the version the loader went back from, as first told
    bool rollback_confirming = false;
    int64_t pin_sequence_recorded = 0;  // the signed pin's sequence written to catalog-seen.toml

    // "What's new" (design §15), read once per start: Anvil's notes (this
    // plugin's whats-new.json), the other plugins with theirs, what changed
    // since the player was last told, and the record to write when its notice ends.
    std::vector<anvil::ui::ReleaseNotes> anvil_notes;
    std::vector<anvil::ui::InstalledPlugin> installed;
    anvil::ui::WhatsNew whats_new;
    std::optional<anvil::ui::SeenVersions> whats_new_record;
    // What whats_new was worked out from, and each whats-new.json's text by plugin
    // id: the lines a font lacks fall back to English at the first frame drawn,
    // when ImGui and its fonts exist (check_notes_fonts).
    std::optional<anvil::ui::SeenVersions> whats_new_seen;
    bool whats_new_earlier_start = false;  // read at load (whats_new_at_load)
    std::map<std::string, std::string, std::less<>> notes_texts;
    bool notes_fonts_checked = false;

    // Approve from the team's list (ADR 0016 points 17-23, design §15): one
    // request when the game is ready and one when the player turns it on, each
    // on a thread of its own; only such a list approves.
    bool list_planned = false;  // the start's request was decided
    // The run's requests and what they left (src/ui/team_list.hpp). While one is
    // out, the plugins that need a look wait for it.
    anvil::ui::TeamListRequests list_requests;
    std::vector<std::string> list_approved;        // ids the list approved in this game
    std::vector<std::string> list_approved_names;  // "Bellows 2.4.0", for the start notice
    // The offer after a hand approval of a listed version with the opt-in off.
    std::string offer_id, offer_version;

    // Panel caches: read again at most once a second, and then only when the
    // core's generation moved or the overlay's own facts did (facts_moved,
    // model_stale).
    ULONGLONG refreshed = 0;
    std::optional<uint64_t> generation;  // the core's, as the caches read it
    bool facts_moved = false;            // the overlay's own facts moved since (a dirty frame)
    AnvilControlStatus status{};
    std::vector<PluginRow> plugins;
    std::vector<ModRow> mods;
    bool confirm_restart = false;  // "Restart game..." was clicked; the confirmation is shown
    // EU4 Harmony's version.dll waits parked in the game folder (design §2),
    // read once per start; its one notice is up and not yet recorded; and
    // "Switch to Harmony..." was clicked.
    bool harmony_parked = false;
    bool other_loader_unrecorded = false;
    bool confirm_switch = false;
    std::vector<std::string> warnings;
    bool warnings_open = false;  // their banner shows the lines
    bool crash_loaded = false;
    std::optional<CrashInfo> crash;
    std::string log;
    std::vector<anvil::ui::LogLine> log_lines;  // `log` in lines, rebuilt with it
    anvil::ui::LogFilter log_filter;            // the Log tab's level chips
    ULONGLONG log_refreshed = 0;
    bool log_follow = true;
    bool log_scroll = false;
    Tab requested_tab = Tab::None;

    // The Plugins tab (ADR 0013): the view model, rebuilt with the caches, and
    // the tab's selection, search and filters.
    std::optional<OverlayPlugins> model;
    bool model_stale = false;  // a write since: read it again before the next frame draws it
    // The team's list (ADR 0016): the facts the model was built with; a local
    // plugin's folder hash is computed once per start, when the list names its id.
    ListFacts lists;
    std::set<std::string, std::less<>> hashing;  // local plugins whose hash a thread was started for
    std::string revoked_entry, revoked_name;  // the last revocation, its result shown where it was made
    anvil::ui::PluginsTab plugins_tab;
    // Settings being edited
    anvil::ui::FieldEdits field_edits;  // what the player is typing into a setting's field
    std::string record_plugin;
    AnvilSetting record_setting = 0;
    std::string message;  // the result of the last action
    bool message_error = false;

    // Clipboard: written after the frame, outside the mutex; read on Ctrl+V.
    std::string copy;
    bool copy_pending = false;
    std::string paste;
};

Ui& ui() {
    static Ui u;
    return u;
}

using anvil::ui::Glyph;
using anvil::ui::Tone;

// A notice's state, as its bar and glyph say it.
Tone kind_tone(NoticeKind kind) {
    return kind == NoticeKind::Error ? Tone::Bad : kind == NoticeKind::Warning ? Tone::Warn : Tone::Info;
}

float scale() { return static_cast<float>(shared().scale.load()); }

void say(std::string text, bool error) {
    Ui& u = ui();
    u.message = std::move(text);
    u.message_error = error;
}

// A translated text as one ImGui line or a wrapped one.
void line(const std::string& text) { ImGui::TextUnformatted(text.c_str()); }
void wrapped(const std::string& text) { anvil::ui::text_wrapped(text); }
void weak(const std::string& text) { ImGui::TextDisabled("%s", text.c_str()); }
void weak_wrapped(const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    wrapped(text);
    ImGui::PopStyleColor();
}

void copy_to_clipboard(const std::string& text) {
    Ui& u = ui();
    u.copy = text;
    u.copy_pending = true;
}

// ---- data ------------------------------------------------------------------------

void load_crash() {
    Ui& u = ui();
    if (u.crash_loaded) return;
    u.crash = shared().control.previous_crash();  // marks it as shown for later starts
    u.crash_loaded = true;
}

// The folder hashes the hashing threads found ("" when one could not hash).
struct LocalHashes {
    std::mutex mutex;
    std::map<std::string, std::string, std::less<>> done;
};

LocalHashes& local_hashes() {
    static LocalHashes h;
    return h;
}

// Every local plugin a hashing thread was started for has its hash (or "").
bool local_hashes_ready() {
    const Ui& u = ui();
    std::lock_guard lock(local_hashes().mutex);
    return std::all_of(u.hashing.begin(), u.hashing.end(), [](const std::string& id) { return local_hashes().done.contains(id); });
}

// The facts of the team's list for this refresh (design §14.2): the freshest
// copy, the versions kept, and the folder hashes of the local plugins it names.
// A hash reads the whole folder, so a thread of its own computes it,
// once per start; until it is done, the plugin's card has its declared source.
void refresh_lists() {
    Ui& u = ui();
    u.lists.list = anvil::trusted::run_copies().freshest();
    const std::filesystem::path& data = shared().data_dir;  // anvil/data/anvil-overlay
    u.lists.kept = data.empty() ? anvil::ui::KeptHashes{} : anvil::read_withdrawn_kept(data.parent_path().parent_path());
    if (!shared().control.has_list_calls()) return;
    for (const PluginRow& row : u.plugins) {
        if (!row.mod.empty() || u.hashing.contains(row.id)) continue;
        if (!anvil::ui::list_names_id(*u.lists.list, row.id)) continue;
        u.hashing.insert(row.id);
        try {
            std::thread([id = row.id] {
                const auto started = std::chrono::steady_clock::now();
                std::string hash;
                try {
                    hash = shared().control.plugin_hash(id);
                } catch (...) {
                }
                try {
                    const long long ms =
                        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
                    log_info(("team's list: " + std::string(hash.empty() ? "could not hash " : "hashed ") + id + " in " +
                              std::to_string(ms) + " ms")
                                 .c_str());
                } catch (...) {
                }
                try {
                    std::lock_guard lock(local_hashes().mutex);
                    local_hashes().done[id] = std::move(hash);
                } catch (...) {
                }
                shared().mark_dirty();
            }).detach();
        } catch (const std::exception&) {
            log_warning(("cannot start the thread that hashes " + row.id).c_str());
        }
    }
    std::lock_guard lock(local_hashes().mutex);
    u.lists.local_hashes = local_hashes().done;
}

void refresh(bool force) {
    Ui& u = ui();
    const ULONGLONG now = GetTickCount64();
    if (!force && u.refreshed != 0 && now - u.refreshed < 1000) return;
    const ControlClient& control = shared().control;
    // Taken before the reads: a change while they run moves it again, and the
    // next check reads again.
    const std::optional<uint64_t> generation = control.generation();
    if (!force && !u.facts_moved && u.refreshed != 0 && generation.has_value() && generation == u.generation) {
        u.refreshed = now;
        return;
    }
    u.generation = generation;
    u.facts_moved = false;
    u.status = control.status();
    u.plugins = control.plugins();
    u.mods = control.mod_plugins();
    u.warnings = control.warnings();
    static const std::vector<std::string> standard = standard_plugin_ids();
    refresh_lists();
    u.model = build_overlay_plugins(control, u.status, u.plugins, u.mods, standard, u.lists);
    u.model_stale = false;
    load_crash();
    u.refreshed = now;
    // After an approval nothing may wait any more: the row goes, and the notice
    // with it when nothing else is in it.
    if (std::none_of(u.mods.begin(), u.mods.end(), [](const ModRow& m) { return m.waiting(); })) {
        for (ShownNotice& shown : u.start) {
            if (shown.notice.id != "plugins-look") continue;
            std::erase_if(shown.notice.rows, [](const NoticeRow& r) { return r.icon == NoticeRow::Icon::Waits; });
            if (shown.notice.rows.empty()) shown.closed = true;
        }
    }
}

// `id` by value: a notice's button passes its own action's plugin, and that
// action is erased from the notice below.
void disable_plugin(const std::string id) {
    const std::string error = shared().control.disable_next_start(id);
    if (error.empty()) {
        say(trf("{0} is disabled from the next start (disabled_plugins in anvil.toml).", {id}), false);
    } else {
        say(trf("Cannot disable {0}: {1}", {id, error}), true);
    }
    refresh(true);
    // The notices offer it no more.
    for (ShownNotice& shown : ui().start) {
        auto& actions = shown.notice.actions;
        actions.erase(std::remove_if(actions.begin(), actions.end(),
                                     [&](const NoticeAction& a) {
                                         return a.type == NoticeAction::Type::DisablePlugin && a.plugin == id &&
                                                error.empty();
                                     }),
                      actions.end());
        if (error.empty() && shown.notice.id == "crash") {
            shown.notice.lines.push_back(trf("{0} is disabled from the next start.", {id}));
        }
    }
}

// ---- the release check (design §15, ADR 0005) ------------------------------------------

// What the worker thread hands to the frame.
struct ReleaseResult {
    std::mutex mutex;
    anvil::net::ReleaseCheck check;
};
ReleaseResult& release_result() {
    static ReleaseResult r;
    return r;
}

std::string read_small_file(const std::filesystem::path& file, std::uintmax_t limit = 64 * 1024) {
    std::error_code ec;
    if (file.empty() || std::filesystem::file_size(file, ec) > limit || ec) return "";
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// The release whose notice the player closed, in anvil/data/anvil-overlay.
std::filesystem::path dismissed_file() {
    const std::filesystem::path& dir = shared().data_dir;
    return dir.empty() ? dir : dir / "release-notice.txt";
}

std::string running_version() {
    const AnvilControlStatus status = shared().control.status();
    return status.anvil_version != nullptr ? status.anvil_version : "";
}

bool benchmark_start() {
    wchar_t value[2] = {};
    return GetEnvironmentVariableW(L"ANVIL_BENCHMARK", value, 2) > 0;
}

// The GET on a thread of its own: the game's threads never wait for the network.
void start_release_check() {
    Ui& u = ui();
    if (u.release_started) return;
    u.release_started = true;
    const std::string version = running_version();
    std::wstring agent = L"anvil-overlay/";
    for (const char c : version) agent += static_cast<wchar_t>(static_cast<unsigned char>(c));
    log_info("release check: asking api.github.com for the latest Anvil release");
    try {
        std::thread([agent] {
            anvil::net::ReleaseCheck check;
            // A thread of its own: an exception that left it would end the
            // game. The check then answers with an error, or with none.
            try {
                // winhttp.dll is delay-loaded: only from System32, and only here.
                if (LoadLibraryExW(L"winhttp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) == nullptr) {
                    check.english_error = "winhttp.dll cannot be loaded (error " + std::to_string(GetLastError()) + ")";
                } else {
                    check = anvil::net::fetch_latest_release(agent);
                }
            } catch (...) {
                try {
                    check.english_error = "the release check failed";
                } catch (...) {
                }
            }
            try {
                std::lock_guard lock(release_result().mutex);
                release_result().check = std::move(check);
            } catch (...) {
            }
            shared().release_done.store(true, std::memory_order_release);
            shared().mark_dirty();
        }).detach();
    } catch (const std::exception&) {
        log_warning("release check: cannot start its thread");
    }
}

// The worker's answer: the notice of a newer release, or a line in the log.
void take_release_result() {
    Ui& u = ui();
    anvil::net::ReleaseCheck check;
    {
        std::lock_guard lock(release_result().mutex);
        check = std::move(release_result().check);
    }
    if (!check.release) {
        log_warning(("release check: no answer (" + check.english_error + ")").c_str());
        return;
    }
    const std::string running = running_version();
    log_info(("release check: the latest release is " + check.release->tag + ", this is Anvil " + running).c_str());
    u.latest = check.release;
    if (auto notice = release_notice(*check.release, running, dismissed_tag(read_small_file(dismissed_file())))) {
        u.start.push_back({std::move(*notice), 0, false});
    }
}

// The player closed the release notice or opened its page: not again for that release.
void dismiss_release_notice() {
    Ui& u = ui();
    for (ShownNotice& shown : u.start) {
        if (shown.notice.id == "release") shown.closed = true;
    }
    const std::filesystem::path file = dismissed_file();
    if (!u.latest || file.empty()) return;
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << u.latest->tag << "\n";
}

// ---- Anvil's own updates (ADR 0026, updates.hpp) ----------------------------------------

void open_in_browser(const std::string& url);  // below
void open_link(const std::string& url);

const AnvilUpdateService* updater() { return shared().updater.load(std::memory_order_acquire); }

AnvilUpdateStatus updater_status() {
    AnvilUpdateStatus status{};
    status.size = sizeof status;
    if (const AnvilUpdateService* service = updater()) service->status(&status);
    return status;
}

// The version whose rollback the player was told of, in anvil/data/anvil-overlay.
std::filesystem::path rollback_seen_file() {
    const std::filesystem::path& dir = shared().data_dir;
    return dir.empty() ? dir : dir / "rollback-seen.txt";
}

// current.toml's `previous`, the version the Manager's "Go back to" returns to
// (ADR 0026 point 8); "" without one, for one the team withdrew, or in the layout before ADR 0026.
std::string kept_version() {
    const std::filesystem::path& dir = shared().data_dir;
    if (dir.empty()) return {};
    const std::filesystem::path anvil_dir = dir.parent_path().parent_path();
    const auto current = anvil::versions::read_current(anvil::versions::current_file(anvil_dir));
    if (!current || current->previous.empty() || current->previous == current->current) return {};
    if (anvil::versions::read_withdrawn(anvil_dir).has(current->previous)) return {};
    std::error_code ec;
    if (!std::filesystem::is_directory(anvil::versions::version_dir(anvil_dir, current->previous), ec)) return {};
    return current->previous;
}

// Puts up the notice `id`, or makes the one up follow the status; `fresh` (a
// new phase) shows it again with its full time, and nothing (nullopt) closes
// it. In the same phase, nothing leaves it as it is.
void put_notice(const char* id, std::optional<Notice> notice, bool fresh) {
    Ui& u = ui();
    for (ShownNotice& shown : u.start) {
        if (shown.notice.id != id) continue;
        if (!notice) {
            if (fresh) shown.closed = true;
            return;
        }
        shown.notice = std::move(*notice);
        if (fresh) {
            shown.closed = false;
            shown.seen = 0;
        }
        return;
    }
    if (notice) u.start.push_back({std::move(*notice), 0, false});
}

// The pin's "What's new" lines of `latest`, in the player's language: at most
// four in a notice; the rest are in the panel after the update.
void read_update_notes(const AnvilUpdateStatus& status) {
    Ui& u = ui();
    if (u.update_notes_for == status.latest) return;
    u.update_notes_for = status.latest;
    u.update_notes.clear();
    const AnvilUpdateService* service = updater();
    if (service == nullptr || status.latest[0] == '\0') return;
    const std::string language = anvil::i18n::language_code(anvil::i18n::language());
    service->notes(
        language.c_str(),
        [](const char* line, void* context) {
            try {
                if (line != nullptr) static_cast<std::vector<std::string>*>(context)->emplace_back(line);
            } catch (...) {
            }
        },
        &u.update_notes);
    if (u.update_notes.size() > 4) u.update_notes.resize(4);
}

// anvil-update's catalog plugin updates (ADR 0026 point 10) to their notices:
// one per plugin, shown again when its state changes. A service from before
// them has no plugins().
void take_plugin_updates() {
    Ui& u = ui();
    const AnvilUpdateService* service = updater();
    if (service == nullptr || service->size < offsetof(AnvilUpdateService, stage_plugin) + sizeof(service->stage_plugin) ||
        service->plugins == nullptr) {
        return;
    }
    std::vector<AnvilUpdatePlugin> plugins(32);
    for (AnvilUpdatePlugin& p : plugins) p.size = sizeof p;
    const uint32_t count = service->plugins(plugins.data(), static_cast<uint32_t>(plugins.size()));
    plugins.resize(std::min<size_t>(count, plugins.size()));
    for (const AnvilUpdatePlugin& p : plugins) {
        const auto seen = u.plugin_update_states.find(p.id);
        const bool fresh = seen == u.plugin_update_states.end() || seen->second != p.state;
        if (fresh && p.state == ANVIL_UPDATE_PLUGIN_STAGED) {
            log_info(("update: plugin " + std::string(p.id) + " " + p.version + " comes in at the next start").c_str());
        } else if (fresh && p.state == ANVIL_UPDATE_PLUGIN_FAILED) {
            log_warning(("update: plugin " + std::string(p.id) + ": " + p.message).c_str());
        }
        u.plugin_update_states[p.id] = p.state;
        put_notice(("plugin-update:" + std::string(p.id)).c_str(), plugin_update_notice(p), fresh);
    }
}

// anvil-update's status to the notices "update" and "rollback".
void take_updater_status() {
    Ui& u = ui();
    if (!u.start_built || updater() == nullptr) return;
    const AnvilUpdateStatus status = updater_status();
    read_update_notes(status);
    const bool fresh = status.phase != u.update_phase;
    // The player cancelled: the service is back at the offer, the notice says nothing changed.
    const bool cancelled = u.update_phase == ANVIL_UPDATE_RUNNING && status.phase == ANVIL_UPDATE_NEWER;
    u.update_phase = status.phase;
    if (cancelled) {
        u.update_offer_closed = true;
        log_info("update: cancelled by the player");
        put_notice("update", update_cancelled_notice(status), true);
    }
    if (fresh && status.phase == ANVIL_UPDATE_FAILED) {
        log_warning(("update: " + std::string(status.message[0] != '\0' ? status.message : "failed")).c_str());
    } else if (fresh && status.phase == ANVIL_UPDATE_STAGED) {
        log_info(("update: Anvil " + std::string(status.staged) + " starts with the next start").c_str());
    }
    // A version tried again after the rollback has the rollback's notice.
    const bool retried = !u.rollback_from.empty() && u.rollback_from == status.staged;
    if (!cancelled && !retried) put_notice("update", update_notice(status, u.update_notes, u.update_offer_closed), fresh);
    take_plugin_updates();
    // A signed pin it accepted raises the floor of ADR 0021 point 4: the game
    // writes catalog-seen.toml while it runs, through anvil.control.
    if (status.sequence > u.pin_sequence_recorded) {
        u.pin_sequence_recorded = status.sequence;
        const std::string error = shared().control.record_catalog_seen("anvil.json", status.sequence);
        if (!error.empty()) log_warning(("update: cannot record the pin's sequence: " + error).c_str());
    }
    // A pending version that cannot go back on its own here (anvil#865): told once per start, since
    // such a folder keeps nothing the overlay writes either.
    if (!u.rollback_off_told && status.rollback_off != 0) {
        u.rollback_off_told = true;
        if (std::optional<Notice> n = rollback_off_notice(status)) {
            log_info("update: told that Anvil cannot go back on its own in this folder (anvil#865)");
            put_notice("rollback-off", std::move(n), true);
        }
    }
    // The loader went back (ADR 0026 point 7): told once per version, which
    // current.toml keeps naming until a newer one is installed.
    if (!u.rollback_tell) {
        if (status.rolled_back_from[0] == '\0') return;
        u.rollback_tell = dismissed_tag(read_small_file(rollback_seen_file())) != status.rolled_back_from;
        if (*u.rollback_tell) {
            // "Try again" writes current.toml without the rollback: the notice keeps the version.
            u.rollback_from = status.rolled_back_from;
            log_info(("update: the loader went back from Anvil " + u.rollback_from).c_str());
            if (!rollback_seen_file().empty()) {
                std::ofstream out(rollback_seen_file(), std::ios::binary | std::ios::trunc);
                out << u.rollback_from << "\n";
            }
        }
    }
    if (*u.rollback_tell) put_notice("rollback", rollback_notice(status, u.rollback_from, u.rollback_confirming), retried);
}

// Once the game is ready, and again when a setting changes (anvil-update
// checks again when the mode changes, never as the player's "Check now": a
// declined or rolled-back version stays unoffered, spec §8): ask, check
// through anvil-update, or nothing. Without anvil-update the older check of
// GitHub's latest release stands in (release.hpp).
void plan_updates() {
    Ui& u = ui();
    static const char* const kReleaseCheck[] = {"ask", "on", "off"};
    const auto option = static_cast<UpdatesOption>(shared().updates.load());
    const int64_t consent = shared().release_check.load();
    const std::string_view release_check = consent >= 0 && consent < 3 ? kReleaseCheck[consent] : "ask";
    const anvil::update::Updates value =
        benchmark_start() ? anvil::update::Updates::Off
                          : effective_updates(option, release_check, read_small_file(anvil::net::manager_settings_file()));
    const AnvilUpdateService* service = updater();
    if (value != anvil::update::Updates::Ask) {
        for (ShownNotice& shown : u.start) {
            if (shown.notice.id == "update-question") shown.closed = true;
        }
    }
    if (value == anvil::update::Updates::Ask) {
        if (!u.updates_questioned) {
            u.updates_questioned = true;
            u.start.push_back({updates_question(service != nullptr && updater_status().auto_available != 0), 0, false});
            log_info("updates: asking the player first");
        }
        return;
    }
    if (service == nullptr) {
        if (value != anvil::update::Updates::Off) start_release_check();
        return;
    }
    const uint32_t mode = value == anvil::update::Updates::Off    ? ANVIL_UPDATE_MODE_OFF
                          : value == anvil::update::Updates::Auto ? ANVIL_UPDATE_MODE_AUTO
                                                                  : ANVIL_UPDATE_MODE_NOTIFY;
    const AnvilResult result = service->check(mode, 0);
    if (result != ANVIL_OK) log_warning(("updates: the check was refused (" + std::to_string(result) + ")").c_str());
}

// The question's answers: the setting, as the panel's editor writes it.
void answer_updates(UpdatesOption option) {
    AnvilControlValue v{static_cast<int64_t>(option), 0.0, nullptr};
    const std::string error = shared().control.set("anvil-overlay", shared().updates_setting, v);
    if (!error.empty()) {
        log_warning(("updates: cannot save the answer: " + error).c_str());
        // This start follows the answer all the same.
        shared().updates.store(static_cast<int64_t>(option));
        shared().updates_changed.store(true);
        shared().mark_dirty();
    }
}

void updater_call(AnvilResult (*call)(), const char* what) {
    const AnvilUpdateService* service = updater();
    if (service == nullptr || call == nullptr) return;
    const AnvilResult result = call();
    if (result != ANVIL_OK) log_warning(("update: " + std::string(what) + " was refused (" + std::to_string(result) + ")").c_str());
}

// Anvil Manager beside the game (the Manager's install puts its copy there):
// it writes where Windows wants an administrator (ADR 0026 point 16). Without
// it, the release page of the version.
void open_manager() {
    wchar_t exe[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::error_code ec;
    const std::filesystem::path manager =
        length > 0 && length < MAX_PATH ? std::filesystem::path(exe).parent_path() / L"AnvilManager.exe" : std::filesystem::path();
    if (!manager.empty() && std::filesystem::is_regular_file(manager, ec)) {
        const std::u8string text = manager.u8string();
        open_in_browser(std::string(text.begin(), text.end()));
        return;
    }
    log_warning("update: AnvilManager.exe is not in the game folder; opening the release page");
    const AnvilUpdateStatus status = updater_status();
    if (status.latest[0] != '\0') open_link(release_page(status.latest));
}

// ---- "What's new" after an update (design §15) ------------------------------------------

// What the player was told about, in anvil/data/anvil-overlay.
std::filesystem::path seen_file() {
    const std::filesystem::path& dir = shared().data_dir;
    return dir.empty() ? dir : dir / "whats-new-seen.json";
}

void write_seen(const anvil::ui::SeenVersions& seen) {
    const std::filesystem::path file = seen_file();
    if (file.empty()) return;
    // Through a temporary file replaced in one step: a crash while writing leaves the old record.
    std::filesystem::path temp = file;
    temp += L".tmp";
    bool ok = false;
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << anvil::ui::seen_text(seen);
        out.flush();
        ok = static_cast<bool>(out);
    }
    ok = ok && MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!ok) {
        std::error_code ec;
        std::filesystem::remove(temp, ec);
        log_warning("what's new: cannot write whats-new-seen.json; the notice may show again at the next start");
    }
}

// Whether the overlay's font has every character of `text`. Anvil's CJK fonts
// hold the characters of Anvil's own texts only, so a plugin's lines in
// Chinese, Japanese or Korean may need some it lacks.
bool font_draws(const std::string& text) {
    const ImGuiIO& io = ImGui::GetIO();
    ImFont* font = io.FontDefault != nullptr ? io.FontDefault : (io.Fonts->Fonts.Size > 0 ? io.Fonts->Fonts[0] : nullptr);
    if (font == nullptr) return true;
    const char* at = text.c_str();
    const char* end = at + text.size();
    while (at < end) {
        unsigned int c = 0;
        const int n = ImTextCharFromUtf8(&c, at, end);
        if (n <= 0) break;
        at += n;
        if (c < 0x80) continue;
        if (c > IM_UNICODE_CODEPOINT_MAX || !font->IsGlyphInFont(static_cast<ImWchar>(c))) return false;
    }
    return true;
}

// whats-new.json in `folder`, in the player's language; none when there is no
// file, and a warning in anvil.log when it cannot be used. The text is kept for
// check_notes_fonts: this runs before ImGui and its fonts exist.
std::vector<anvil::ui::ReleaseNotes> read_notes(const std::filesystem::path& folder, const std::string& plugin) {
    std::error_code ec;
    const std::filesystem::path file = folder.empty() ? folder : folder / "whats-new.json";
    if (file.empty() || !std::filesystem::is_regular_file(file, ec)) return {};
    std::string error;
    const std::string text = read_small_file(file, 1024 * 1024);
    const std::string language = anvil::i18n::language_code(anvil::i18n::language());
    std::vector<anvil::ui::ReleaseNotes> notes = anvil::ui::parse_whats_new(text, language, error);
    if (!error.empty()) log_warning((plugin + ": whats-new.json is not used: " + error).c_str());
    if (!notes.empty()) ui().notes_texts[plugin] = text;
    return notes;
}

// A release in the player's language with a character the font lacks shows its
// English lines; true when one did. Needs ImGui's fonts (font_draws).
bool english_where_font_lacks(std::vector<anvil::ui::ReleaseNotes>& notes, const std::string& plugin) {
    const Ui& u = ui();
    const auto text = u.notes_texts.find(plugin);
    if (text == u.notes_texts.end()) return false;
    bool fell_back = false;
    for (anvil::ui::ReleaseNotes& release : notes) {
        if (std::all_of(release.notes.begin(), release.notes.end(), font_draws)) continue;
        std::string ignored;
        for (anvil::ui::ReleaseNotes& english : anvil::ui::parse_whats_new(text->second, "en", ignored)) {
            if (english.version == release.version) release.notes = std::move(english.notes);
        }
        fell_back = true;
    }
    if (fell_back) log_info((plugin + ": whats-new.json has characters the font lacks; English lines shown").c_str());
    return fell_back;
}

// Once per start, with the start's notices: what changed since the player was
// last told. Nothing to tell writes the record at once; otherwise the notice
// does when it ends (settle_whats_new). A benchmark start reads and writes nothing.
void build_whats_new() {
    Ui& u = ui();
    Shared& s = shared();
    if (s.data_dir.empty() || benchmark_start()) return;
    const std::filesystem::path anvil_dir = s.data_dir.parent_path().parent_path();
    const std::string running = running_version();
    u.anvil_notes = read_notes(s.plugin_dir, "anvil-overlay");
    static const std::vector<std::string> standard = standard_plugin_ids();
    u.installed.clear();
    for (const PluginRow& row : s.control.plugins()) {
        if (row.version.empty() || std::find(standard.begin(), standard.end(), row.id) != standard.end()) continue;
        anvil::ui::InstalledPlugin plugin{row.id, row.name, row.version, {}};
        // From the plugin's folder (a core before 1.29 does not say it: anvil/plugins/<id>); a plugin
        // from a mod shows its versions only.
        const std::filesystem::path folder =
            row.folder.empty() ? anvil_dir / "plugins" / row.id
                               : std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(row.folder.data()),
                                                                     row.folder.size()));
        if (row.mod.empty()) plugin.releases = read_notes(folder, row.id);
        u.installed.push_back(std::move(plugin));
    }
    const std::string seen_text = read_small_file(seen_file());
    const std::optional<anvil::ui::SeenVersions> seen =
        seen_text.empty() ? std::nullopt : anvil::ui::parse_seen(seen_text);
    u.whats_new_seen = seen;
    u.whats_new = anvil::ui::whats_new(seen, u.whats_new_earlier_start, running, u.anvil_notes, u.installed);
    const anvil::ui::SeenVersions now = anvil::ui::seen_now(seen, running, u.installed);
    if (u.whats_new.empty()) {
        if (!seen || !(*seen == now)) write_seen(now);
        return;
    }
    const std::string line = "what's new: " +
                             (u.whats_new.anvil_to.empty()
                                  ? std::string("Anvil unchanged")
                                  : "Anvil " + (u.whats_new.anvil_from.empty() ? std::string("?") : u.whats_new.anvil_from) +
                                        " -> " + u.whats_new.anvil_to + " (" + std::to_string(u.whats_new.anvil_notes.size()) +
                                        " lines)") +
                             ", " + std::to_string(u.whats_new.plugins.size()) + " plugin(s) updated";
    log_info(line.c_str());
    u.whats_new_record = now;
    u.start.push_back({whats_new_notice(u.whats_new), 0, false});
}

// ---- Anvil and EU4 Harmony (design §2) ---------------------------------------------------

// That the player was told once, in anvil/data/anvil-overlay.
std::filesystem::path other_loader_seen_file() {
    const std::filesystem::path& dir = shared().data_dir;
    return dir.empty() ? dir : dir / "other-loader-seen.txt";
}

// The folder of eu4.exe: <EU4>/anvil/data/anvil-overlay is the data folder.
std::filesystem::path game_dir() {
    const std::filesystem::path& dir = shared().data_dir;
    return dir.empty() ? dir : dir.parent_path().parent_path().parent_path();
}

// Once per start, with the start's notices.
void find_other_loader() {
    Ui& u = ui();
    if (shared().data_dir.empty()) return;
    u.harmony_parked = anvil::loaders::parked(game_dir(), anvil::loaders::Loader::Harmony);
    if (!u.harmony_parked) return;
    log_info("Harmony is installed too: its file waits as version.dll.harmony");
    std::error_code ec;
    if (benchmark_start() || std::filesystem::exists(other_loader_seen_file(), ec)) return;
    u.other_loader_unrecorded = true;
    u.start.push_back({other_loader_notice(), 0, false});
}

// Each frame: once the player closed the notice, it does not come back.
void settle_other_loader() {
    Ui& u = ui();
    if (!u.other_loader_unrecorded) return;
    for (const ShownNotice& n : u.start) {
        if (n.notice.id != "other-loader" || !n.closed) continue;
        u.other_loader_unrecorded = false;
        std::ofstream out(other_loader_seen_file(), std::ios::binary | std::ios::trunc);
        out << "harmony\n";
        out.flush();
        if (!out) log_warning("cannot write other-loader-seen.txt; the notice about Harmony may show again at the next start");
    }
}

bool notice_alive(const ShownNotice& n);

}  // namespace

void whats_new_at_load() {
    Shared& s = shared();
    if (s.data_dir.empty() || benchmark_start()) return;
    std::error_code ec;
    const std::filesystem::path records = s.data_dir.parent_path() / "anvil";
    const bool earlier_start =
        anvil::ui::has_earlier_start(read_small_file(records / "start-journal.txt"),
                                     std::filesystem::exists(records / "last-start.txt", ec));
    ui().whats_new_earlier_start = earlier_start;
    const std::filesystem::path file = seen_file();
    if (earlier_start || file.empty() || std::filesystem::exists(file, ec) || ec) return;
    const std::string running = running_version();
    if (!running.empty()) write_seen(anvil::ui::seen_now(std::nullopt, running, {}));
}

namespace {

// Once, at the first frame drawn after the notes were read (ImGui and its fonts
// exist then): the lines a font lacks fall back to English, in the panel's tab
// and in the notice.
void check_notes_fonts() {
    Ui& u = ui();
    if (u.notes_fonts_checked || !u.start_built) return;
    u.notes_fonts_checked = true;
    bool changed = english_where_font_lacks(u.anvil_notes, "anvil-overlay");
    for (anvil::ui::InstalledPlugin& plugin : u.installed) changed = english_where_font_lacks(plugin.releases, plugin.id) || changed;
    if (!changed || u.whats_new.empty()) return;
    u.whats_new = anvil::ui::whats_new(u.whats_new_seen, u.whats_new_earlier_start, running_version(), u.anvil_notes,
                                       u.installed);
    for (ShownNotice& n : u.start) {
        if (n.notice.id == "whats-new") n.notice = whats_new_notice(u.whats_new);
    }
}

// Each frame, drawn or not: Esc closes the notice, and once it is gone (closed,
// its time ran out, notifications are off) the record is written, so it does
// not come back for these versions.
void settle_whats_new() {
    Shared& s = shared();
    Ui& u = ui();
    bool shown = false;
    for (ShownNotice& n : u.start) {
        if (n.notice.id != "whats-new") continue;
        if (s.close_whats_new.exchange(false)) n.closed = true;
        if (notice_alive(n)) {
            shown = true;
        } else if (u.whats_new_record) {
            write_seen(*u.whats_new_record);
            u.whats_new_record.reset();
        }
    }
    s.whats_new_shown.store(shown && s.visible.load());
}

// The panel's What's new tab: Anvil's releases, newest first, the running one
// on top, then the plugins that changed at this start and the others with
// notes for the version they run. A tag marks what changed at this start.
std::vector<anvil::ui::WhatsNewSection> whats_new_sections() {
    constexpr size_t kAnvilReleases = 5;
    const Ui& u = ui();
    std::vector<anvil::ui::WhatsNewSection> out;
    const std::string running = running_version();
    const std::optional<anvil::Version> run = anvil::Version::parse(running);
    const std::optional<anvil::Version> from = anvil::Version::parse(u.whats_new.anvil_from);
    const bool anvil_changed = !u.whats_new.anvil_to.empty();
    bool running_listed = false;
    for (const anvil::ui::ReleaseNotes& release : u.anvil_notes) {
        const std::optional<anvil::Version> v = anvil::Version::parse(release.version);
        if (!v || (run && *run < *v)) continue;
        if (out.size() == kAnvilReleases) break;
        running_listed = running_listed || (run && *v == *run);
        const bool now = anvil_changed && run && (from ? *from < *v : *v == *run);
        out.push_back({trf("Anvil {0}", {release.version}), release.notes, {}, now});
    }
    if (!running_listed && !running.empty()) {
        out.insert(out.begin(),
                   anvil::ui::WhatsNewSection{trf("Anvil {0}", {running}), {}, tr("No notes for this version."), anvil_changed});
        if (out.size() > kAnvilReleases) out.pop_back();
    }
    for (const anvil::ui::PluginChange& p : u.whats_new.plugins) {
        out.push_back({(p.name.empty() ? p.id : p.name) + " " + p.from + " \xE2\x86\x92 " + p.to, p.notes,
                       tr("No notes for this version."), true});
    }
    for (const anvil::ui::InstalledPlugin& p : u.installed) {
        const bool changed = std::any_of(u.whats_new.plugins.begin(), u.whats_new.plugins.end(),
                                         [&](const anvil::ui::PluginChange& c) { return c.id == p.id; });
        if (changed) continue;
        std::vector<std::string> notes = anvil::ui::notes_between(p.releases, "", p.version);
        if (!notes.empty()) out.push_back({(p.name.empty() ? p.id : p.name) + " " + p.version, std::move(notes), {}, false});
    }
    return out;
}

void draw_whats_new_tab() {
    if (ImGui::BeginChild("whats-new", ImVec2(0, 0))) {
        anvil::ui::draw_whats_new(whats_new_sections(), tr("New"), tr("No notes for this version."));
    }
    ImGui::EndChild();
}

// Opens `url` in the browser, on a thread of its own: ShellExecute wants COM
// and may take a while. Callers check what they open.
void open_in_browser(const std::string& url) {
    const int chars = MultiByteToWideChar(CP_UTF8, 0, url.c_str(), -1, nullptr, 0);
    if (chars <= 0) return;
    std::wstring wide(static_cast<size_t>(chars), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, url.c_str(), -1, wide.data(), chars);
    try {
        std::thread([wide] {
            const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
            ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            if (SUCCEEDED(com)) CoUninitialize();
        }).detach();
    } catch (const std::exception&) {
    }
}

// Opens a release page of Anvil (the release notice).
void open_link(const std::string& url) {
    if (url.starts_with(std::string(anvil::net::kReleasesUrl) + "/")) open_in_browser(url);
}

// Opens a link of the origin card: the repository or the commit a plugin names (https:// only).
void open_repository(const std::string& url) {
    if (!url.empty() && url == anvil::ui::repository_link(url)) open_in_browser(url);
}

// ---- Approve from the team's list (ADR 0016 points 17-23, design §15) -----------------

const AnvilGameService* restart_service();  // the restart of anvil-game (ADR 0012), below

// What the request's thread hands to the frame.
struct ListFetch {
    std::mutex mutex;
    anvil::ui::TeamListFetch fetch;
    std::atomic<bool> done{false};
};
ListFetch& list_fetch() {
    static ListFetch f;
    return f;
}

// No request in a safe-mode start or a benchmark one (design §19); the log says so.
bool list_request_allowed(bool turn_on) {
    const char* why = shared().control.status().safe_mode != 0 ? "safe mode" : benchmark_start() ? "benchmark start" : nullptr;
    if (why == nullptr) return true;
    log_info((std::string("team's list: not requested") + (turn_on ? " on turning it on" : "") + " (" + why +
              "); it approves nothing in this start")
                 .c_str());
    return false;
}

void take_list_result(anvil::ui::TeamListFetch fetch);

// One GET, no retries; the game's threads never wait for the network. This is
// the overlay's transport of the shared request (src/ui/team_list.hpp).
void start_list_fetch(bool turn_on) {
    Ui& u = ui();
    using anvil::ui::TeamListConsent;
    if (!u.list_requests.begin(turn_on ? TeamListConsent::TurnOn : TeamListConsent::OptIn)) return;
    const std::string version = running_version();
    std::wstring agent = L"anvil-overlay/";
    for (const char c : version) agent += static_cast<wchar_t>(static_cast<unsigned char>(c));
    try {
        std::thread([agent] {
            anvil::ui::TeamListFetch fetch;
            // A thread of its own: an exception that left it would end the game.
            try {
                // winhttp.dll is delay-loaded: only from System32, and only here.
                if (LoadLibraryExW(L"winhttp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) == nullptr) {
                    fetch.english_error = "winhttp.dll cannot be loaded (error " + std::to_string(GetLastError()) + ")";
                    fetch.error = fetch.english_error;
                } else {
                    const std::wstring path = anvil::trusted::catalog_fetch_path(anvil::trusted::CatalogFile::Trusted);
                    fetch.body = anvil::net::https_get(anvil::ui::kTeamListHost, path.c_str(), nullptr,
                                                       anvil::ui::kMaxTeamListBytes, anvil::net::small_request_timeouts(), "GitHub",
                                                       agent, fetch.error, &fetch.english_error);
                }
            } catch (...) {
                try {
                    fetch.body.reset();
                    fetch.error = fetch.english_error = "the request failed";
                } catch (...) {
                }
            }
            try {
                ListFetch& f = list_fetch();
                std::lock_guard lock(f.mutex);
                f.fetch = std::move(fetch);
            } catch (...) {
            }
            list_fetch().done.store(true, std::memory_order_release);
            shared().mark_dirty();
        }).detach();
    } catch (const std::exception&) {
        // No thread: the request ends as one that brought no list.
        anvil::ui::TeamListFetch none;
        none.error = none.english_error = "cannot start the thread of the request";
        take_list_result(std::move(none));
    }
}

// Approves what the list lists: the core checks the plugin (list_may_approve,
// again when approving) and logs each approval; the hash is the overlay's to
// check against the list it fetched (anvil_control.h).
void approve_listed(const anvil::trusted::List& list) {
    Ui& u = ui();
    const ControlClient& control = shared().control;
    if (!control.trusted_list()) return;  // turned off while the request was out
    for (const ModRow& m : control.mod_plugins()) {
        if (!m.list_may_approve || m.hash.empty()) continue;
        if (list.blocked_hash(m.hash) != nullptr || !list.listed(m.hash) || list.withdrawn(m.hash) != nullptr) continue;
        const std::string error = control.approve_mod_plugin_by_list(m);
        if (!error.empty()) {
            log_warning(("the team's list cannot approve " + m.id + " " + m.version + ": " + error).c_str());
            continue;
        }
        u.list_approved.push_back(m.id);
        u.list_approved_names.push_back((m.name.empty() ? m.id : m.name) + " " + m.version);
        if (u.offer_id == m.id) u.offer_id.clear();
    }
}

anvil::ui::LocalTime local_now() {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    return {t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute};
}

// trust.toml's holds from the copy of the team's list that may hold (ADR 0016
// A2, A5), once per copy: the built-in one when the game is ready, then one a
// fetch verified (ADR 0021). The game is the file's writer while it runs, so
// the core writes them. A plugin that runs now and that a new hold stops at
// the next start gets a notice (A3).
void write_holds() {
    Ui& u = ui();
    const ControlClient& control = shared().control;
    const std::shared_ptr<const anvil::trusted::List> list = anvil::trusted::run_copies().holding();
    if (!list || list == u.holds_from) return;
    u.holds_from = list;
    bool changed = false;
    const std::string error = control.update_holds(anvil::trusted::hash_marks(*list), changed);
    if (!error.empty()) {
        log_warning(("team's list: no hold was written: " + error).c_str());
        return;
    }
    if (!changed) return;
    u.model_stale = true;
    std::vector<HeldPlugin> stopped;
    for (const PluginRow& p : control.plugins()) {
        if (p.state != "loaded" || u.held_next_told.contains(p.id)) continue;
        const std::optional<NextStartRow> next = control.next_start(p.id);
        if (!next || next->why != "held") continue;
        stopped.push_back({p.id, p.name, p.version, true});
        u.held_next_told.insert(p.id);
    }
    for (Notice& n : held_notices(stopped, restart_service() != nullptr)) u.start.push_back({std::move(n), 0, false});
    shared().mark_dirty();
}

// The request's answer: offered to the copies under its consent, one anvil.log
// line, and the approvals of the list this run fetched under the opt-in
// (ADR 0016 point 18).
void take_list_result(anvil::ui::TeamListFetch fetch) {
    Ui& u = ui();
    // This game folder's floor for the signature check (ADR 0021 point 4).
    const std::filesystem::path anvil_dir = shared().data_dir.parent_path().parent_path();
    const anvil::ui::TeamListTaken taken = u.list_requests.finish(fetch, anvil::trusted::run_copies(), local_now(),
                                                                  anvil::trusted::read_catalog_seen(anvil_dir).trusted);
    (taken.level == ANVIL_LOG_WARNING ? log_warning : log_info)(taken.log.c_str());
    // The game is catalog-seen.toml's writer while it runs (ADR 0013); the core records it.
    if (taken.sequence > 0) {
        const std::string unrecorded = shared().control.record_catalog_seen("trusted.json", taken.sequence);
        if (!unrecorded.empty()) log_warning(("team's list: its sequence is not recorded: " + unrecorded).c_str());
    }
    if (taken.approved_nothing) log_info(anvil::ui::kTeamListApprovedNothing);
    write_holds();  // a copy that verified may hold now
    u.model_stale = true;
    const std::shared_ptr<const anvil::trusted::List> list = anvil::trusted::run_copies().approving();
    if (list == nullptr) return;
    approve_listed(*list);
    refresh(true);
}

void take_list_result() {
    ListFetch& f = list_fetch();
    anvil::ui::TeamListFetch fetch;
    {
        std::lock_guard lock(f.mutex);
        fetch = std::move(f.fetch);
        f.fetch = {};
    }
    take_list_result(std::move(fetch));
}

// The From mods line naming the copy of the list in use (ADR 0016 point 30).
anvil::ui::ListOptIn list_copy_line(anvil::ui::ListOptIn o) {
    const anvil::ui::TeamListLine line = anvil::ui::team_list_line(ui().list_requests.state, local_now(), running_version());
    o.copy_line = line.text;
    o.copy_warning = line.warning;
    return o;
}

// The switch on the From mods page: anvil.toml through anvil.control (the game
// is its writer while it runs); turning it on requests the list and approves.
void turn_list_opt_in(bool on) {
    Ui& u = ui();
    const std::string error = shared().control.set_trusted_list(on);
    if (!error.empty()) {
        say(trf("Approve from the team's list was not changed: {0}", {error}), true);
    } else if (on) {
        u.offer_id.clear();
        if (list_request_allowed(true)) start_list_fetch(true);
    }
    u.model_stale = true;
}

// The waiting updates whose files the opt-in's list does not list yet ("isn't on the team's list yet").
std::vector<std::string> unlisted_updates(const std::vector<ModRow>& mods) {
    std::vector<std::string> ids;
    const std::shared_ptr<const anvil::trusted::List> list = anvil::trusted::run_copies().approving();
    if (!list || !shared().control.trusted_list()) return ids;
    for (const ModRow& m : mods) {
        if (m.waiting() && m.state == "update-pending" && !m.hash.empty() && !list->listed(m.hash) &&
            list->blocked_hash(m.hash) == nullptr) {
            ids.push_back(m.id);
        }
    }
    return ids;
}

// The start's notices, from when the game is ready: what the start knows at
// once (a crash, safe mode, plugins not loaded), then the plugins that need a
// look. With the opt-in on, the list is requested now and only the latter wait
// for its answer (ADR 0016 point 26): a plugin it approves never shows as
// waiting, and nothing else waits for GitHub.
void build_start_notices() {
    Ui& u = ui();
    const ControlClient& control = shared().control;
    const AnvilControlStatus status = control.status();
    if (!status.loading_done) {
        shared().mark_dirty();  // retry with the next frame
        return;
    }
    write_holds();
    if (!u.list_planned) {
        u.list_planned = true;
        if (control.trusted_list() && list_request_allowed(false)) start_list_fetch(false);
    }
    if (!u.start_built) {
        StartFacts facts;
        facts.safe_mode = status.safe_mode != 0;
        facts.unfinished_starts = status.unfinished_starts;
        facts.plugins = control.plugins();
        if (facts.safe_mode) facts.kept_version = kept_version();
        load_crash();
        facts.crash = u.crash;
        u.waiting_for_build = plugins_waiting_for_build(facts.plugins);
        const size_t before = u.start.size();
        for (Notice& n : known_notices(facts)) u.start.push_back({std::move(n), 0, false});
        build_whats_new();
        find_other_loader();
        u.start_built = true;
        if (u.start.size() > before) {
            const std::string text = std::to_string(u.start.size() - before) + " notice(s) at the start";
            log_info(text.c_str());
        }
        plan_updates();
        take_updater_status();
    }
    if (u.list_requests.busy()) return;  // the answer marks the frame dirty
    // The team's list's warnings need the model, and a local plugin's folder hash
    // its thread: the notice waits for both (a few files' hashes, once per start).
    refresh(false);
    if (!u.model || !local_hashes_ready()) {
        shared().mark_dirty();
        return;
    }
    if (u.lists.local_hashes.size() != u.hashing.size()) refresh(true);
    StartFacts facts;
    facts.list_warnings = list_warnings(*u.model);
    // anvil.log: one line per affected plugin at each start (design §15).
    for (const ListWarning& w : facts.list_warnings) {
        const std::string line = list_warning_log_line(w);
        if (w.kept) {
            log_info(line.c_str());
        } else {
            log_warning(line.c_str());
        }
    }
    facts.mod_plugins = control.mod_plugins();
    facts.list_approved = u.list_approved_names;
    facts.list_failed = !u.list_requests.optin_error.empty() && control.trusted_list();
    facts.unlisted_updates = unlisted_updates(facts.mod_plugins);
    facts.can_restart = restart_service() != nullptr;
    const size_t before = u.start.size();
    for (Notice& n : look_notices(facts)) u.start.push_back({std::move(n), 0, false});
    u.look_built = true;
    if (u.start.size() > before) {
        const std::string text = std::to_string(u.start.size() - before) + " notice(s) of plugins that need a look";
        log_info(text.c_str());
    }
}

void build_session_notices() {
    const AnvilControlStatus status = shared().control.status();
    SessionFacts facts;
    facts.session = status.session != 0;
    facts.ironman = status.ironman != 0;
    facts.multiplayer = status.multiplayer != 0;
    facts.gameplay_active = status.gameplay_active;
    facts.gameplay_hash = status.gameplay_hash;
    // Who acts: the loaded gameplay plugins and modules the session did not
    // suspend (in ironman, the ones the player allowed).
    for (const PluginRow& p : shared().control.plugins()) {
        if (p.state != "loaded") continue;
        if (p.gameplay && !p.suspended) facts.acting.push_back(p.id);
        for (const ModuleRow& m : p.modules) {
            if (m.gameplay && m.enabled && !m.suspended) facts.acting.push_back(m.key);
        }
    }
    ui().session = session_notices(facts);
    ui().session_closed.assign(ui().session.size(), false);  // a new session shows them again
}

bool session_notice_shown(size_t index) {
    const Ui& u = ui();
    return index < u.session.size() && !(index < u.session_closed.size() && u.session_closed[index]);
}

// The notification time counts the time the player could see the notice
// (seen_ms), not the clock: a notice shown before a save loads or while the
// game is in the background is still there afterwards.
bool notice_alive(const ShownNotice& n) {
    if (n.closed) return false;
    // The security part of the team's list's notice shows when notifications are off.
    if (n.notice.without_notifications) return !shared().notifications.load();
    if (n.notice.always) return true;  // a held plugin (ADR 0016 A3), until closed
    if (!shared().notifications.load()) return false;
    if (n.notice.until_closed) return true;
    const int64_t seconds = shared().notification_seconds.load();
    return seconds <= 0 || n.seen < static_cast<ULONGLONG>(seconds) * 1000;
}

// The notices or the panel need a frame.
bool content_visible() {
    const Shared& s = shared();
    const Ui& u = ui();
    bool any = s.panel_open.load() || s.recording_key.load() || s.panels.any_shown();
    for (size_t i = 0; i < u.session.size(); ++i) any = any || session_notice_shown(i);
    for (const ShownNotice& n : u.start) any = any || notice_alive(n);
    return any;
}

// The main menu or the in-game menu is up (anvil-game's last events) and the badge is on.
bool badge_wanted() {
    const Shared& s = shared();
    return s.game != nullptr && s.menu_badge.load() &&
           (s.main_menu.load(std::memory_order_acquire) || s.in_game_menu.load(std::memory_order_acquire));
}

// Which menu the badge is drawn over now, as of this frame: anvil-game answers
// 0 inside a frame drawn from a save load or a game update.
MenuKind badge_menu_now() {
    const Shared& s = shared();
    if (!badge_wanted()) return MenuKind::None;
    if (s.game->main_menu() != 0) return MenuKind::Main;
    if (s.reports_in_game_menu && s.game->in_game_menu() != 0) return MenuKind::InGame;
    return MenuKind::None;
}

void update_visible() {
    Shared& s = shared();
    const bool any = content_visible() || badge_wanted();
    s.visible.store(any, std::memory_order_release);
    if (!any) {
        s.want_mouse.store(false);
        s.want_keyboard.store(false);
        s.want_text.store(false);
    }
}

// ---- ImGui set-up ------------------------------------------------------------------

void set_clipboard(ImGuiContext*, const char* text) { copy_to_clipboard(text != nullptr ? text : ""); }
const char* get_clipboard(ImGuiContext*) { return ui().paste.c_str(); }

void build_fonts(double font_scale, anvil::i18n::Language language) {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    anvil::ui::g_title_font = nullptr;
    const auto started = std::chrono::steady_clock::now();
    wchar_t windows[MAX_PATH] = {};
    GetWindowsDirectoryW(windows, MAX_PATH);
    const std::filesystem::path folder = std::filesystem::path(windows) / L"Fonts";
    // Chinese, Japanese and Korean: the language's font, merged into each Latin
    // one (i18n/cjk_font.hpp). ImGui rasterizes a glyph when a text first needs it.
    const anvil::i18n::FontData cjk = anvil::i18n::cjk_font(language);
    const float scale = static_cast<float>(font_scale);
    // The type scale (docs/ui-forge-2.md §4): body 19 px, as in the Manager.
    float size = static_cast<float>(anvil::ui::kBodyPx * font_scale);
    anvil::ui::add_text_font(*io.Fonts, folder, size, scale, cjk);
    anvil::ui::g_body_size = size;
    // Titles, headings and names: Segoe UI Semibold at the body's size, drawn at
    // each size of the scale (forge_widgets.hpp), as in the Manager.
    anvil::ui::g_title_font = anvil::ui::add_font(*io.Fonts, folder / L"seguisb.ttf", size, scale, cjk);
    const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    char line[160];
    std::snprintf(line, sizeof(line), "fonts for %s at scale %.2f loaded in %.1f ms", anvil::i18n::language_code(language),
                  font_scale, ms);
    log_info(line);
    ui().system_fonts = false;
}

// A font file of Windows, mapped once for the process. ImGui reads it through
// the view, so it costs address space and the pages its glyphs touch.
struct MappedFont {
    const wchar_t* file = nullptr;
    void* view = nullptr;
    int size = 0;
    bool opened = false;
};

MappedFont g_system_fonts[] = {{L"msyh.ttc"}, {L"msjh.ttc"}, {L"YuGothR.ttc"}, {L"malgun.ttf"}};
enum SystemFont { kYaHei, kJhengHei, kYuGothic, kMalgun };

void map_font(MappedFont& font) {
    if (font.opened) return;
    font.opened = true;
    wchar_t windows[MAX_PATH] = {};
    if (GetWindowsDirectoryW(windows, MAX_PATH) == 0) return;
    const std::wstring path = std::wstring(windows) + L"\\Fonts\\" + font.file;
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart < INT_MAX) {
        if (const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr)) {
            font.view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
            if (font.view != nullptr) font.size = static_cast<int>(size.QuadPart);
            CloseHandle(mapping);
        }
    }
    CloseHandle(file);
}

// Text in Chinese, Japanese or Korean past what Anvil's own subset has (a
// panel's, or any text from anvil.control: a translation, a mod's name in a
// warning or a notice): the fonts of Windows, the player's language's first, so that a shared
// ideograph takes that language's form. Between frames only.
void merge_system_fonts() {
    Ui& u = ui();
    if (u.system_fonts || !(shared().panels.wants_cjk() || ControlClient::cjk_text())) return;
    u.system_fonts = true;
    SystemFont order[] = {kYaHei, kJhengHei, kYuGothic, kMalgun};
    switch (anvil::i18n::language()) {
    case anvil::i18n::Language::TraditionalChinese: std::swap(order[0], order[1]); break;
    case anvil::i18n::Language::Japanese: std::swap(order[0], order[2]); break;
    case anvil::i18n::Language::Korean: std::swap(order[0], order[3]); break;
    default: break;
    }
    int merged = 0;
    // Into the text's font and the names' (Semibold), each that build_fonts added.
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    const std::vector<ImFont*> targets(atlas->Fonts.begin(), atlas->Fonts.end());
    for (const SystemFont which : order) {
        MappedFont& font = g_system_fonts[which];
        map_font(font);
        if (font.view == nullptr) continue;
        for (ImFont* target : targets) {
            ImFontConfig config;
            config.MergeMode = true;
            config.DstFont = target;
            config.FontDataOwnedByAtlas = false;  // the mapped view
            config.OversampleH = 1;
            config.PixelSnapH = true;
            atlas->AddFontFromMemoryTTF(font.view, font.size, 0.0f, &config);
        }
        ++merged;
    }
    char line[96];
    std::snprintf(line, sizeof(line), "plugins' CJK text: %d of %zu system fonts merged", merged, std::size(order));
    if (merged == static_cast<int>(std::size(order))) {
        log_info(line);
    } else {
        log_warning(line);
    }
}

bool ensure_imgui(IDirect3DDevice9* device) {
    Shared& s = shared();
    Ui& u = ui();
    const HWND window = s.window.load();
    if (ImGui::GetCurrentContext() == nullptr) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;  // nothing written next to the game
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;  // the game keeps its cursor
        ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
        platform.Platform_SetClipboardTextFn = set_clipboard;
        platform.Platform_GetClipboardTextFn = get_clipboard;
        platform.Platform_SetImeDataFn = nullptr;  // IME calls could block on the window's thread
        platform.Platform_OpenInShellFn = nullptr;
        anvil::ui::use_anvil_style();
        u.base_style = ImGui::GetStyle();
        log_info("ImGui " IMGUI_VERSION " started");
    }
    if (u.win32_window != window) {
        if (u.win32_window != nullptr) ImGui_ImplWin32_Shutdown();
        u.win32_window = nullptr;
        if (window == nullptr || !ImGui_ImplWin32_Init(window)) return false;
        u.win32_window = window;
    }
    const double wanted = s.scale.load();
    const anvil::i18n::Language language = anvil::i18n::language();
    if (u.font_scale != wanted || u.font_language != language) {
        if (u.dx9_device != nullptr) ImGui_ImplDX9_InvalidateDeviceObjects();
        build_fonts(wanted, language);
        ImGui::GetStyle() = u.base_style;
        ImGui::GetStyle().ScaleAllSizes(static_cast<float>(wanted));
        u.font_scale = wanted;
        u.font_language = language;
    }
    if (u.dx9_device != device) {
        if (u.dx9_device != nullptr) ImGui_ImplDX9_Shutdown();
        u.dx9_device = nullptr;
        if (!ImGui_ImplDX9_Init(device)) return false;
        u.dx9_device = device;
    }
    return true;
}

// EndScene may run for other render targets too; the overlay draws on the
// back buffer only.
bool targets_back_buffer(IDirect3DDevice9* device) {
    IDirect3DSurface9* target = nullptr;
    IDirect3DSurface9* back = nullptr;
    bool same = false;
    if (SUCCEEDED(device->GetRenderTarget(0, &target)) &&
        SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back))) {
        same = target == back;
    }
    if (target != nullptr) target->Release();
    if (back != nullptr) back->Release();
    return same;
}

// ---- the windows of plugins -----------------------------------------------------------

struct PanelClick {
    const AnvilPanel* panel;
    uint64_t id;
};

// On the main thread after an outer frame: a click comes from EndScene, and
// frames are also drawn inside the game's update.
void run_click(void* context) {
    const std::unique_ptr<PanelClick> click(static_cast<PanelClick*>(context));
    shared().panels.deliver(click->panel, click->id);
}

void queue_click(const AnvilPanel& panel, uint64_t id) {
    const AnvilGameService* game = shared().game_work;
    if (game == nullptr) return;
    auto click = std::make_unique<PanelClick>(PanelClick{&panel, id});
    if (game->run_on_main_thread(run_click, click.get()) == ANVIL_OK) click.release();
}

// A run of labelled values lines up in one table: rows [from, end) of the same
// indent. Returns `end`.
size_t draw_values(const std::vector<AnvilPanel::Row>& rows, size_t from) {
    size_t end = from;
    while (end < rows.size() && rows[end].kind == ANVIL_PANEL_TEXT && rows[end].has_value &&
           rows[end].indent == rows[from].indent) {
        ++end;
    }
    if (ImGui::BeginTable("values", 2, ImGuiTableFlags_SizingFixedFit)) {
        for (size_t i = from; i < end; ++i) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(rows[i].label.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(rows[i].value.c_str());
        }
        ImGui::EndTable();
    }
    return end;
}

// A run of column rows is one table (ANVIL_PANEL_COLUMNS): rows [from, end) of
// the same indent, as many columns as its widest row. A header row has the
// table's header background and weak text. Returns `end`.
size_t draw_columns(const std::vector<AnvilPanel::Row>& rows, size_t from) {
    size_t end = from;
    size_t columns = 1;
    while (end < rows.size() && rows[end].kind == ANVIL_PANEL_COLUMNS && rows[end].indent == rows[from].indent) {
        columns = std::max(columns, rows[end].cells.size() + 1);
        ++end;
    }
    if (ImGui::BeginTable("columns", static_cast<int>(columns), ImGuiTableFlags_SizingFixedFit)) {
        for (size_t i = from; i < end; ++i) {
            const AnvilPanel::Row& row = rows[i];
            // A plain row with the header's background: ImGui fits a column to
            // a Headers row's text only when it comes from TableHeader(), so
            // with that flag a header wider than its column's values was cut.
            ImGui::TableNextRow();
            if (row.state) {
                ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ImGui::GetColorU32(ImGuiCol_TableHeaderBg));
                ImGui::PushStyleColor(ImGuiCol_Text, anvil::ui::kTextWeak);
            }
            for (size_t c = 0; c < columns; ++c) {
                ImGui::TableNextColumn();
                if (c == 0) {
                    ImGui::TextUnformatted(row.label.c_str());
                } else if (c - 1 < row.cells.size()) {
                    ImGui::TextUnformatted(row.cells[c - 1].c_str());
                }
            }
            if (row.state) ImGui::PopStyleColor();
        }
        ImGui::EndTable();
    }
    return end;
}

void draw_plugin_panel(AnvilPanel& panel, ULONGLONG now) {
    const float s = scale();
    // Side by side first: a window's size is not known before it is drawn.
    const float index = static_cast<float>(panel.index % 4);
    const float line = static_cast<float>(panel.index / 4);
    ImGui::SetNextWindowPos(ImVec2((48.0f + 330.0f * index + 28.0f * line) * s, (220.0f + 28.0f * line) * s), ImGuiCond_FirstUseEver);
    bool open = true;
    const std::string name = panel.title + "###anvil-panel-" + std::to_string(panel.index);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
    // As wide as its title, also before it has rows.
    const float title_width = ImGui::CalcTextSize(panel.title.c_str()).x + ImGui::GetFontSize() * 3.0f;
    ImGui::SetNextWindowSizeConstraints(ImVec2(title_width, 0.0f), ImVec2(FLT_MAX, ImGui::GetIO().DisplaySize.y * 0.8f));
    if (ImGui::Begin(name.c_str(), &open, flags)) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 40.0f);
        const auto& rows = panel.rows;
        const float step = ImGui::GetStyle().IndentSpacing;
        for (size_t i = 0; i < rows.size(); ++i) {
            const AnvilPanel::Row& row = rows[i];
            ImGui::PushID(static_cast<int>(i));
            const float indent = static_cast<float>(row.indent) * step;
            if (indent > 0.0f) ImGui::Indent(indent);
            if (row.kind == ANVIL_PANEL_SEPARATOR) {
                ImGui::Separator();
            } else if (row.kind == ANVIL_PANEL_BUTTON) {
                if (ImGui::Button(row.label.c_str())) queue_click(panel, row.id);
            } else if (row.kind == ANVIL_PANEL_SWATCH) {
                // A square of the colour, as tall as the text, then the label.
                const ImVec4 color(static_cast<float>((row.color >> 16) & 0xFF) / 255.0f,
                                   static_cast<float>((row.color >> 8) & 0xFF) / 255.0f,
                                   static_cast<float>(row.color & 0xFF) / 255.0f, 1.0f);
                const float side = ImGui::GetTextLineHeight();
                ImGui::ColorButton("##swatch", color,
                                   ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker |
                                       ImGuiColorEditFlags_NoDragDrop | ImGuiColorEditFlags_NoBorder,
                                   ImVec2(side, side));
                ImGui::SameLine();
                ImGui::TextUnformatted(row.label.c_str());
                if (row.has_value) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", row.value.c_str());
                }
            } else if (row.kind == ANVIL_PANEL_HEADING) {
                // The fold is the plugin's: the arrow shows its state, a click
                // flips it and tells the plugin, which sends the rows under it.
                ImGui::SetNextItemOpen(row.state, ImGuiCond_Always);
                const bool opened = ImGui::TreeNodeEx("heading", ImGuiTreeNodeFlags_NoTreePushOnOpen, "%s", row.label.c_str());
                if (row.has_value) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", row.value.c_str());
                }
                if (opened != row.state) shared().panels.flip_locked(panel, i);
            } else if (row.kind == ANVIL_PANEL_CHECKBOX) {
                bool ticked = row.state;
                if (anvil::ui::checkbox(row.label.c_str(), &ticked)) shared().panels.flip_locked(panel, i);
            } else if (row.kind == ANVIL_PANEL_COLUMNS) {
                i = draw_columns(rows, i) - 1;
            } else if (!row.has_value) {
                ImGui::TextUnformatted(row.label.c_str());
            } else {
                i = draw_values(rows, i) - 1;
            }
            if (indent > 0.0f) ImGui::Unindent(indent);
            ImGui::PopID();
        }
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
    if (!open) {
        shared().panels.set_shown_locked(panel, false);
    } else {
        shared().panels.drew_locked(panel, now);
    }
}

void draw_plugin_panels(ULONGLONG now) {
    shared().panels.each([now](AnvilPanel& panel) {
        if (panel.shown) draw_plugin_panel(panel, now);
    });
}

// On the status line, after "Panels:": a plugin's window can be shown again
// after it was closed. Each switch takes the next line when this one is full.
void draw_panel_switches() {
    ImGui::SameLine(0, ImGui::GetStyle().ItemSpacing.x * 3);
    ImGui::TextDisabled("%s", tr("Panels:"));
    shared().panels.each([](AnvilPanel& panel) {
        ImGui::SameLine();
        const float width = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(panel.title.c_str()).x;
        if (ImGui::GetContentRegionAvail().x < width) ImGui::NewLine();
        bool shown = panel.shown;
        ImGui::PushID(static_cast<int>(panel.index));
        if (anvil::ui::checkbox(panel.title.c_str(), &shown)) shared().panels.set_shown_locked(panel, shown);
        ImGui::PopID();
    });
}

// ---- notices -------------------------------------------------------------------------

void run_action(const Notice& notice, const NoticeAction& action) {
    Shared& s = shared();
    switch (action.type) {
    case NoticeAction::Type::DisablePlugin: disable_plugin(action.plugin); return;
    case NoticeAction::Type::OpenLink:
        open_link(action.url);
        if (notice.id == "release") dismiss_release_notice();
        if (notice.id == "whats-new") shared().close_whats_new.store(true);
        return;
    case NoticeAction::Type::CopyLink: copy_to_clipboard(action.url); return;
    case NoticeAction::Type::Close:
        for (ShownNotice& shown : ui().start) {
            if (shown.notice.id == notice.id) shown.closed = true;
        }
        if (notice.id == "update") ui().update_offer_closed = true;
        return;
    case NoticeAction::Type::UpdatesAuto: answer_updates(UpdatesOption::Auto); return;
    case NoticeAction::Type::UpdatesNotify: answer_updates(UpdatesOption::Notify); return;
    case NoticeAction::Type::UpdatesOff: answer_updates(UpdatesOption::Off); return;
    case NoticeAction::Type::UpdateNow:
        if (const AnvilUpdateService* service = updater()) updater_call(service->update_now, "Update now");
        return;
    case NoticeAction::Type::UpdateCancel:
        if (const AnvilUpdateService* service = updater()) updater_call(service->cancel, "Cancel");
        return;
    case NoticeAction::Type::RollbackAsk:
    case NoticeAction::Type::RollbackBack:
        ui().rollback_confirming = action.type == NoticeAction::Type::RollbackAsk;
        take_updater_status();
        return;
    case NoticeAction::Type::RollbackRetry:
        ui().rollback_confirming = false;
        if (const AnvilUpdateService* service = updater()) {
            // The version is tried again: should it fail twice more, the loader names it again, and
            // that second rollback is told too (rollback-seen.txt holds only the version).
            if (service->retry_rolled_back != nullptr && service->retry_rolled_back() == ANVIL_OK) {
                std::error_code ec;
                if (!rollback_seen_file().empty()) std::filesystem::remove(rollback_seen_file(), ec);
            } else {
                log_warning("update: Try again was refused");
            }
        }
        return;
    case NoticeAction::Type::OpenManager: open_manager(); return;
    case NoticeAction::Type::StagePlugin:
        if (const AnvilUpdateService* service = updater();
            service != nullptr && service->size >= offsetof(AnvilUpdateService, stage_plugin) + sizeof(service->stage_plugin) &&
            service->stage_plugin != nullptr) {
            const AnvilResult result = service->stage_plugin(action.plugin.c_str());
            if (result != ANVIL_OK) {
                log_warning(("update: staging plugin " + action.plugin + " was refused (" + std::to_string(result) + ")").c_str());
            }
        }
        return;
    case NoticeAction::Type::Restart:
        // The panel's confirmation says what happens to a campaign (ADR 0012).
        for (ShownNotice& shown : ui().start) {
            if (shown.notice.id == notice.id) shown.closed = true;
        }
        ui().confirm_restart = true;
        ui().confirm_switch = false;
        break;
    case NoticeAction::Type::SwitchLoader:
        for (ShownNotice& shown : ui().start) {
            if (shown.notice.id == notice.id) shown.closed = true;
        }
        ui().confirm_switch = true;
        ui().confirm_restart = false;
        break;
    case NoticeAction::Type::OpenPanel: break;
    }
    s.panel_open.store(true);
    Ui& u = ui();
    const bool safe_start = notice.id == "safe-mode" || notice.id == "safe-start";
    u.requested_tab = notice.id == "crash" || notice.id == "rollback" || (safe_start && u.crash) ? Tab::Crash
                      : notice.id == "whats-new"                        ? Tab::WhatsNew
                                                                         : Tab::Plugins;
    // [All changes] is the player's answer: the notice has done its work.
    if (notice.id == "whats-new") s.close_whats_new.store(true);
    refresh(true);
    // Review opens the first plugin of its row.
    if (!action.plugin.empty()) u.plugins_tab.selected = action.plugin;
}

// A notice's close button (Forge 2 `.btn.ghost.sq`): a square as high as a
// button, no frame until hovered, a weak cross. True when clicked.
bool close_button(const char* id) {
    const float side = ImGui::GetFrameHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(side, side));
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (hovered) {
        draw->AddRectFilled(at, ImVec2(at.x + side, at.y + side),
                            ImGui::GetColorU32(ImGui::IsItemActive() ? anvil::ui::kFrameActive : anvil::ui::kFrameHovered),
                            anvil::ui::px(6));
    }
    const float icon = std::round(side * 0.6f);
    const float inset = std::round((side - icon) * 0.5f);
    anvil::ui::draw_icon(draw, ImVec2(at.x + inset, at.y + inset), icon, anvil::ui::Icon::Close,
                         ImGui::GetColorU32(hovered ? anvil::ui::kText : anvil::ui::kTextWeak));
    if (hovered) ImGui::SetTooltip("%s", tr("Close this notice"));
    return clicked;
}

// A notice that waits for the player: it stays until answered or closed, and
// its first step is the tonal button (Forge 2 §1, decision 3).
bool notice_decides(const Notice& notice) {
    // The offer of an update and the rollback's question have a step to take too.
    const bool step = !notice.actions.empty() && (notice.actions[0].type == NoticeAction::Type::UpdateNow ||
                                                  notice.actions[0].type == NoticeAction::Type::RollbackAsk ||
                                                  notice.actions[0].type == NoticeAction::Type::RollbackRetry ||
                                                  notice.actions[0].type == NoticeAction::Type::OpenManager);
    return notice.until_closed || notice.always || !notice.rows.empty() || step;
}

// What a notice says, in a notice's window (`toast`) or in its card in the
// Notices tab: the icon in its square, the title with the close button
// (`closed`, null when it cannot be closed here), the lines, the rows, the
// steps, and `footer` after them in the meta size ("Closes in 9 s. It stays in
// Notices.").
void draw_notice_body(const Notice& notice, bool* closed, const std::string& footer, bool toast) {
    const Tone tone = kind_tone(notice.kind);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    anvil::ui::draw_icon_square(draw, ImGui::GetCursorScreenPos(), tone);
    const float indent = anvil::ui::banner_indent();
    const float glyph = ImGui::GetTextLineHeight();
    ImGui::Indent(indent);
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    const float button = ImGui::GetFrameHeight();
    // The title stands in the middle of the icon's square, and wraps short of
    // the close button, in every language.
    const float top = ImGui::GetCursorPosY();
    ImGui::SetCursorPosY(top + std::max(0.0f, std::round((anvil::ui::icon_square_size() - glyph) * 0.5f)));
    anvil::ui::strong_wrapped(notice.title.c_str(), closed != nullptr ? right - button - ImGui::GetStyle().ItemSpacing.x : 0.0f);
    const float below_title = ImGui::GetCursorPosY();
    if (closed != nullptr) {
        ImGui::SetCursorPos(ImVec2(right - button, top + std::round((anvil::ui::icon_square_size() - button) * 0.5f)));
        if (close_button("close")) *closed = true;
        ImGui::SetCursorPosY(std::max(below_title, ImGui::GetCursorPosY()));
    }
    ImGui::PushStyleColor(ImGuiCol_Text, anvil::ui::kTextWeak);
    for (const std::string& line : notice.lines) anvil::ui::text_wrapped(line);
    ImGui::PopStyleColor();
    // A download's bar: the track in the line colour, the done part in the accent.
    if (notice.progress) {
        const float height = std::round(anvil::ui::px(6));
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float width = right - ImGui::GetCursorPosX();
        const float done = std::clamp(*notice.progress, 0.0f, 1.0f);
        ImGui::Dummy(ImVec2(width, height));
        draw->AddRectFilled(at, ImVec2(at.x + width, at.y + height), ImGui::GetColorU32(ImGuiCol_Separator), height * 0.5f);
        if (done > 0.0f) {
            draw->AddRectFilled(at, ImVec2(at.x + std::max(height, width * done), at.y + height),
                                ImGui::GetColorU32(anvil::ui::kEmber), height * 0.5f);
        }
    }
    // The rows of the plugins that need a look: icon, the count or names in
    // bold, weak words, and the row's button at the right.
    bool acted = false;
    for (size_t r = 0; r < notice.rows.size() && !acted; ++r) {
        const NoticeRow& row = notice.rows[r];
        ImGui::PushID(static_cast<int>(r));
        const bool info = row.icon == NoticeRow::Icon::Waits || row.icon == NoticeRow::Icon::Listed;
        const ImVec4 color = info ? anvil::ui::kInfo : row.bad ? anvil::ui::kBad : anvil::ui::kWarn;
        const anvil::ui::Icon icon = row.icon == NoticeRow::Icon::Harmful    ? anvil::ui::Icon::Harmful
                                     : row.icon == NoticeRow::Icon::Withdrawn ? anvil::ui::Icon::Withdrawn
                                     : row.icon == NoticeRow::Icon::Listed    ? anvil::ui::Icon::Listed
                                                                              : anvil::ui::Icon::Clock;
        const float button_w = row.action ? anvil::ui::button_width(row.action->label.c_str()) : 0.0f;
        const float text_right = right - (row.action ? button_w + ImGui::GetStyle().ItemSpacing.x : 0.0f);
        const float row_x = ImGui::GetCursorPosX();
        const float row_y = ImGui::GetCursorPosY();
        const float row_indent = row.icon == NoticeRow::Icon::None ? 0.0f : glyph + ImGui::GetStyle().ItemInnerSpacing.x * 2;
        if (row.icon != NoticeRow::Icon::None) {
            anvil::ui::draw_icon(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), glyph, icon, ImGui::GetColorU32(color));
        }
        ImGui::Indent(row_indent);
        anvil::ui::strong_wrapped(row.strong.c_str(), text_right);
        if (!row.weak.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            anvil::ui::text_wrapped_at(row.weak.c_str(), text_right);
            ImGui::PopStyleColor();
        }
        ImGui::Unindent(row_indent);
        if (row.action) {
            const float end_y = ImGui::GetCursorPosY();
            ImGui::SetCursorPos(ImVec2(text_right + ImGui::GetStyle().ItemSpacing.x, row_y));
            if (ImGui::Button(row.action->label.c_str())) {
                run_action(notice, *row.action);
                acted = true;
            }
            ImGui::SetCursorPos(ImVec2(row_x, std::max(end_y, ImGui::GetCursorPosY())));
        }
        ImGui::PopID();
    }
    for (const std::string& line : notice.weak_lines) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        anvil::ui::text_wrapped(line);
        ImGui::PopStyleColor();
    }
    // The steps: the first step of a decision tonal, the others plain, a
    // link to copy a text button, and Later quiet. In the Notices tab Later
    // has nothing left to close.
    bool first = true, tonal_drawn = false;
    const ImGuiStyle& style = ImGui::GetStyle();
    if (!acted && !notice.actions.empty()) ImGui::Dummy(ImVec2(0.0f, std::round(anvil::ui::px(2))));
    for (const NoticeAction& action : notice.actions) {
        if (acted) break;
        if (!toast && action.type == NoticeAction::Type::Close) continue;
        const char* label = action.label.c_str();
        const float width = action.type == NoticeAction::Type::CopyLink ? ImGui::CalcTextSize(label).x + style.FramePadding.x * 2
                                                                        : anvil::ui::button_width(label);
        if (!first) {
            ImGui::SameLine();
            if (ImGui::GetContentRegionAvail().x < width) ImGui::NewLine();
        }
        first = false;
        bool clicked = false;
        if (action.type == NoticeAction::Type::Close) {
            clicked = anvil::ui::ghost_button(label);
        } else if (action.type == NoticeAction::Type::CopyLink) {
            clicked = anvil::ui::text_button(label);
        } else if (!tonal_drawn && notice_decides(notice)) {
            tonal_drawn = true;
            clicked = anvil::ui::tonal_button(label);
        } else {
            clicked = ImGui::Button(label);
        }
        if (clicked) {
            run_action(notice, action);
            acted = true;  // the actions may have changed
        }
    }
    if (!footer.empty()) {
        anvil::ui::begin_meta();
        const float width = ImGui::CalcTextSize(footer.c_str()).x;
        if (!first) {
            ImGui::SameLine(0.0f, std::round(anvil::ui::px(10)));
            if (ImGui::GetContentRegionAvail().x < width) {
                ImGui::NewLine();
            } else {
                ImGui::AlignTextToFramePadding();
            }
        }
        ImGui::PushStyleColor(ImGuiCol_Text, anvil::ui::kTextWeak);
        anvil::ui::text_wrapped(footer);
        ImGui::PopStyleColor();
        anvil::ui::end_meta();
    }
    ImGui::Unindent(indent);
}

// One notice at the right of the screen, `y` below the top, as Forge 2's
// `.toast`: 400 px wide on `panel`, radius 10, a border in its tone when it
// warns, and for a notice that closes by itself (`left` below 1) a 3 px bar at
// the bottom with the time left. `y` moves past it. True while the pointer is
// over it: its time stops.
bool draw_notice(const Notice& notice, bool* closed, float& y, int index, float left, const std::string& footer) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float margin = std::round(anvil::ui::px(16));
    const float width = std::min(std::round(anvil::ui::px(400)), viewport->WorkSize.x - 2.0f * margin);
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - margin, viewport->WorkPos.y + y),
                            ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, FLT_MAX));
    const Tone tone = kind_tone(notice.kind);
    const ImVec4 border = tone == Tone::Bad    ? anvil::ui::with_alpha(anvil::ui::kBad, 0.55f)
                          : tone == Tone::Warn ? anvil::ui::with_alpha(anvil::ui::kWarn, 0.50f)
                                               : anvil::ui::kBorder;
    ImGui::PushStyleColor(ImGuiCol_WindowBg, anvil::ui::with_alpha(anvil::ui::kPanel, 0.97f));
    ImGui::PushStyleColor(ImGuiCol_Border, border);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, std::round(anvil::ui::px(10)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::round(anvil::ui::px(12)), std::round(anvil::ui::px(12))));
    char name[64];
    std::snprintf(name, sizeof(name), "##notice-%s-%d", notice.id.c_str(), index);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize;
    bool hovered = false;
    if (ImGui::Begin(name, nullptr, flags)) {
        draw_notice_body(notice, closed, footer, true);
        hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        if (left < 1.0f) {
            // The time left, at the bottom edge, short of the window's rounded corners: the
            // inset is the corner's at the bar's lowest row (1 px over the edge, above the
            // border), where the curve is furthest in; taken at the bar's top row, the bar's
            // square ends poked past the corners (seen at 150 %, anvil#839's A6 check).
            const ImVec2 pos = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
            const float bar = std::max(2.0f, std::round(anvil::ui::px(3)));
            const float inset = std::ceil(corner_inset(ImGui::GetStyle().WindowRounding, 1.0f));
            const float x0 = pos.x + inset, x1 = pos.x + size.x - inset, y1 = pos.y + size.y - 1.0f;
            ImDrawList* draw = ImGui::GetWindowDrawList();
            draw->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), false);
            draw->AddRectFilled(ImVec2(x0, y1 - bar), ImVec2(x1, y1), ImGui::GetColorU32(anvil::ui::kLine));
            draw->AddRectFilled(ImVec2(x0, y1 - bar), ImVec2(x0 + (x1 - x0) * std::clamp(left, 0.0f, 1.0f), y1),
                                ImGui::GetColorU32(anvil::ui::kTextWeak));
            draw->PopClipRect();
        }
        y += ImGui::GetWindowHeight() + std::round(anvil::ui::px(10));
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
    return hovered;
}

// The notices the stack holds back: one line, "2 more in the Anvil panel", a
// pill under the stack that opens the Notices tab (Forge 2 `.snack`).
void draw_more_notices(size_t more, float y) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float margin = std::round(anvil::ui::px(16));
    const std::string text = more_notices_text(more);
    const float height = std::round(anvil::ui::px(40));
    const float icon = ImGui::GetTextLineHeight();
    const float pad = std::round(anvil::ui::px(14));
    const float width = pad * 2.0f + icon + std::round(anvil::ui::px(10)) + ImGui::CalcTextSize(text.c_str()).x;
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - margin, viewport->WorkPos.y + y),
                            ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, anvil::ui::with_alpha(anvil::ui::kPanel, 0.97f));
    ImGui::PushStyleColor(ImGuiCol_Border, anvil::ui::kBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, height * 0.5f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse;
    if (ImGui::Begin("##notices-more", nullptr, flags)) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const bool clicked = ImGui::InvisibleButton("more", ImVec2(width, height));
        ImDrawList* draw = ImGui::GetWindowDrawList();
        if (ImGui::IsItemHovered()) {
            draw->AddRect(at, ImVec2(at.x + width, at.y + height), ImGui::GetColorU32(anvil::ui::kEmber), height * 0.5f);
        }
        const float text_y = at.y + std::round((height - icon) * 0.5f);
        anvil::ui::draw_icon(draw, ImVec2(at.x + pad, text_y), icon, anvil::ui::Icon::Bell, ImGui::GetColorU32(anvil::ui::kText));
        draw->AddText(ImVec2(at.x + pad + icon + std::round(anvil::ui::px(10)), text_y), ImGui::GetColorU32(anvil::ui::kText),
                      text.c_str());
        if (clicked) {
            shared().panel_open.store(true);
            ui().requested_tab = Tab::Notices;
            shared().mark_dirty();
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

// What a start notice says under its steps: the time left of one that closes
// by itself, or that it stays for one with rows (the grouped start notice).
std::string notice_footer(const ShownNotice& n) {
    const Notice& notice = n.notice;
    if (notice.until_closed || notice.always || notice.lasting) {
        return notice.rows.empty() ? std::string() : tr("It stays until you close it.");
    }
    const int64_t seconds = shared().notification_seconds.load();
    if (seconds <= 0) return notice.rows.empty() ? std::string() : tr("It stays until you close it.");
    return closes_in_text(n.seen, seconds);
}

float notice_left(const ShownNotice& n) {
    const Notice& notice = n.notice;
    if (notice.until_closed || notice.always || notice.lasting || notice.without_notifications) return 1.0f;
    return time_left(n.seen, shared().notification_seconds.load());
}

// `frame_ms`: since the previous frame, which the notices drawn now count as
// seen when the game window is in the foreground and the pointer is not over
// them. At most kMaxStackedNotices stand; the rest wait behind one line.
void draw_notices(ULONGLONG frame_ms) {
    Ui& u = ui();
    const ULONGLONG seen = seen_ms(frame_ms, u.win32_window != nullptr && GetForegroundWindow() == u.win32_window);
    float y = std::round(anvil::ui::px(16));
    int index = 0;
    size_t stacked = 0, more = 0;
    for (size_t i = 0; i < u.session.size(); ++i) {
        if (!session_notice_shown(i)) continue;
        if (stacked == kMaxStackedNotices) {
            ++more;
            continue;
        }
        const Notice& n = u.session[i];
        bool closed = false;
        draw_notice(n, n.closable ? &closed : nullptr, y, index++, 1.0f, {});
        ++stacked;
        if (closed && i < u.session_closed.size()) u.session_closed[i] = true;
    }
    bool release_closed = false;
    // By index: a step may add a notice (an answer plans the release check).
    for (size_t i = 0; i < u.start.size(); ++i) {
        if (!notice_alive(u.start[i])) continue;
        if (stacked == kMaxStackedNotices) {
            ++more;
            continue;
        }
        bool closed = false;
        const Notice shown = u.start[i].notice;
        const bool hovered = draw_notice(shown, &closed, y, index++, notice_left(u.start[i]), notice_footer(u.start[i]));
        ++stacked;
        ShownNotice& n = u.start[i];
        if (closed) n.closed = true;
        if (!hovered) n.seen += seen;
        release_closed = release_closed || (n.closed && n.notice.id == "release");
        if (n.closed && n.notice.id == "update") u.update_offer_closed = true;
    }
    if (more > 0) draw_more_notices(more, y);
    if (release_closed) dismiss_release_notice();
}

// The Notices tab: the notices of this start, those that closed too, newest
// first, each in a card with its steps (docs/ui-design-system.md, "Notices").
void draw_notices_tab() {
    Ui& u = ui();
    if (ImGui::BeginChild("notices", ImVec2(0, 0), ImGuiChildFlags_None)) {
        size_t drawn = 0;
        for (size_t i = u.start.size(); i-- > 0;) {
            const ShownNotice& n = u.start[i];
            // The copy for a player with notifications off repeats a part of a notice that is here.
            if (n.notice.without_notifications) continue;
            ImGui::PushID(static_cast<int>(i));
            anvil::ui::begin_card("notice");
            const Notice copy = n.notice;  // its steps may change the list
            draw_notice_body(copy, nullptr, {}, false);
            anvil::ui::end_card();
            ImGui::PopID();
            ++drawn;
        }
        if (drawn == 0) {
            ImGui::PushStyleColor(ImGuiCol_Text, anvil::ui::kTextWeak);
            anvil::ui::text_wrapped(tr("No notices in this start."));
            ImGui::PopStyleColor();
        }
    }
    ImGui::EndChild();
}

// ---- the badge in the main menu ----------------------------------------------------------

// The panel key as the settings show it ("Ctrl+Shift+F12"), "" without one.
std::string panel_key_text() {
    const ControlClient& control = shared().control;
    const uint32_t count = control.setting_count("anvil-overlay");
    for (AnvilSetting id = 0; id < count; ++id) {
        const auto info = control.setting_info("anvil-overlay", id);
        if (info && info->type == ANVIL_CONTROL_SETTING_KEY) {
            return control.setting_value("anvil-overlay", id, ANVIL_CONTROL_VALUE_CURRENT);
        }
    }
    return "";
}

// Anvil's version after the state's glyph: a tick, a triangle when a plugin
// waits for this game version, a cross when a plugin failed (a shape of its
// own for each, not a colour alone); a click opens or closes the panel. Only the badge takes the mouse: clicks beside it
// reach the game.
void draw_badge(ULONGLONG now, MenuKind menu) {
    Shared& s = shared();
    Ui& u = ui();
    if (u.badge_refreshed == 0 || now - u.badge_refreshed >= 1000) {
        const std::optional<uint64_t> generation = s.control.generation();
        if (u.badge_refreshed == 0 || !generation.has_value() || generation != u.badge_generation) {
            u.badge_generation = generation;
            u.badge_status = s.control.status();
        }
        u.badge_refreshed = now;
    }
    const AnvilControlStatus& status = u.badge_status;
    const std::string label = std::string("Anvil ") + (status.anvil_version != nullptr ? status.anvil_version : "?");
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec2 padding = style.WindowPadding;
    const ImVec2 text = ImGui::CalcTextSize(label.c_str());
    const float glyph = text.y;
    const ImVec2 size(padding.x * 2.0f + glyph + style.ItemInnerSpacing.x + text.x, padding.y * 2.0f + text.y);
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const BadgeRect r = menu_badge_rect(menu, viewport->WorkSize.x, viewport->WorkSize.y, size.x, size.y);
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + r.x, viewport->WorkPos.y + r.y), ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.85f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse;
    const bool open = ImGui::Begin("##anvil-menu-badge", nullptr, flags);
    ImGui::PopStyleVar();
    if (open) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const bool clicked = ImGui::InvisibleButton("badge", size);
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        if (hovered) {
            draw->AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y), ImGui::GetColorU32(ImGuiCol_ButtonHovered),
                                style.WindowRounding);
        }
        const Glyph state = status.failed > 0 ? Glyph::CannotLoad : u.waiting_for_build > 0 ? Glyph::Attention : Glyph::On;
        anvil::ui::draw_glyph(draw, ImVec2(at.x + padding.x, at.y + padding.y), glyph, state);
        draw->AddText(ImVec2(at.x + padding.x + glyph + style.ItemInnerSpacing.x, at.y + padding.y),
                      ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
        if (hovered && ImGui::BeginTooltip()) {
            ImGui::TextUnformatted(label.c_str());
            for (const std::string& l : menu_badge_tooltip(status, u.waiting_for_build, s.panel_open.load(), panel_key_text())) {
                line(l);
            }
            ImGui::EndTooltip();
        }
        if (clicked) {
            s.panel_open.store(!s.panel_open.load());
            s.mark_dirty();
        }
    }
    ImGui::End();
}

// ---- the panel ---------------------------------------------------------------------------

// The game the player is in, as a whole sentence (the words differ by language).
std::string session_text(const AnvilControlStatus& s) {
    if (s.gameplay_active > 0) {
        const char* mode = s.ironman && s.multiplayer ? N_("In an ironman multiplayer game; {0} gameplay plugin acts ({1}).|"
                                                           "In an ironman multiplayer game; {0} gameplay plugins act ({1}).")
                           : s.ironman ? N_("In an ironman game; {0} gameplay plugin acts ({1}).|In an ironman game; {0} gameplay plugins act ({1}).")
                           : s.multiplayer ? N_("In a multiplayer game; {0} gameplay plugin acts ({1}).|"
                                                "In a multiplayer game; {0} gameplay plugins act ({1}).")
                                           : N_("In a single-player game; {0} gameplay plugin acts ({1}).|"
                                                "In a single-player game; {0} gameplay plugins act ({1}).");
        return trn(mode, static_cast<long long>(s.gameplay_active), {s.gameplay_hash});
    }
    return tr(s.ironman && s.multiplayer ? N_("In an ironman multiplayer game; no gameplay plugin acts.")
              : s.ironman                ? N_("In an ironman game; no gameplay plugin acts.")
              : s.multiplayer            ? N_("In a multiplayer game; no gameplay plugin acts.")
                                         : N_("In a single-player game; no gameplay plugin acts."));
}

// The game's own restart through anvil-game (ADR 0012): a button at the
// status line's right end, then a confirmation under the line that says what
// happens to a running campaign. Hidden with an anvil-game that has no restart().
const AnvilGameService* restart_service() {
    const AnvilGameService* game = shared().game_work;
    return game != nullptr && ANVIL_GAME_HAS(game, restart) ? game : nullptr;
}

void draw_restart_button() {
    Ui& u = ui();
    if (restart_service() == nullptr) return;
    const AnvilControlStatus& s = u.status;
    const bool multiplayer = s.session && s.multiplayer;
    if (multiplayer) u.confirm_restart = false;
    const char* label = tr("Restart game...");
    const float width = anvil::ui::button_width(label);
    ImGui::SameLine();
    if (ImGui::GetContentRegionAvail().x < width + ImGui::GetStyle().ItemSpacing.x * 3) ImGui::NewLine();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - width));
    ImGui::BeginDisabled(multiplayer || u.confirm_restart);
    if (ImGui::Button(label)) {
        u.confirm_restart = true;
        u.confirm_switch = false;
    }
    ImGui::EndDisabled();
    if (multiplayer && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", tr("Leave the multiplayer game first."));
    }
}

void draw_restart() {
    Ui& u = ui();
    const AnvilGameService* game = restart_service();
    if (game == nullptr || !u.confirm_restart) return;
    const AnvilControlStatus& s = u.status;
    if (!s.session) {
        wrapped(tr("The game closes and starts again, with the same mods and launch options."));
    } else if (s.ironman) {
        wrapped(tr("Your ironman campaign is saved, as at Exit to Menu, and the game starts again."));
    } else {
        anvil::ui::banner("campaign", Tone::Warn,
                          tr("Your campaign closes as at Exit to Menu: progress since your last save is lost. To keep it, "
                             "save first in the game's menu."));
    }
    // [Cancel] [Restart now], on the right (ui-guidelines §4).
    const anvil::ui::DialogAnswer answer = anvil::ui::dialog_row(tr("Cancel"), tr("Restart now"));
    if (answer == anvil::ui::DialogAnswer::Cancel) u.confirm_restart = false;
    if (answer == anvil::ui::DialogAnswer::Act) {
        u.confirm_restart = false;
        // The confirmation said what happens to the campaign the panel shows;
        // anvil-game refuses a campaign the request did not accept.
        const AnvilResult r = game->restart(anvil::Host{}.self(), s.session ? ANVIL_GAME_RESTART_CLOSE_CAMPAIGN : 0);
        if (r == ANVIL_OK) {
            say(tr("The game restarts."), false);
        } else {
            say(tr("The game cannot restart now."), true);
        }
    }
}

// The switch to EU4 Harmony (design §2), only while its file waits parked: a
// line with its button, then the confirmation. From the main menu only, since
// the game restarts.
void draw_other_loader() {
    Ui& u = ui();
    if (!u.harmony_parked) return;
    const bool session = u.status.session != 0;
    if (session) u.confirm_switch = false;
    if (!u.confirm_switch) {
        ImGui::AlignTextToFramePadding();
        weak(tr("Harmony is also installed"));
        ImGui::SameLine();
        ImGui::BeginDisabled(session);
        if (anvil::ui::text_button(tr("Switch to Harmony..."))) {
            u.confirm_switch = true;
            u.confirm_restart = false;
        }
        ImGui::EndDisabled();
        if (session && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", tr("Go back to the main menu first."));
        }
        return;
    }
    anvil::ui::banner("switch-loader", Tone::Warn,
                      tr("The game closes and starts again with Harmony. Anvil and its plugins stay off until you switch back."));
    const anvil::ui::DialogAnswer answer = anvil::ui::dialog_row(tr("Cancel"), tr("Switch and restart"));
    if (answer == anvil::ui::DialogAnswer::Cancel) u.confirm_switch = false;
    if (answer != anvil::ui::DialogAnswer::Act) return;
    u.confirm_switch = false;
    const anvil::loaders::SwitchResult switched = anvil::loaders::switch_to(game_dir(), anvil::loaders::Loader::Harmony);
    if (!switched.ok) {
        log_warning(("the switch to Harmony failed: " + switched.error).c_str());
        say(switched.denied ? std::string(tr("Windows doesn't let the game change its folder. Close the game and switch in "
                                             "Anvil Manager."))
                            : trf("Could not switch to Harmony: {0}", {switched.error}),
            true);
        return;
    }
    u.harmony_parked = false;
    log_info("switched to Harmony: version.dll is now Harmony's, Anvil's waits as version.dll.anvil");
    const AnvilGameService* game = restart_service();
    if (game != nullptr && game->restart(anvil::Host{}.self(), 0) == ANVIL_OK) {
        say(tr("The game restarts."), false);
    } else {
        say(tr("Harmony starts when you start the game again."), false);
    }
}

// The lines above the list: one status line (Anvil, the game, the panels'
// switches, the restart), then banners only for what the player should act on.
void draw_status_lines() {
    Ui& u = ui();
    const AnvilControlStatus& s = u.status;
    ImGui::AlignTextToFramePadding();
    weak(trf("Anvil {0}, game build {1}",
             {s.anvil_version ? s.anvil_version : "?", s.game_build ? anvil::ui::build_label(s.game_build) : std::string(tr("unknown"))}));
    bool any_panel = false;
    shared().panels.each([&](AnvilPanel&) { any_panel = true; });
    if (any_panel) draw_panel_switches();
    draw_restart_button();
    draw_restart();
    draw_other_loader();
    const std::vector<std::string> left_out = s.safe_mode ? std::vector<std::string>{} : left_out_after_crash(u.plugins);
    if (s.safe_mode) {
        anvil::ui::banner("safe-mode", Tone::Bad, trf("Safe mode: the last {0} starts failed.", {std::to_string(s.unfinished_starts)}));
    } else if (!left_out.empty()) {
        std::string ids;
        for (const std::string& id : left_out) ids += (ids.empty() ? "" : ", ") + id;
        anvil::ui::banner("safe-start", Tone::Warn,
                          trf("The last {0} starts failed: this start leaves out only {1}.", {std::to_string(s.unfinished_starts), ids}));
    } else if (s.unfinished_starts > 0) {
        anvil::ui::banner("unfinished", Tone::Warn,
                          trn("{0} earlier start failed.|{0} earlier starts failed.", static_cast<long long>(s.unfinished_starts)));
    }
    if (u.latest && s.anvil_version != nullptr && anvil::net::newer_release(u.latest->tag, s.anvil_version)) {
        anvil::ui::begin_banner("release", Tone::Info);
        line(trf("Anvil {0} is available.", {u.latest->tag}));
        ImGui::SameLine();
        if (anvil::ui::text_button(tr("Open its page"))) open_link(u.latest->url);
        ImGui::SameLine();
        if (anvil::ui::text_button((std::string(tr("Copy link")) + "##release").c_str())) copy_to_clipboard(u.latest->url);
        anvil::ui::end_banner(Tone::Info);
    }
    if (s.session) {
        wrapped(session_text(s));
    } else if (s.size > offsetof(AnvilControlStatus, next_game_hash) && s.next_game_hash[0] != '\0') {
        // ADR 0013, point 14: what the players of a multiplayer game started now compare.
        weak_wrapped(trf("Multiplayer code for a game started now: {0}", {std::string(s.next_game_hash)}));
    }
    if (!s.loading_done) weak(tr("Plugins are still loading."));
    // What this start warned about: one banner line, its lines on request.
    if (!u.warnings.empty()) {
        anvil::ui::begin_banner("warnings", Tone::Warn);
        line(trn("This start left {0} warning.|This start left {0} warnings.", static_cast<long long>(u.warnings.size())));
        ImGui::SameLine();
        if (anvil::ui::text_button((std::string(u.warnings_open ? tr("Hide") : tr("Show")) + "###warnings").c_str())) {
            u.warnings_open = !u.warnings_open;
        }
        if (u.warnings_open) {
            for (const std::string& w : u.warnings) anvil::ui::text_wrapped(w);
        }
        anvil::ui::end_banner(Tone::Warn);
    }
}

// ---- plugins in mods (design §14) ---------------------------------------------------

std::string mod_source(const ModRow& m) {
    return trf("mod '{0}' ({1})", {m.mod, m.workshop_id.empty() ? std::string(tr("local mod")) : trf("Workshop {0}", {m.workshop_id})});
}

// `offer`: a listed version approved by hand with the opt-in off, so the
// plugin's card offers the opt-in (design §14).
void approve(const ModRow& m, bool offer) {
    const std::string error = shared().control.approve_mod_plugin(m);
    if (error.empty()) {
        say(trf("{0} {1} from {2} is approved; it loads from the next start.", {m.id, m.version, mod_source(m)}), false);
        if (offer) {
            ui().offer_id = m.id;
            ui().offer_version = m.version;
        }
    } else {
        say(trf("Cannot approve {0}: {1}", {m.id, error}), true);
    }
    ui().model_stale = true;
}

// The result is drawn under the plugin's origin card (OverlayHost::draw_revoked).
// `declined`: not from a withdrawal warning, so list-declined.toml records the
// player's refusal (ADR 0016 point 19).
void revoke(const ModRow& m, const std::string& entry, const std::string& name, bool declined) {
    Ui& u = ui();
    const std::string error = declined ? shared().control.revoke_mod_plugin_declined(m) : shared().control.revoke_mod_plugin(m);
    if (error.empty()) {
        u.revoked_entry = entry;
        u.revoked_name = name;
    } else {
        say(trf("Cannot revoke {0}: {1}", {m.id, error}), true);
    }
    u.model_stale = true;
}

// The row of anvil.control as the shared host logic reads it (src/ui/plugins_host.hpp).
anvil::ui::ModEntry mod_entry_of(const ModRow& m) {
    anvil::ui::ModEntry e;
    e.id = m.id;
    e.mod = m.mod;
    e.workshop_id = m.workshop_id;
    e.authors = m.authors;
    e.version = m.version;
    e.approved_version = m.approved_version;
    e.hash = m.hash;
    e.state = anvil::ui::mod_state_named(m.state);
    e.loads = m.loaded;
    e.approved_next = m.approved_next;
    e.revoked_next = m.revoked_next;
    e.approval = !m.approved_hash.empty();
    e.approved_date = m.approved_date;
    e.reason = m.reason_text();
    e.others = m.others;
    e.can_approve = m.can_approve;
    e.can_revoke = m.can_revoke;
    e.changes_game = m.gameplay;
    e.modules = m.modules.size();
    e.hooks = m.symbols;
    // The overlay has no catalog: the copy of the team's list in use says which
    // Workshop item a listed plugin comes from.
    if (const auto& list = ui().lists.list) {
        if (const anvil::trusted::ListedPlugin* listed = anvil::ui::imitated_listed(*list, m.id, m.repository, m.workshop_id, m.hash)) {
            e.imitates = listed->id;
        }
    }
    return e;
}

// ---- the Plugins tab (ADR 0013, ui-guidelines §5) ------------------------------------
//
// src/ui/plugins_view.cpp draws it from the view model, as the Manager does;
// the overlay writes through anvil.control. A write only marks the model stale:
// the view holds references into it until the frame ends, and the next frame
// reads it again.

std::string edit_key(const std::string& plugin, AnvilSetting setting) {
    return plugin + "/" + std::to_string(setting);
}

void report(const std::string& error) {
    if (!error.empty()) say(error, true);
    ui().model_stale = true;
}

// A value as anvil.control writes it ("true", an option's name, "Ctrl+F12") as the player reads it.
std::string shown_setting_value(const OverlaySetting& o, const std::string& value) {
    switch (o.info.type) {
    case ANVIL_CONTROL_SETTING_BOOL: return value == "true" || value == "false" ? anvil::ui::shown_flag(value == "true") : value;
    case ANVIL_CONTROL_SETTING_ENUM:
        for (const auto& [name, label] : o.options) {
            if (name == value) return anvil::ui::shown_option(label, name);
        }
        return value;
    case ANVIL_CONTROL_SETTING_KEY: return anvil::ui::shown_key(value);
    default: return value;
    }
}

// The model's edits through anvil.control: a plugin's switch and the opt-ins into
// anvil.toml for the next start, settings and modules' switches into the player's
// file (settings at once when they can). A value or a switch set to what is
// underneath removes the player's own entry (ADR 0023), which is how the model
// writes a reset, so every setting edit is a plain set.
// The first refusal is reported; a chain stops there, a reset or an Undo goes on.
void apply_edits(const std::vector<anvil::ui::Edit>& edits, anvil::ui::OnRefusal on_refusal) {
    Ui& u = ui();
    const ControlClient& control = shared().control;
    if (!u.model) return;
    const std::string first_error = anvil::ui::apply_in_order(edits, on_refusal, [&](const anvil::ui::Edit& e) {
        if (e.kind == anvil::ui::Edit::Kind::Switch) {
            const uint32_t which = e.which == anvil::ui::Which::On        ? ANVIL_CONTROL_SWITCH_ON
                                   : e.which == anvil::ui::Which::Ironman ? ANVIL_CONTROL_SWITCH_IRONMAN
                                                                          : ANVIL_CONTROL_SWITCH_MULTIPLAYER;
            return control.switch_set(e.key(), which, e.on);
        }
        std::string error;
        const auto& plugins = u.model->model.plugins;
        for (size_t i = 0; i < plugins.size(); ++i) {
            if (plugins[i].id != e.plugin) continue;
            for (size_t s = 0; s < plugins[i].settings.size(); ++s) {
                if (plugins[i].settings[s].name != e.setting) continue;
                const AnvilSetting id = u.model->sources[i].settings[s].id;
                error = control.set_text(e.plugin, id, e.value);
                u.field_edits.erase(edit_key(e.plugin, id));
            }
        }
        return error;
    });
    if (!first_error.empty()) report(first_error);
    u.model_stale = true;
}

// A setting's control, labelled: the shared fields (src/ui/setting_field.hpp)
// over the values anvil.control gives, written back through it. The key is the
// overlay's own: it records the next key press of the game.
void setting_control(size_t i, size_t s) {
    Shared& sh = shared();
    Ui& u = ui();
    if (!u.model || i >= u.model->sources.size() || s >= u.model->sources[i].settings.size()) return;
    const ControlClient& control = sh.control;
    const OverlaySetting& o = u.model->sources[i].settings[s];
    const anvil::ui::PluginSnap& snap = u.model->model.plugins[i];
    const std::string& plugin = snap.id;
    const std::string& saved = snap.settings[s].saved;
    const std::string& label = snap.settings[s].label;
    const AnvilSetting id = o.id;
    const AnvilControlSetting& info = o.info;
    const std::string key = edit_key(plugin, id);
    const float width = ImGui::GetFontSize() * 12.0f;
    switch (info.type) {
    case ANVIL_CONTROL_SETTING_BOOL: {
        bool on = saved == "true";
        if (anvil::ui::flag_field(label, on)) {
            AnvilControlValue v{on ? 1 : 0, 0.0, nullptr};
            report(control.set(plugin, id, v));
        }
        break;
    }
    case ANVIL_CONTROL_SETTING_INT:
    case ANVIL_CONTROL_SETTING_FLOAT: {
        anvil::ui::NumberField field;
        field.integer = info.type == ANVIL_CONTROL_SETTING_INT;
        field.has_min = info.has_min != 0;
        field.has_max = info.has_max != 0;
        field.min = {static_cast<int64_t>(info.min), info.min};
        field.max = {static_cast<int64_t>(info.max), info.max};
        field.slider = true;  // the panel's look: a slider between two limits, a plain field otherwise
        anvil::ui::Number value{std::strtoll(saved.c_str(), nullptr, 10), std::strtod(saved.c_str(), nullptr)};
        ImGui::SetNextItemWidth(width);
        if (anvil::ui::number_field(label, field, value, u.field_edits, key)) {
            AnvilControlValue v{field.integer ? value.integer : static_cast<int64_t>(value.real),
                                field.integer ? static_cast<double>(value.integer) : value.real, nullptr};
            report(control.set(plugin, id, v));
        }
        break;
    }
    case ANVIL_CONTROL_SETTING_ENUM: {
        // ADR 0015: the selector's options read "Automatic (<profile>)", the profiles' labels, "Custom".
        const bool selector = snap.settings[s].selector;
        int selected = -1;
        std::vector<std::string> options;
        for (size_t k = 0; k < o.options.size(); ++k) {
            const auto& [name, option_label] = o.options[k];
            if (name == saved) selected = static_cast<int>(k);
            options.push_back(selector ? anvil::ui::profile_option_label(snap, name, option_label)
                                       : anvil::ui::shown_option(option_label, name));
        }
        ImGui::SetNextItemWidth(width);
        if (anvil::ui::choice_field(label, options, selected, saved)) {
            AnvilControlValue v{static_cast<int64_t>(selected), 0.0, nullptr};
            report(control.set(plugin, id, v));  // a profile changes the other values and the modules' switches too
        }
        break;
    }
    case ANVIL_CONTROL_SETTING_STRING: {
        std::string value = saved;
        if (anvil::ui::text_field(label, value, u.field_edits, key, width * 1.5f)) report(control.set_text(plugin, id, value));
        break;
    }
    case ANVIL_CONTROL_SETTING_KEY: {
        const bool recording = sh.recording_key.load() && u.record_plugin == plugin && u.record_setting == id;
        const std::string shown = recording ? std::string(tr("Press a key (Esc cancels)")) : anvil::ui::shown_key(saved);
        if (ImGui::Button((shown + "##key").c_str(), ImVec2(width, 0.0f)) && !recording) {
            u.record_plugin = plugin;
            u.record_setting = id;
            sh.recorded_key.store(-1);
            sh.recording_key.store(true);
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(label.c_str());
        if (!saved.empty()) {
            ImGui::SameLine();
            if (anvil::ui::text_button(tr("Clear"))) {
                AnvilControlValue v{0, 0.0, nullptr};
                report(control.set(plugin, id, v));
            }
        }
        break;
    }
    default:
        ImGui::Text("%s: %s", label.c_str(), saved.c_str());
        break;
    }
}

struct OverlayHost final : anvil::ui::ModsHost {
    const OverlaySource& source(size_t i) const { return ui().model->sources[i]; }
    const anvil::ui::PluginSnap& plugin(size_t i) const { return ui().model->model.plugins[i]; }

    // Until every plugin was processed, what the core reports is not complete.
    bool read_only() const override { return !ui().status.loading_done; }
    void apply(const std::vector<anvil::ui::Edit>& edits, anvil::ui::OnRefusal on_refusal) override { apply_edits(edits, on_refusal); }
    bool known(size_t i) const override { return source(i).known; }
    std::string switch_refusal(size_t i) const override {
        if (source(i).refusal == "needed") return tr("The overlay needs it, so it stays on here; turn it off in Anvil Manager.");
        return {};
    }
    void draw_setting_control(size_t i, size_t s, bool /*disabled*/) override { setting_control(i, s); }
    std::string shown_value(size_t i, size_t s, const std::string& value) const override {
        const OverlaySource& src = source(i);
        if (s >= src.settings.size()) return value;
        const std::string shown = shown_setting_value(src.settings[s], value);
        // ADR 0015: "Automatic (<profile>)" and "Custom" for the selector.
        return plugin(i).settings[s].selector ? anvil::ui::profile_option_label(plugin(i), value, shown) : shown;
    }
    bool in_game() const override { return true; }

    // The shared host logic's facts and actions (src/ui/plugins_host.hpp).
    const anvil::ui::Snapshot& model() const override { return ui().model->model; }
    anvil::ui::PluginsTab& tab() override { return ui().plugins_tab; }
    const ModRow* row(size_t i) const {
        const OverlaySource& src = source(i);
        return src.mod && *src.mod < ui().mods.size() ? &ui().mods[*src.mod] : nullptr;
    }
    std::optional<anvil::ui::ModEntry> mod_entry(size_t i) const override {
        const ModRow* m = row(i);
        return m != nullptr ? std::optional(mod_entry_of(*m)) : std::nullopt;
    }
    // "id {0}, by {1}" once the core gives the authors (1.29); "id {0}" from an older core.
    LocalFacts local_facts(size_t i) const override { return {true, source(i).authors}; }
    bool list_on() const override { return shared().control.trusted_list(); }
    bool has_list_switch() const override { return shared().control.has_opt_in_calls(); }
    // The approval prompt (design §15) in the overlay's confirmation.
    void ask_approve(size_t i, const anvil::ui::ModEntry&, anvil::ui::Confirm question, bool offer) override {
        const ModRow* m = row(i);
        if (m == nullptr) return;
        question.action = [m = *m, offer] { approve(m, offer); };
        ui().plugins_tab.ask(std::move(question));
    }
    std::function<void()> revoke_action(size_t i, bool declined) override {
        const ModRow* m = row(i);
        if (m == nullptr) return [] {};
        return [m = *m, entry = anvil::ui::entry_key(model(), i), name = plugin(i).name, declined] { revoke(m, entry, name, declined); };
    }
    std::string& offer_id() override { return ui().offer_id; }
    const std::string& offer_version() const override { return ui().offer_version; }

    void open_link(const std::string& url) override { open_repository(url); }

    // The team's warnings (design §15, "The detail").
    void keep_withdrawn(size_t, const std::string& hash) override {
        // The game is the file's one writer while it runs (design §15): through anvil.control.
        const std::string error = shared().control.keep_withdrawn(hash);
        if (!error.empty()) say(trf("The version was not kept: {0}", {error}), true);
        ui().model_stale = true;
    }
    std::string disable_label() const override { return tr("Disable at the next start"); }
    void draw_local_actions(size_t i) override {
        const Ui& u = ui();
        const anvil::ui::PluginSnap& p = plugin(i);
        if (!u.lists.list) return;
        const std::string newer = anvil::ui::newer_listed(*u.lists.list, p.id, p.version);
        if (newer.empty()) return;
        ImGui::AlignTextToFramePadding();
        weak(trf("{0} is on the team's list. Update it in Anvil Manager.", {newer}));
    }
    void draw_revoked_result(size_t i) override {
        Ui& u = ui();
        if (u.revoked_entry.empty() || u.revoked_entry != anvil::ui::entry_key(u.model->model, i)) return;
        anvil::ui::begin_banner("revoked", Tone::Good);
        line(trf("{0} revoked. It stays on until you restart.", {u.revoked_name}));
        const AnvilControlStatus& s = u.status;
        const bool multiplayer = s.session && s.multiplayer;
        if (ImGui::Button(tr("Later"))) u.revoked_entry.clear();
        if (restart_service() != nullptr) {
            ImGui::SameLine();
            ImGui::BeginDisabled(multiplayer || u.confirm_restart);
            if (anvil::ui::primary_button(tr("Restart game..."))) {
                u.confirm_restart = true;
                u.confirm_switch = false;
                u.revoked_entry.clear();
            }
            ImGui::EndDisabled();
            if (multiplayer && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s", tr("Leave the multiplayer game first."));
            }
        }
        anvil::ui::end_banner(Tone::Good);
    }

    // The From mods section page (design §15): Approve from the team's list.
    std::optional<anvil::ui::ListOptIn> list_opt_in() const override {
        const ControlClient& control = shared().control;
        if (!control.has_opt_in_calls()) return std::nullopt;
        anvil::ui::ListOptIn o;
        o.on = control.trusted_list();
        std::set<std::string> mods;
        for (const ModRow& m : ui().mods) {
            mods.insert(m.mod);
            if (m.list_approved_next || (m.approved_by == "list" && !m.revoked_next)) ++o.approved;
        }
        o.mods = mods.size();
        return list_copy_line(std::move(o));
    }
    void set_list_opt_in(bool on) override { turn_list_opt_in(on); }

    void draw_notes(size_t i) override {
        Ui& u = ui();
        const anvil::ui::PluginSnap& p = plugin(i);
        if (p.failed && !p.failed_reason.empty()) {
            anvil::ui::state_row(Glyph::CannotLoad, p.failed_reason);
        }
        const OverlaySource& src = source(i);
        if (src.row && *src.row < u.plugins.size() && u.plugins[*src.row].suspended) weak_wrapped(tr("suspended in this game"));
        for (const std::string& w : shared().control.setting_warnings(p.id)) anvil::ui::state_row(Glyph::Attention, w);
    }
};

void draw_plugins() {
    Ui& u = ui();
    draw_status_lines();
    if (!u.model) return;
    // A fetch refused for a newer `schema`: what the copy in hand cannot warn about (design §15).
    if (anvil::trusted::run_copies().newer_schema_seen() && u.lists.list) {
        anvil::ui::draw_schema_line(anvil::ui::newest_date(*u.lists.list));
    }
    OverlayHost host;
    u.plugins_tab.draw_needs_look(u.model->model);
    // What the team's list did in this game, and its offer (design §15).
    anvil::ui::ListNews news;
    news.approved = u.list_approved;
    news.failed = !u.list_requests.optin_error.empty() && shared().control.trusted_list();
    news.in_game = true;
    u.plugins_tab.draw_list_lines(u.model->model, host, news);
    u.plugins_tab.draw_pending(u.model->model, host);
    u.plugins_tab.draw_panes(u.model->model, host);
}

void draw_crash() {
    Ui& u = ui();
    if (!u.crash) {
        weak(tr("No crash report from an earlier start."));
        return;
    }
    const CrashInfo& c = *u.crash;
    anvil::ui::strong(trf(c.before_game_ready ? N_("Report {0}, before the game was ready") : N_("Report {0}"), {c.name}).c_str());
    // What happened, as a banner; the plugins by the names the Plugins tab shows.
    anvil::ui::begin_banner("crash", Tone::Bad);
    wrapped(crash_sentence(c));
    if (!c.plugins.empty()) {
        std::string list;
        for (const std::string& id : c.plugins) {
            const auto row = std::find_if(u.plugins.begin(), u.plugins.end(), [&](const PluginRow& p) { return p.id == id; });
            const std::string& name = row != u.plugins.end() && !row->name.empty() ? row->name : id;
            list += (list.empty() ? "" : ", ") + name;
        }
        wrapped(trf("Plugins involved: {0}", {list}));
    }
    if (!c.issues.empty()) {
        wrapped(trf("Report it at {0}", {c.issues}));
        if (anvil::ui::text_button(tr("Copy link"))) copy_to_clipboard(c.issues);
    }
    anvil::ui::end_banner(Tone::Bad);
    ImGui::Spacing();
    if (anvil::ui::primary_button(tr("Copy report"))) {
        copy_to_clipboard(c.report);
        say(tr("The report is in the clipboard. Nothing is uploaded."), false);
    }
    if (c.level == "in_plugin_code" || c.level == "in_plugin_change") {
        for (const std::string& id : c.plugins) {
            const auto row = std::find_if(u.plugins.begin(), u.plugins.end(), [&](const PluginRow& p) { return p.id == id; });
            if (row == u.plugins.end()) continue;
            ImGui::SameLine();
            if (row->disabled_next) {
                weak(trf("{0}: disabled from the next start", {id}));
            } else if (ImGui::Button((trf("Disable {0} at the next start", {id}) + "##disable-" + id).c_str())) {
                disable_plugin(id);
            }
        }
    }
    ImGui::Spacing();
    anvil::ui::code_text("##report", c.report, ImVec2(-1.0f, -1.0f));
}

void draw_log() {
    Ui& u = ui();
    const ULONGLONG now = GetTickCount64();
    anvil::ui::checkbox(tr("Follow"), &u.log_follow);
    ImGui::SameLine();
    const bool refresh_now = anvil::ui::text_button(tr("Refresh"));
    ImGui::SameLine();
    if (anvil::ui::text_button(tr("Copy"))) copy_to_clipboard(u.log);
    if (u.log_refreshed == 0 || refresh_now || (u.log_follow && now - u.log_refreshed > 2000)) {
        u.log = shared().control.log_tail(400);
        u.log_lines = anvil::ui::split_log(u.log);
        u.log_refreshed = now;
        u.log_scroll = u.log_follow || refresh_now;
    }
    anvil::ui::log_chips(u.log_lines, u.log_filter);
    anvil::ui::log_lines("log", u.log_lines, u.log_filter, u.log_scroll);
    u.log_scroll = false;
}

void draw_panel() {
    Shared& s = shared();
    Ui& u = ui();
    refresh(u.model_stale);
    const float k = scale();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    // The panel opens inside the game window: at 150 % in a 1280 x 720 window its 880 x 640 would
    // reach past every edge, with the title bar and the tabs out of reach.
    const float margin = 16.0f;
    const ImVec2 size(std::min(880.0f * k, std::max(viewport->WorkSize.x - 2.0f * margin, 320.0f)),
                      std::min(640.0f * k, std::max(viewport->WorkSize.y - 2.0f * margin, 240.0f)));
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(size, ImGuiCond_FirstUseEver);
    bool open = true;
    if (ImGui::Begin("Anvil###anvil-panel", &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        // The last action's result: a banner in its state, closed with OK.
        if (!u.message.empty()) {
            const Tone tone = u.message_error ? Tone::Bad : Tone::Good;
            anvil::ui::begin_banner("message", tone);
            line(u.message);
            ImGui::SameLine();
            if (anvil::ui::text_button(tr("OK"))) u.message.clear();
            anvil::ui::end_banner(tone);
        }
        if (ImGui::BeginTabBar("tabs", ImGuiTabBarFlags_DrawSelectedOverline)) {
            // The tab's id stays English, so a tab keeps its place whatever the language.
            const auto tab = [&](const char* name, Tab which, void (*body)(), std::string shown = {}) {
                const ImGuiTabItemFlags flags = u.requested_tab == which ? ImGuiTabItemFlags_SetSelected : 0;
                if (shown.empty()) shown = tr(name);
                if (ImGui::BeginTabItem((shown + "###" + name).c_str(), nullptr, flags)) {
                    body();
                    ImGui::EndTabItem();
                }
            };
            // The plugins of the "Needs a look" strip (design §15, "Counts").
            const size_t look = u.model ? anvil::ui::look_counts(u.model->model).total() : 0;
            tab(N_("Plugins"), Tab::Plugins, draw_plugins,
                look > 0 ? trn(N_("Plugins · {0} needs a look|Plugins · {0} need a look"), static_cast<long long>(look),
                               {std::to_string(look)})
                         : std::string());
            tab(N_("Notices"), Tab::Notices, draw_notices_tab);
            tab(N_("What's new"), Tab::WhatsNew, draw_whats_new_tab);
            tab(N_("Crashes"), Tab::Crash, draw_crash);
            tab(N_("Log"), Tab::Log, draw_log);
            u.requested_tab = Tab::None;
            ImGui::EndTabBar();
        }
        OverlayHost host;
        u.plugins_tab.draw_confirm(host);
    }
    ImGui::End();
    if (!open) s.panel_open.store(false);
}

}  // namespace

// ---- the frame ---------------------------------------------------------------------------

void ui_frame(IDirect3DDevice9* device) {
    Shared& s = shared();
    Ui& u = ui();
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG frame_ms = u.last_frame != 0 ? now - u.last_frame : 0;
    u.last_frame = now;
    if (s.dirty.exchange(false, std::memory_order_acq_rel)) {
        // The overlay's own facts (the team's list, the folder hashes, a
        // session) moved: the next refresh reads again, whatever the generation.
        u.facts_moved = true;
        if (list_fetch().done.exchange(false)) take_list_result();
        if (s.start_ready.load() && !(u.start_built && u.look_built)) build_start_notices();
        if (s.session_changed.exchange(false)) build_session_notices();
        if (s.release_done.exchange(false)) take_release_result();
        const bool replan = s.release_consent_changed.exchange(false);
        if (s.updates_changed.exchange(false) || replan) {
            if (u.start_built) plan_updates();
        }
        if (s.updater_changed.exchange(false)) take_updater_status();
        if (s.panel_open.load()) refresh(true);
    }
    // A key recorded for the settings editor.
    if (const int64_t recorded = s.recorded_key.exchange(-1); recorded >= 0) {
        if (recorded > 0 && !u.record_plugin.empty()) {
            AnvilControlValue v{recorded, 0.0, nullptr};
            report(s.control.set(u.record_plugin, u.record_setting, v));
        }
        u.record_plugin.clear();
    }
    // Recording a key ends with the panel (closed by its X or the badge): the
    // window procedure would take the next key pressed in the game for it.
    if (!s.panel_open.load() && s.recording_key.exchange(false)) u.record_plugin.clear();
    update_visible();
    settle_whats_new();
    settle_other_loader();
    // The badge is drawn over the menu itself, not over a loading screen that
    // a frame drawn from inside a save load shows (anvil-game says which).
    const MenuKind menu = badge_menu_now();
    const bool badge = menu != MenuKind::None;
    if (!s.visible.load() || (!badge && !content_visible())) {
        u.was_visible = false;
        // Nothing drawn: the window procedure passes every input to the game
        // (a panel closed just before a loading screen left want_keyboard set).
        s.want_mouse.store(false);
        s.want_keyboard.store(false);
        s.want_text.store(false);
        return;
    }
    if (!ensure_imgui(device) || !targets_back_buffer(device)) return;
    if (!u.was_visible) {
        // Input from while nothing was shown is stale, and so is a button held
        // when the overlay hid: its release went to the queue cleared here.
        ImGui::GetIO().ClearEventsQueue();
        ImGui::GetIO().ClearInputKeys();
        ImGui::GetIO().ClearInputMouse();
        u.was_visible = true;
    }
    merge_system_fonts();
    check_notes_fonts();
    ImGui_ImplDX9_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    try {
        draw_notices(frame_ms);
        if (badge) draw_badge(now, menu);
        draw_plugin_panels(now);
        if (s.panel_open.load()) draw_panel();
    } catch (...) {
        // A failed allocation in the drawing (the caller catches it): end the
        // frame here, or a colour, font or BeginDisabled() it left pushed stays
        // in force for every later frame (src/ui/frame_recovery.hpp).
        anvil::ui::end_failed_frame();
        throw;
    }
    ImGui::EndFrame();
    ImGui::Render();
    ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
    const ImGuiIO& io = ImGui::GetIO();
    s.want_mouse.store(io.WantCaptureMouse);
    s.want_keyboard.store(s.panel_open.load() && io.WantCaptureKeyboard);
    s.want_text.store(io.WantTextInput);
    update_visible();
}

void ui_invalidate(IDirect3DDevice9* device) {
    Ui& u = ui();
    if (u.dx9_device == device) {
        ImGui_ImplDX9_InvalidateDeviceObjects();
    }
}

void ui_release_device() {
    Ui& u = ui();
    if (u.dx9_device == nullptr) return;
    // ImGui_ImplDX9_Init took a reference; Shutdown releases it with the
    // device objects.
    ImGui_ImplDX9_Shutdown();
    u.dx9_device = nullptr;
}

bool ui_message(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (ImGui::GetCurrentContext() == nullptr || ui().win32_window != hwnd) return false;
    return ImGui_ImplWin32_WndProcHandler(hwnd, message, wparam, lparam) != 0;
}

void ui_flush_clipboard() {
    std::string text;
    {
        std::lock_guard lock(shared().mutex);
        Ui& u = ui();
        if (!u.copy_pending) return;
        text = std::move(u.copy);
        u.copy.clear();
        u.copy_pending = false;
    }
    const int chars = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (chars <= 0 || !OpenClipboard(nullptr)) return;
    EmptyClipboard();
    if (HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, static_cast<SIZE_T>(chars) * sizeof(wchar_t))) {
        if (auto* wide = static_cast<wchar_t*>(GlobalLock(memory))) {
            MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wide, chars);
            GlobalUnlock(memory);
            if (SetClipboardData(CF_UNICODETEXT, memory) == nullptr) GlobalFree(memory);
        } else {
            GlobalFree(memory);
        }
    }
    CloseClipboard();
}

void ui_capture_clipboard() {
    std::string text;
    if (OpenClipboard(nullptr)) {
        if (HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
            if (const auto* wide = static_cast<const wchar_t*>(GlobalLock(data))) {
                const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
                // In the window procedure: a clipboard too large to copy is
                // not pasted, and the clipboard is still closed.
                try {
                    if (bytes > 1) {
                        text.resize(static_cast<size_t>(bytes - 1));
                        WideCharToMultiByte(CP_UTF8, 0, wide, -1, text.data(), bytes, nullptr, nullptr);
                    }
                } catch (const std::bad_alloc&) {
                    text.clear();
                }
                GlobalUnlock(data);
            }
        }
        CloseClipboard();
    }
    std::lock_guard lock(shared().mutex);
    ui().paste = std::move(text);
}

}  // namespace overlay
