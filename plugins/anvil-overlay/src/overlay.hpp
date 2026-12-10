// anvil-overlay's state shared by the Direct3D 9 hooks and the window
// procedure (plugin.cpp) and the ImGui frame (ui.cpp).
#pragma once

#include "control_client.hpp"
#include "panels.hpp"

#include <anvil/anvil_game.h>
#include "update/updater_service.h"
#include <windows.h>
#include <d3d9.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>

namespace overlay {

struct Shared {
    ControlClient control;
    // The ImGui context and everything the UI keeps. The window procedure
    // takes it for input messages, the EndScene hook for a frame.
    std::recursive_mutex mutex;

    std::atomic<bool> panel_open{false};
    // An ImGui frame runs in each EndScene (the panel is open or a notice is
    // shown). While false and nothing is dirty, the hook only passes on.
    std::atomic<bool> visible{false};
    std::atomic<bool> dirty{false};  // the next EndScene re-evaluates what to show
    std::atomic<bool> start_ready{false};      // the game is ready: show the start notices
    std::atomic<bool> session_changed{false};  // rebuild the session notices
    std::atomic<bool> uses_game_plugin{false};
    // anvil-game's service when it reports the main menu (1.8.0 and later),
    // and the menu as its last event said.
    const AnvilGameService* game = nullptr;
    std::atomic<bool> main_menu{false};
    // The in-game menu (Esc in a campaign) as its last event said, when that
    // anvil-game reports it (1.29.0 and later, on a build with its symbol).
    bool reports_in_game_menu = false;
    std::atomic<bool> in_game_menu{false};
    // anvil-game's service of any version, for the clicks of plugins' panels.
    const AnvilGameService* game_work = nullptr;
    // The windows of plugins (anvil-overlay.panel).
    PanelStore panels;

    // Settings (settings.toml), updated by their callbacks.
    std::atomic<int64_t> panel_key{0};
    std::atomic<bool> menu_badge{true};
    std::atomic<bool> notifications{true};
    std::atomic<int64_t> notification_seconds{30};
    std::atomic<double> scale{1.0};
    // The release check (release.hpp): the `release_check` option (a
    // ReleaseConsent) and that setting's id, for the question's answer.
    std::atomic<int64_t> release_check{0};
    AnvilSetting release_check_setting = 0;
    std::atomic<bool> release_consent_changed{false};  // the next frame plans the check again
    std::atomic<bool> release_done{false};             // the worker thread has an answer
    // Anvil's own updates (updates.hpp): the `updates` option (an
    // UpdatesOption) and its id; anvil-update's service, looked up when the game
    // is ready (it loads after this early plugin); and that its status changed.
    std::atomic<int64_t> updates{0};
    AnvilSetting updates_setting = 0;
    std::atomic<bool> updates_changed{false};
    std::atomic<const AnvilUpdateService*> updater{nullptr};
    std::atomic<bool> updater_changed{false};
    // anvil/data/anvil-overlay/, and the plugin's own folder (whats-new.json), set at load.
    std::filesystem::path data_dir;
    std::filesystem::path plugin_dir;
    // "What's new" (design §15): its notice is on screen, so the window
    // procedure takes Esc to close it; and that it did.
    std::atomic<bool> whats_new_shown{false};
    std::atomic<bool> close_whats_new{false};

    // What ImGui wanted at the end of the last frame.
    std::atomic<bool> want_mouse{false};
    std::atomic<bool> want_keyboard{false};
    std::atomic<bool> want_text{false};
    // The settings editor waits for a key: the next key press is recorded.
    std::atomic<bool> recording_key{false};
    std::atomic<int64_t> recorded_key{-1};  // -1 none, 0 cancelled, else a key code

    // The device and window the overlay draws on.
    std::atomic<IDirect3DDevice9*> device{nullptr};
    std::atomic<HWND> window{nullptr};

    void mark_dirty() { dirty.store(true, std::memory_order_release); }
};

Shared& shared();

// ui.cpp, all under Shared::mutex.
// One frame on `device` (EndScene): re-evaluates when dirty, then draws the
// notices and the panel if anything is visible.
void ui_frame(IDirect3DDevice9* device);
// Before IDirect3DDevice9::Reset: drops the device objects ImGui holds.
void ui_invalidate(IDirect3DDevice9* device);
// Before the game creates a device: ImGui's DX9 backend lets go of the one it
// holds a reference to, so a device the game released is not kept alive into
// the next one. The next frame starts the backend on its device again.
void ui_release_device();
// Feeds a window message to ImGui when a frame runs; true when ImGui wants
// the message for itself (the game should not see it).
bool ui_message(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
// The clipboard work the last frame asked for, done outside the mutex.
void ui_flush_clipboard();
// Read on Ctrl+V on the window's thread, outside the mutex, for ImGui's paste.
void ui_capture_clipboard();

void log_info(const char* text);
void log_warning(const char* text);

// At load, before this start writes last-start.txt: whether Anvil ran here
// before. On a new install (it did not, and there is no record of what the
// player was told) records the running Anvil version, so
// that a start that never gets to the menu does not make the next one look
// like an update (design §15, "What's new after an update").
void whats_new_at_load();

}  // namespace overlay
