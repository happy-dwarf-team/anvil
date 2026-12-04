// The window and its reads.
//
// Everything here runs on the game's main thread, the only place
// anvil-game.world may be read: the panel's events and clicks (ADR 0019) and
// the work a setting change queues (anvil-game's run_on_main_thread; a
// setting's callback runs inside the overlay's own drawing, where it must not
// call the overlay back). While the window is shown the overlay sends a REFRESH
// once a second; the plugin then asks for the date, the session, the province
// view and the player, a few calls, and reads everything again only when one
// of them changed, the window was opened (SHOWN), or the player clicked
// Refresh. A hidden window gets no events: the plugin has no thread, and
// nothing of it runs on the main thread or in any frame.
#include "panel.hpp"

#include <anvil/anvil_game.h>
#include <anvil/anvil_panel.h>

#include <atomic>
#include <vector>

#include "rows.hpp"
#include "snapshot.hpp"
#include "texts.hpp"

namespace anvil_inspector::panel {

namespace {

constexpr std::uint32_t kRefreshMs = 1000;

const AnvilPanelService* g_panels = nullptr;
const AnvilGameService* g_game = nullptr;
const AnvilGameWorldService* g_world = nullptr;  // NULL on a build without it

std::atomic<bool> g_on{false};
std::atomic<bool> g_queued{false};  // apply() is queued

// The main thread's.
AnvilPanel* g_panel = nullptr;
Snapshot g_snapshot;
Key g_key;
bool g_read = false;
View g_view;

Texts texts() { return Texts{lang_of(g_panels->language != nullptr ? g_panels->language() : "en")}; }

void publish() {
    const std::vector<Row> rows_now = rows(g_snapshot, g_view, texts());
    std::vector<AnvilPanelRow> out(rows_now.size());
    for (std::size_t i = 0; i < rows_now.size(); ++i) {
        out[i].kind = rows_now[i].kind;
        out[i].label = rows_now[i].kind == kSeparator ? nullptr : rows_now[i].label.c_str();
        out[i].value = rows_now[i].has_value ? rows_now[i].value.c_str() : nullptr;
        out[i].id = rows_now[i].id;
        out[i].indent = rows_now[i].indent;
        out[i].state = rows_now[i].open ? 1u : 0u;
    }
    const AnvilResult r =
        g_panels->set_rows(g_panel, out.data(), static_cast<std::uint32_t>(out.size()), sizeof(AnvilPanelRow));
    if (r != ANVIL_OK) anvil::Host{}.warn("the inspector: set_rows failed ({}) for {} rows", static_cast<int>(r), out.size());
}

// Reads the game again when the key changed, or always with `force`.
void read(bool force) {
    const Key key = key_of(*g_game, g_world);
    if (!force && g_read && key == g_key) return;
    g_snapshot = read_snapshot(*g_game, g_world);
    g_key = key;
    g_read = true;
    publish();
}

// The overlay calls these through C pointers on the main thread, after a
// frame: no exception may leave them (a failed allocation loses that event or
// click, not the game; the next REFRESH reads again).
void on_event(void*, const AnvilPanelEvent* e) {
    try {
        switch (e->kind) {
        case ANVIL_PANEL_EVENT_SHOWN: read(true); break;  // opened, also from the Status tab
        case ANVIL_PANEL_EVENT_REFRESH: read(false); break;
        case ANVIL_PANEL_EVENT_CHANGED:
            if (apply_change(g_view, e->id, e->state != 0)) publish();
            break;
        default: break;  // HIDDEN: nothing runs until it shows again
        }
    } catch (...) {
        g_read = false;
    }
}

void on_click(void*, std::uint64_t id) {
    try {
        if (action_of(id) == Action::refresh) read(true);
    } catch (...) {
        g_read = false;
    }
}

// Work on the main thread: the window follows the setting.
void apply(void*) {
    g_queued.store(false, std::memory_order_release);
    if (!g_on.load(std::memory_order_acquire)) {
        if (g_panel != nullptr && g_panels->shown(g_panel)) g_panels->show(g_panel, 0);
        return;
    }
    if (g_panel == nullptr) {
        if (g_panels->create(texts()("Inspector"), &g_panel) != ANVIL_OK) {
            anvil::Host{}.warn("the inspector: the overlay has no room for another panel");
            g_panel = nullptr;
            return;
        }
        g_panels->on_click(g_panel, &on_click, nullptr);
        g_panels->set_refresh(g_panel, kRefreshMs);
        if (g_panels->on_event(g_panel, &on_event, nullptr) != ANVIL_OK) {
            anvil::Host{}.warn("the inspector: the overlay sends it no events");
        }
    }
    g_panels->show(g_panel, 1);
}

void queue_apply() {
    if (g_queued.exchange(true)) return;
    if (g_game->run_on_main_thread(&apply, nullptr) != ANVIL_OK) {
        g_queued.store(false);
        anvil::Host{}.warn("the inspector: cannot queue work on the main thread");
    }
}

}  // namespace

void load(const anvil::Host& host, bool on) {
    g_panels = host.service<AnvilPanelService>(ANVIL_PANEL_SERVICE, ANVIL_PANEL_SERVICE_VERSION);
    g_game = host.service<AnvilGameService>(ANVIL_GAME_SERVICE, ANVIL_GAME_SERVICE_VERSION);
    g_world = host.service<AnvilGameWorldService>(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION);
    if (g_panels == nullptr || !ANVIL_PANEL_HAS(g_panels, set_refresh) || g_game == nullptr ||
        !ANVIL_GAME_HAS(g_game, date)) {
        g_panels = nullptr;
        host.info("no anvil-overlay.panel with events or no anvil-game with dates: the inspector is not available");
        return;
    }
    if (g_world == nullptr) host.info("no anvil-game.world on this build: the inspector shows only the date");
    if (!on) return;
    g_on.store(true);
    queue_apply();
    host.info("the inspector is on");
}

void set_on(bool on) {
    if (g_panels == nullptr) return;
    g_on.store(on, std::memory_order_release);
    queue_apply();
}

}  // namespace anvil_inspector::panel
