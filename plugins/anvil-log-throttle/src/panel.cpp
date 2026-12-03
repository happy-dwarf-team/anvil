// The panel's events, its clicks and what they do outside the panel (open a
// link, copy, search). The rows come from errors_model.cpp.
//
// The panel's events and clicks run on the game's main thread (ADR 0019,
// anvil-game's run_on_main_thread), and so does the work a setting change or
// anvil.plugins_loaded queues (a setting's callback runs inside the overlay's
// own drawing, where it must not call the overlay back): it creates and shows
// the panel once Anvil has loaded every plugin (only an active plugin hears
// that event, so a plugin whose changes could not be enabled shows no panel).
// While the panel is shown the overlay sends a REFRESH once a second; the
// plugin then reads what changed in the table and hands over new rows. A
// hidden panel gets no events, and the plugin has no thread of its own.
//
// What reads the disk stays off the main thread: the files the messages name
// are looked up in the playset on a thread started for that lookup, which
// hands over the rows when it is done; a search and the opening of a link run
// on threads of their own. The files are read outside g_mutex, so a click
// never waits for them.
#include "panel.hpp"

#include <anvil/anvil_game.h>
#include <anvil/anvil_panel.h>

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "errors_model.hpp"
#include "playset.hpp"
#include "texts.hpp"

namespace log_throttle::panel {

namespace se = script_errors;

namespace {

constexpr std::uint32_t kRefreshMs = 1000;

const AnvilPanelService* g_panels = nullptr;
const AnvilGameService* g_game = nullptr;
Tally* g_tally = nullptr;
AnvilPanel* g_panel = nullptr;  // the main thread's

std::atomic<bool> g_on{false};
std::atomic<bool> g_queued{false};   // apply() is queued
std::atomic<bool> g_looking{false};  // a lookup thread runs
// anvil.plugins_loaded came: the plugin's changes are live. With g_on a
// Dekker pair (set_on stores g_on and reads g_active, the event stores
// g_active and reads g_on): both sides use sequentially consistent order, or
// each could miss the other's store and the panel would not show.
std::atomic<bool> g_active{false};
bool g_from_start = false;  // set at load

// The model and the view, for the events, the clicks and the threads.
std::mutex g_mutex;
se::Model& g_model = *new se::Model;  // kept for the process, like every pointer of a panel
se::View g_view;
bool g_dirty = true;
std::uint64_t g_version = 0;  // of the table, as far as the model has read it
std::vector<se::Layer> g_layers;
bool g_layers_read = false;

// Rows handed over one at a time, each built from the model as it is then, so
// the last set_rows always shows the latest model.
std::mutex g_publish;

se::Texts texts() { return se::Texts{se::lang_of(g_panels->language != nullptr ? g_panels->language() : "en")}; }

// The playset's layers, read once. Not under g_mutex: the files are read
// outside it, and two threads that both read them keep the first answer.
std::vector<se::Layer> layers() {
    {
        std::lock_guard lock(g_mutex);
        if (g_layers_read) return g_layers;
    }
    const std::filesystem::path user = se::user_dir();
    std::vector<se::Layer> read = se::playset_layers(user / L"dlc_load.json", user, se::game_dir());
    std::lock_guard lock(g_mutex);
    if (!g_layers_read) {
        g_layers = std::move(read);
        g_layers_read = true;
    }
    return g_layers;
}

// A message whose file is looked up in the playset, outside g_mutex.
struct Lookup {
    std::uint64_t index;
    std::string file;
    std::string resolved;
    std::string layer;
};

// Under g_mutex: the files the game names, looked up once, for the messages
// the panel can show with them.
std::vector<Lookup> wanted_locked() {
    std::vector<Lookup> out;
    const auto want = [&out](const se::Message& m) {
        if (m.resolve_tried || m.file.empty() || m.kind == se::Kind::files) return;
        out.push_back(Lookup{m.index, m.file, {}, {}});
    };
    for (std::uint64_t i = 0; i < g_model.size(); ++i) {
        const se::Message* m = g_model.message(i);
        if (m != nullptr && m->kind == se::Kind::located) want(*m);
    }
    for (const se::Message* m : g_model.item(g_view.selected)) {
        if (m->kind != se::Kind::located) want(*m);
    }
    return out;
}

// Off the main thread: reads the disk.
void resolve(std::vector<Lookup>& lookups) {
    const std::vector<se::Layer> found_in = layers();
    for (Lookup& l : lookups) se::resolve(found_in, l.file, l.resolved, l.layer);
    std::lock_guard lock(g_mutex);
    for (Lookup& l : lookups) {
        se::Message* m = g_model.message(l.index);
        if (m == nullptr || m->resolve_tried || m->file != l.file) continue;
        m->resolve_tried = true;
        m->resolved = std::move(l.resolved);
        m->layer = std::move(l.layer);
    }
}

// What changed in the table since the last read, into the model.
void read_table() {
    const TallyTotals totals = g_tally->totals();
    if (totals.version == g_version) return;
    std::vector<TallyRow> rows;
    std::uint64_t first = 0;
    std::lock_guard lock(g_mutex);
    for (;;) {
        rows.clear();
        first = g_tally->read(first, g_version, 4096, rows);
        for (const TallyRow& r : rows) {
            g_model.update(r.index, r.message->source, r.message->source_line, r.message->text, r.written, r.counted);
        }
        if (rows.size() < 4096) break;
    }
    g_version = totals.version;
    g_dirty = true;
}

// Any thread: the rows of the model as it is now.
void hand_over() {
    const se::Texts t = texts();
    std::lock_guard publishing(g_publish);
    std::vector<se::Row> rows;
    {
        std::lock_guard lock(g_mutex);
        const TallyTotals totals = g_tally->totals();
        rows = g_model.rows(g_view, se::Totals{totals.untracked, g_from_start}, t);
    }
    std::vector<AnvilPanelRow> out(rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        out[i].kind = rows[i].kind;
        out[i].label = rows[i].kind == se::kSeparator ? nullptr : rows[i].label.c_str();
        out[i].value = rows[i].has_value ? rows[i].value.c_str() : nullptr;
        out[i].id = rows[i].id;
        out[i].indent = rows[i].indent;
        out[i].state = rows[i].state ? 1u : 0u;
    }
    const AnvilResult r =
        g_panels->set_rows(g_panel, out.data(), static_cast<std::uint32_t>(out.size()), sizeof(AnvilPanelRow));
    if (r != ANVIL_OK) anvil::Host{}.warn("the script errors panel: set_rows failed ({}) for {} rows", static_cast<int>(r), out.size());
}

// The lookup thread: looks up until nothing is wanted, then hands over.
void look_up() {
    try {
        for (;;) {
            std::vector<Lookup> lookups;
            {
                std::lock_guard lock(g_mutex);
                lookups = wanted_locked();
            }
            if (lookups.empty()) break;
            resolve(lookups);
        }
        g_looking.store(false);
        hand_over();
    } catch (const std::exception&) {
        // A failed allocation: the next REFRESH or click tries again.
        g_looking.store(false);
        std::lock_guard lock(g_mutex);
        g_dirty = true;
    }
}

// On the main thread, after a change: the rows now, or after a lookup.
void publish() {
    {
        std::lock_guard lock(g_mutex);
        if (!g_dirty) return;
        g_dirty = false;
        if (!wanted_locked().empty()) {
            // A lookup thread that runs takes this want on its next pass, or
            // the next REFRESH starts one (g_dirty).
            if (g_looking.exchange(true)) {
                g_dirty = true;
                return;
            }
            try {
                std::thread(look_up).detach();
                return;
            } catch (const std::exception&) {
                g_looking.store(false);
                anvil::Host{}.warn("the script errors panel: cannot start a thread to look up its files");
            }
        }
    }
    hand_over();
}

// A search's or a link's thread: the new state, at once.
void hand_over_from_thread() {
    try {
        hand_over();
    } catch (const std::exception&) {
        // The next REFRESH shows it.
    }
}

// Under g_mutex, inside the overlay's call on the main thread: an exception
// must leave neither the callback nor a thread (which would end the game
// through std::terminate).
void open_link(const std::string& uri, const std::string& what) {
    anvil::Host{}.info("the script errors panel opens {}", uri);
    try {
        std::thread([uri, what] {
            try {
                const std::wstring w = se::path_of(uri).native();
                CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
                const auto r = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
                CoUninitialize();
                std::lock_guard lock(g_mutex);
                g_view.note = r > 32 ? texts().f("Opened {0}", {what}) : texts().f("No program opened {0}.", {what});
                g_dirty = true;
            } catch (const std::exception&) {
                // A failed allocation: the note stays as it was.
            }
            hand_over_from_thread();
        }).detach();
    } catch (const std::exception&) {
        anvil::Host{}.warn("the script errors panel: cannot start a thread to open {}", uri);
    }
}

void copy_text(const std::string& text) {
    const std::wstring w = se::path_of(text).native();
    if (!OpenClipboard(nullptr)) return;
    EmptyClipboard();
    if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t)); mem != nullptr) {
        if (void* locked = GlobalLock(mem)) {
            std::memcpy(locked, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(mem);
            if (SetClipboardData(CF_UNICODETEXT, mem) == nullptr) GlobalFree(mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

std::string file_line(const std::string& path, int line) { return line > 0 ? path + ":" + std::to_string(line) : path; }

// False when the thread cannot start; the caller holds g_mutex.
bool start_search(std::uint64_t key, std::string token, se::FindIn in) {
    try {
        std::thread([key, token = std::move(token), in] {
            try {
                const std::vector<se::Layer> found_in = layers();
                const auto start = std::chrono::steady_clock::now();
                se::Search found = se::search(found_in, token, in);
                const auto ms = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
                anvil::Host{}.info("the script errors panel: '{}' has {} uses in {} files ({} ms)", token, found.total, found.files, ms);
                std::lock_guard lock(g_mutex);
                const std::vector<se::Message*> item = g_model.item(key);
                if (!item.empty()) {
                    se::Message& m = *item.front();
                    m.hits = std::move(found.hits);
                    m.hit_total = found.total;
                    m.hit_files = found.files;
                    m.search_ms = ms;
                    m.search = 2;
                }
                g_dirty = true;
            } catch (const std::exception&) {
                // A failed allocation: the search can be started again.
                try {
                    std::lock_guard lock(g_mutex);
                    for (se::Message* m : g_model.item(key)) m->search = 0;
                    g_dirty = true;
                } catch (const std::exception&) {
                }
            }
            hand_over_from_thread();
        }).detach();
        return true;
    } catch (const std::exception&) {
        anvil::Host{}.warn("the script errors panel: cannot start a thread to search for '{}'", token);
        return false;
    }
}

void click(std::uint64_t id) {
    std::lock_guard lock(g_mutex);
    g_dirty = true;
    if (g_model.apply_click(g_view, id)) return;
    const std::vector<se::Message*> item = g_model.item(g_view.selected);
    if (item.empty()) return;
    se::Message& m = *item.front();
    switch (se::action_of(id)) {
    case se::Action::open:
        if (!m.resolved.empty()) open_link(se::vscode_uri(m.resolved, m.line), file_line(m.file, m.line));
        break;
    case se::Action::copy:
        if (!m.resolved.empty()) {
            const std::string text = file_line(m.resolved, m.line);
            copy_text(text);
            g_view.note = texts().f("Copied {0}", {text});
        }
        break;
    case se::Action::open_hit:
        if (const std::uint64_t h = se::arg_of(id); h < m.hits.size()) {
            open_link(se::vscode_uri(m.hits[h].abs, m.hits[h].line), file_line(m.hits[h].rel, m.hits[h].line));
        }
        break;
    case se::Action::find:
        if (m.search == 0 && !m.find.empty()) {
            m.search = 1;
            if (!start_search(g_view.selected, m.find, m.find_in)) m.search = 0;
        }
        break;
    default:
        break;
    }
}

// The overlay calls these through C pointers on the main thread, after a
// frame: no exception may leave them (the click or event is then lost, not
// the game).
void on_click(void*, std::uint64_t id) {
    try {
        click(id);
        publish();
    } catch (...) {
    }
}

void on_event(void*, const AnvilPanelEvent* e) {
    try {
        switch (e->kind) {
        case ANVIL_PANEL_EVENT_SHOWN:
            {
                std::lock_guard lock(g_mutex);
                g_dirty = true;  // the language may have changed while it was hidden
            }
            read_table();
            publish();
            break;
        case ANVIL_PANEL_EVENT_REFRESH:
            read_table();
            publish();
            break;
        case ANVIL_PANEL_EVENT_CHANGED: {
            bool changed = false;
            {
                std::lock_guard lock(g_mutex);
                changed = se::Model::apply_change(g_view, e->id, e->state != 0);
                if (changed) g_dirty = true;
            }
            if (changed) publish();
            break;
        }
        default: break;  // HIDDEN: nothing runs until it shows again
        }
    } catch (...) {
        try {
            std::lock_guard lock(g_mutex);
            g_dirty = true;
        } catch (...) {
        }
    }
}

// Work on the main thread: the panel follows the setting.
void apply(void*) {
    g_queued.store(false);
    try {
        if (!g_on.load()) {
            if (g_panel != nullptr && g_panels->shown(g_panel)) g_panels->show(g_panel, 0);
            return;
        }
        if (g_panel == nullptr) {
            if (g_panels->create(texts()("Script errors"), &g_panel) != ANVIL_OK) {
                anvil::Host{}.warn("the script errors panel: the overlay has no room for another panel");
                g_panel = nullptr;
                return;
            }
            g_panels->on_click(g_panel, &on_click, nullptr);
            g_panels->set_refresh(g_panel, kRefreshMs);
            if (g_panels->on_event(g_panel, &on_event, nullptr) != ANVIL_OK) {
                anvil::Host{}.warn("the script errors panel: the overlay sends it no events");
            }
        }
        g_panels->show(g_panel, 1);
    } catch (...) {
    }
}

void queue_apply() {
    if (!g_active.load() || g_queued.exchange(true)) return;
    if (g_game->run_on_main_thread(&apply, nullptr) != ANVIL_OK) {
        g_queued.store(false);
        anvil::Host{}.warn("the script errors panel: cannot queue work on the main thread");
    }
}

}  // namespace

void load(const anvil::Host& host, Tally& tally, bool on) {
    g_tally = &tally;
    g_panels = host.service<AnvilPanelService>(ANVIL_PANEL_SERVICE, ANVIL_PANEL_SERVICE_VERSION);
    g_game = host.service<AnvilGameService>(ANVIL_GAME_SERVICE, ANVIL_GAME_SERVICE_VERSION);
    if (g_panels == nullptr || !ANVIL_PANEL_HAS(g_panels, set_refresh) || g_game == nullptr) {
        g_panels = nullptr;
        host.info("no anvil-overlay.panel with events or no anvil-game: the script errors panel is not available");
        return;
    }
    // Only an active plugin hears this: when its changes cannot be enabled, Anvil
    // drops the subscription with them and no panel is shown.
    host.subscribe(ANVIL_EVENT_PLUGINS_LOADED, [](std::string_view, const void*) {
        g_active.store(true);
        if (g_on.load()) queue_apply();
    });
    if (!on) return;
    tally.keep(GetTickCount64());
    g_from_start = true;
    g_on.store(true);
    host.info("the script errors panel is on: it counts every message of the throttled logs from now on");
}

void set_on(bool on) {
    if (g_panels == nullptr) return;
    if (on) g_tally->keep(GetTickCount64());
    g_on.store(on);
    queue_apply();
}

}  // namespace log_throttle::panel
