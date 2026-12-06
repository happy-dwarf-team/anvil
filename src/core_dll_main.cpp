// anvil_core.dll (ADR 0026): Anvil's core in a version folder,
// anvil/versions/<v>/. The loader (version.dll) loads it by full path at the
// game's entry point and calls anvil_core_start once; from then on it is what
// version.dll was before the version folders: the plugin loader, the change
// registry, the host table and crash capture.
//
// DllMain does what version.dll's DllMain did besides the entry hook, which
// stays in the loader: the thread guarantee for the game's threads
// (design §12) and the shutdown at DLL_PROCESS_DETACH.
#include "core/crash.hpp"
#include "core/loader_abi.h"
#include "core/runtime.hpp"
#include "core/versions.hpp"

#include <windows.h>

#include <cstring>
#include <filesystem>
#include <string>

namespace {

ULONG g_thread_guarantee = 0;  // crash::thread_guarantee() in the game; 0: threads keep the default

bool is_game_process() {
    wchar_t path[MAX_PATH * 2] = {};
    const DWORD length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    if (length == 0 || length >= std::size(path)) return false;
    std::wstring name = std::filesystem::path(path).filename().wstring();
    for (auto& c : name) c = static_cast<wchar_t>(towlower(c));
    if (name == L"eu4.exe") return true;
    wchar_t value[8] = {};
    return GetEnvironmentVariableW(L"ANVIL_ANY_EXE", value, 8) == 1 && value[0] == L'1';  // lab/testing
}

// A field of the loader's struct when its size covers it.
template <typename T>
T field(const anvil_loader_info* info, T anvil_loader_info::*member, size_t offset, T fallback) {
    return info->size >= offset + sizeof(T) ? info->*member : fallback;
}

}  // namespace

extern "C" {

__declspec(dllexport) extern const uint32_t anvil_core_min_loader_abi = anvil::versions::kCoreMinLoaderAbi;

__declspec(dllexport) int __cdecl anvil_core_start(const anvil_loader_info* info) {
    if (info == nullptr || info->size < offsetof(anvil_loader_info, version) + sizeof(info->version) ||
        info->game_dir == nullptr || info->version_dir == nullptr || info->version == nullptr) {
        return 1;
    }
    anvil::StartVersion version;
    version.version_dir = info->version_dir;
    version.version = info->version;
    version.pending = field(info, &anvil_loader_info::pending, offsetof(anvil_loader_info, pending), 0u) != 0;
    version.rolled_back =
        field(info, &anvil_loader_info::rolled_back, offsetof(anvil_loader_info, rolled_back), 0u) != 0;
    const char* from = field<const char*>(info, &anvil_loader_info::rolled_back_from,
                                          offsetof(anvil_loader_info, rolled_back_from), nullptr);
    if (from != nullptr) version.rolled_back_from = from;
    const char* log = field<const char*>(info, &anvil_loader_info::loader_log, offsetof(anvil_loader_info, loader_log),
                                         nullptr);
    if (log != nullptr) version.loader_log = log;
    anvil::startup(std::filesystem::path(info->game_dir), version);
    return 0;
}

}  // extern "C"

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_DETACH) {
        anvil::shutdown();  // unless the game's ExitProcess ran it already
        return TRUE;
    }
    if (reason == DLL_THREAD_ATTACH) {
        anvil::crash::guard_thread(g_thread_guarantee);
        return TRUE;
    }
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    if (!is_game_process()) {
        DisableThreadLibraryCalls(instance);
        return TRUE;
    }
    // Where the host's exception context does not fit in a default thread's
    // room after a stack overflow (AMX), the game's threads get a guarantee
    // as they start, so their overflow is reported too (design §12).
    // Elsewhere thread starts and exits do not call in.
    g_thread_guarantee = anvil::crash::thread_guarantee();
    if (g_thread_guarantee == 0) DisableThreadLibraryCalls(instance);
    return TRUE;
}
