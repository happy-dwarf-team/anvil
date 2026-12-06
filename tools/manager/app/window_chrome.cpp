#include "window_chrome.hpp"

#include "core/log.hpp"

#include <dwmapi.h>
#include <objbase.h>
#include <shobjidl.h>

#include <algorithm>
#include <cmath>

namespace anvil::manager::ui {
namespace {

// DWMWINDOWATTRIBUTE values, named here so the build does not need a newer SDK.
constexpr DWORD kDarkMode = 20, kCorners = 33, kBorderColor = 34, kCaptionColor = 35, kTextColor = 36;

// Forge 2's colours as COLORREF (src/ui/imgui_colors.hpp).
constexpr COLORREF kBg0 = RGB(0x0b, 0x0a, 0x09);
constexpr COLORREF kText = RGB(0xec, 0xe8, 0xe1);
constexpr COLORREF kTextDim = RGB(0xa1, 0x9b, 0x92);
constexpr COLORREF kBorder = RGB(0x62, 0x5c, 0x54);
constexpr COLORREF kLine = RGB(0x3d, 0x38, 0x33);

// The taskbar's interface, made on first use and kept for the process.
ITaskbarList3* taskbar() {
    static ITaskbarList3* list = [] {
        ITaskbarList3* made = nullptr;
        if (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&made)))) return made;
        if (FAILED(made->HrInit())) {
            made->Release();
            made = nullptr;
        }
        return made;
    }();
    return list;
}

}  // namespace

void style_caption(HWND window) {
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(window, kDarkMode, &dark, sizeof(dark));
    const int round = 2;  // DWMWCP_ROUND
    DwmSetWindowAttribute(window, kCorners, &round, sizeof(round));
    DwmSetWindowAttribute(window, kCaptionColor, &kBg0, sizeof(kBg0));
    caption_activity(window, true);
}

void caption_activity(HWND window, bool active) {
    const COLORREF border = active ? kBorder : kLine;
    const COLORREF text = active ? kText : kTextDim;
    DwmSetWindowAttribute(window, kBorderColor, &border, sizeof(border));
    DwmSetWindowAttribute(window, kTextColor, &text, sizeof(text));
}

std::wstring window_title(std::wstring_view work) {
    constexpr std::wstring_view kName = L"Anvil Manager";
    if (work.empty()) return std::wstring(kName);
    return std::wstring(work) + L" - " + std::wstring(kName);
}

void set_window_work(HWND window, std::string_view work_utf8) {
    static std::string shown = "\x01";  // never a real work, so the first call sets the title
    if (work_utf8 == shown) return;
    shown = std::string(work_utf8);
    SetWindowTextW(window, window_title(::anvil::widen(shown)).c_str());
}

void set_taskbar_progress(HWND window, TaskbarState state, double done) {
    // Thousandths are as fine as a taskbar button shows.
    const ULONGLONG completed = static_cast<ULONGLONG>(std::lround(std::clamp(done, 0.0, 1.0) * 1000.0));
    static TaskbarState last_state = TaskbarState::None;
    static ULONGLONG last_completed = 0;
    if (state == last_state && (state == TaskbarState::None || completed == last_completed)) return;
    ITaskbarList3* list = taskbar();
    if (list == nullptr) return;
    // Kept only once the shell took it, so a failed call (no button yet, Explorer restarting) is tried again.
    HRESULT result = S_OK;
    switch (state) {
        case TaskbarState::None: result = list->SetProgressState(window, TBPF_NOPROGRESS); break;
        case TaskbarState::Normal: result = list->SetProgressState(window, TBPF_NORMAL); break;
        case TaskbarState::Error: result = list->SetProgressState(window, TBPF_ERROR); break;
    }
    if (SUCCEEDED(result) && state != TaskbarState::None) result = list->SetProgressValue(window, completed, 1000);
    if (FAILED(result)) return;
    last_state = state;
    last_completed = completed;
}

}  // namespace anvil::manager::ui
