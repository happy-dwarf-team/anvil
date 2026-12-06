// A stand-in for eu4.exe in the loader's end-to-end test (loader_tests.cpp):
// it imports version.dll, so Windows loads the loader from this program's
// folder before its entry point, as it does for the game. With ANVIL_ANY_EXE=1
// the loader hooks this entry point and loads the version folder's core.
// It prints whether anvil_core.dll was loaded and from where.
#include <windows.h>

#include <cstdio>

int wmain() {
    // A real import of version.dll (the loader forwards it to the system's).
    DWORD handle = 0;
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const DWORD size = GetFileVersionInfoSizeW(self, &handle);
    wchar_t core[MAX_PATH] = {};
    const HMODULE module = GetModuleHandleW(L"anvil_core.dll");
    if (module != nullptr) GetModuleFileNameW(module, core, MAX_PATH);
    std::wprintf(L"version_info_size %lu\ncore %ls\n", size, module != nullptr ? core : L"(none)");
    // anvil.log is written by threads of the core: let the start finish.
    if (module != nullptr) Sleep(500);
    return 0;
}
