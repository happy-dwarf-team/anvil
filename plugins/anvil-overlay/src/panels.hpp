// The windows of plugins (anvil-overlay.panel, include/anvil/anvil_panel.h): what
// plugins hand over, kept for the frame that draws it, and the events the
// panels send (ADR 0019). No ImGui here.
#pragma once

#include <anvil/anvil_game.h>
#include <anvil/anvil_panel.h>

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

// What a plugin holds is this, by another name: the header's type stays opaque.
struct AnvilPanel {
    struct Row {
        std::uint32_t kind = 0;
        std::string label;
        std::string value;
        bool has_value = false;
        std::uint64_t id = 0;
        std::uint32_t color = 0;   // ANVIL_PANEL_SWATCH: 0x00RRGGBB
        std::uint32_t indent = 0;  // steps, 0 to ANVIL_PANEL_MAX_INDENT
        bool state = false;        // a heading open, a checkbox ticked, a header row
        std::vector<std::string> cells;  // ANVIL_PANEL_COLUMNS: after `label`
    };
    std::uint32_t index = 0;
    std::string title;
    std::vector<Row> rows;
    bool shown = false;
    AnvilPanelClick click = nullptr;
    void* context = nullptr;

    // Events (ADR 0019).
    AnvilPanelEventHandler event = nullptr;
    void* event_context = nullptr;
    bool told_shown = false;     // the state SHOWN or HIDDEN last told the handler
    bool sync_queued = false;    // work that tells it is queued
    std::uint32_t refresh_ms = 0;
    bool refresh_started = false;    // a frame drew it since SHOWN
    std::uint64_t refresh_from = 0;  // ms: that frame, or the last REFRESH queued
    bool refresh_queued = false;
};

namespace overlay {

inline constexpr std::uint32_t kMaxPanels = 64;
inline constexpr std::uint32_t kMaxRows = 1024;
inline constexpr std::size_t kMaxText = 4096;
inline constexpr std::uint32_t kMinRefreshMs = 100;
inline constexpr std::uint32_t kMaxRefreshMs = 3600000;

// Whether a text holds a character of Chinese, Japanese or Korean, which the
// overlay's Latin font does not have.
bool has_cjk(std::string_view utf8);

// anvil-game's run_on_main_thread, or a stand-in in the tests.
using PostWork = AnvilResult (*)(AnvilGameWork work, void* context);

class PanelStore {
public:
    AnvilResult create(const char* title, AnvilPanel** out);
    AnvilResult set_rows(AnvilPanel* panel, const AnvilPanelRow* rows, std::uint32_t count, std::uint32_t row_size);
    AnvilResult on_click(AnvilPanel* panel, AnvilPanelClick click, void* context);
    AnvilResult show(AnvilPanel* panel, bool shown);
    bool shown(const AnvilPanel* panel) const;
    AnvilResult on_event(AnvilPanel* panel, AnvilPanelEventHandler handler, void* context);
    AnvilResult set_refresh(AnvilPanel* panel, std::uint32_t interval_ms);

    // Where events go to run on the game's main thread; without it on_event
    // answers ANVIL_ERROR_UNSUPPORTED. Set once, before the service is
    // registered.
    void set_post(PostWork post) { post_ = post; }

    // Any panel is shown: a frame is needed.
    bool any_shown() const { return shown_count_.load(std::memory_order_acquire) != 0; }
    // Some text so far had a character the system fonts must draw.
    bool wants_cjk() const { return wants_cjk_.load(std::memory_order_acquire); }

    // The frame's way in: `visit` gets every panel, under the store's lock.
    template <class Visit>
    void each(Visit&& visit) {
        std::lock_guard lock(mutex_);
        for (AnvilPanel& p : panels_) visit(p);
    }
    // A panel the frame closed or showed, under `each`.
    void set_shown_locked(AnvilPanel& panel, bool shown);
    // The frame drew `panel` at `now_ms`, under `each`: a REFRESH may be due.
    void drew_locked(AnvilPanel& panel, std::uint64_t now_ms);
    // The player flipped the state of row `row` (a heading or a checkbox),
    // under `each`: the copy follows at once and CHANGED goes to the plugin.
    void flip_locked(AnvilPanel& panel, std::size_t row);

    // A click's handler, read at the moment it runs.
    void deliver(const AnvilPanel* panel, std::uint64_t id) const;

private:
    struct Work;
    static void run_work(void* context);

    bool known(const AnvilPanel* panel) const;
    // Queues `work` on the main thread; false (and `work` freed) when it cannot.
    bool post_locked(Work* work);
    // Queues the work that tells the handler whether the panel is shown.
    void sync_locked(AnvilPanel& panel);
    void run(const Work& work);

    mutable std::mutex mutex_;
    std::deque<AnvilPanel> panels_;  // a deque: nothing moves, and a panel lives for the process
    std::atomic<std::uint32_t> shown_count_{0};
    std::atomic<bool> wants_cjk_{false};
    PostWork post_ = nullptr;
};

}  // namespace overlay
