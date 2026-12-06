// The Manager's window around the page (docs/ui-design-system.md, "Shell"; Forge 2,
// docs/ui-forge-2.md §6.1): the system's title bar in Forge's colours, which follow
// the window's activity, the window's title with the running work first, and the
// taskbar button's progress. The title bar stays the system's; the app draws none.
#pragma once

#include <windows.h>

#include <string>
#include <string_view>

namespace anvil::manager::ui {

// Once, after the window is created: dark mode, round corners, the caption in
// `bg0` (the sidebar's colour) and the colours of an active window.
void style_caption(HWND window);

// On WM_NCACTIVATE: the border in `border` and the caption's text in `text` while
// the window is active, `line` and `text_dim` while it is not. Windows 10 ignores
// the attributes, so the bar keeps the system's dark colour there.
void caption_activity(HWND window, bool active);

// "Anvil Manager", or with the running work first: "Updating Anvil - Anvil Manager".
std::wstring window_title(std::wstring_view work);

// Sets the window's title for `work` ("" for none), only when it changed.
void set_window_work(HWND window, std::string_view work_utf8);

// The taskbar button's progress (ITaskbarList3): none, a share of the work done,
// or an error. Cheap to call every frame: it reaches the shell only on a change.
enum class TaskbarState { None, Normal, Error };
void set_taskbar_progress(HWND window, TaskbarState state, double done = 0.0);

}  // namespace anvil::manager::ui
