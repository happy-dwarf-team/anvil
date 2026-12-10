// The loader: version.dll of a versioned install (ADR 0026,
// docs/spec/versioned-install-v1.md).
//
// DllMain does the minimum: when the host process is eu4.exe, it overwrites
// the first 14 bytes of the executable's entry point with an absolute jump to
// LoaderEntry. The Windows loader finishes initializing all DLLs, then the
// main thread reaches the entry point and jumps here, outside the loader lock
// and before the game's C runtime starts. LoaderEntry restores the original
// entry bytes, chooses the version folder that starts (current.toml, with a
// rollback after two failed starts of a new version, or from one the team withdrew), loads its
// anvil_core.dll by full path, hands it the start, and continues into the
// game. In any other process, or when anything fails, the DLL is a pure proxy
// and the game starts without Anvil.
//
// It has no network code, no UI and no plugin logic, so that it rarely
// changes: the core and the standard plugins update in their folders.
#include "core/loader_abi.h"
#include "core/versions.hpp"

#include <windows.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>

namespace {

namespace fs = std::filesystem;
namespace versions = anvil::versions;

using EntryFn = int(__stdcall*)(void*);

uint8_t g_savedEntry[14] = {};
uint8_t* g_entry = nullptr;

bool is_game_process(const fs::path& exe) {
    std::wstring name = exe.filename().wstring();
    for (auto& c : name) c = static_cast<wchar_t>(towlower(c));
    if (name == L"eu4.exe") return true;
    wchar_t value[8] = {};
    return GetEnvironmentVariableW(L"ANVIL_ANY_EXE", value, 8) == 1 && value[0] == L'1';  // lab/testing
}

bool write_code(uint8_t* target, const uint8_t* bytes, size_t size) {
    DWORD old = 0;
    if (!VirtualProtect(target, size, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy(target, bytes, size);
    DWORD ignored = 0;
    VirtualProtect(target, size, old, &ignored);
    FlushInstructionCache(GetCurrentProcess(), target, size);
    return true;
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::string join(const std::vector<std::string>& lines) {
    std::string out;
    for (const std::string& line : lines) out += line + "\n";
    return out;
}

// When no core starts, the loader writes anvil.log itself, so the player and
// the Manager see why (the core writes it otherwise).
void write_own_log(const fs::path& anvil_dir, const std::vector<std::string>& lines) {
    std::ofstream out(anvil_dir / "anvil.log", std::ios::binary | std::ios::trunc);
    if (!out) return;
    out << "[anvil] loader " << ANVIL_VERSION << ": Anvil did not start\n";
    for (const std::string& line : lines) out << "[anvil] loader: " << line << "\n";
}

// Loads `dll`, checks it is a core this loader can start and calls it with
// the loader's choice. `folder` is the version folder, "" in the development
// layout. When it cannot, the loader writes anvil.log itself.
void start_core(const fs::path& game_dir, const fs::path& anvil_dir, const fs::path& dll, versions::Choice choice,
                const std::wstring& folder) {
    const std::string name = folder.empty() ? std::string(versions::kCoreDllName)
                                            : "anvil/versions/" + choice.version + "/" + versions::kCoreDllName;
    // By full path; its own imports are system DLLs, found from System32.
    HMODULE core = LoadLibraryExW(dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (core == nullptr) {
        choice.log.push_back("cannot load " + name + " (error " + std::to_string(GetLastError()) + ")");
        write_own_log(anvil_dir, choice.log);
        return;
    }
    const auto* min_abi = reinterpret_cast<const uint32_t*>(GetProcAddress(core, ANVIL_CORE_MIN_LOADER_ABI_EXPORT));
    const auto start = reinterpret_cast<anvil_core_start_fn>(GetProcAddress(core, ANVIL_CORE_START_EXPORT));
    if (min_abi == nullptr || start == nullptr) {
        choice.log.push_back(name + " is not an Anvil core");
        write_own_log(anvil_dir, choice.log);
        return;
    }
    if (*min_abi > ANVIL_LOADER_ABI) {
        choice.log.push_back("Anvil " + choice.version + " needs a newer version.dll (loader ABI " +
                             std::to_string(*min_abi) + ", this one has " + std::to_string(ANVIL_LOADER_ABI) +
                             "); Anvil Manager's repair installs it");
        write_own_log(anvil_dir, choice.log);
        return;
    }
    // The strings live until the process ends: the core may keep pointers.
    static std::wstring game_w, folder_w;
    static std::string version, from, log;
    game_w = game_dir.wstring();
    folder_w = folder;
    version = choice.version;
    from = choice.rolled_back_from;
    log = join(choice.log);
    static anvil_loader_info info{};
    info.size = sizeof(info);
    info.loader_abi = ANVIL_LOADER_ABI;
    info.loader_version = ANVIL_VERSION;
    info.game_dir = game_w.c_str();
    info.version_dir = folder_w.c_str();
    info.version = version.c_str();
    info.pending = choice.pending ? 1u : 0u;
    info.rolled_back = choice.rolled_back ? 1u : 0u;
    info.rolled_back_from = from.c_str();
    info.loader_log = log.c_str();
    const int code = start(&info);
    if (code != 0) {
        // The core refused the start (it logs why when it can): add the loader's word.
        std::ofstream out(anvil_dir / "anvil.log", std::ios::binary | std::ios::app);
        if (out) out << "[anvil] loader: " << name << " did not start (code " << code << "); the game runs without Anvil\n";
    }
}

// The start, at the game's entry point.
void start_anvil(const fs::path& game_dir) {
    const fs::path anvil_dir = game_dir / "anvil";
    std::error_code ec;
    if (!fs::is_directory(anvil_dir, ec)) return;  // no anvil/: a pure proxy, no files
    // The development layout: no anvil/versions, anvil_core.dll next to version.dll (a build's
    // Release folder copied as it is). The core starts in the layout before ADR 0026, with
    // the standard plugins in anvil/plugins and no version checks. The Manager never installs it.
    if (!fs::exists(anvil_dir / "versions", ec) && fs::is_regular_file(game_dir / versions::kCoreDll, ec)) {
        start_core(game_dir, anvil_dir, game_dir / versions::kCoreDll, versions::Choice{}, L"");
        return;
    }
    const fs::path current = versions::current_file(anvil_dir);
    const std::optional<versions::CurrentFile> file = versions::read_current(current);
    versions::Choice choice = versions::choose_version(file, versions::version_folders(anvil_dir),
        [&](const std::string& v) { return versions::check_at_start(versions::version_dir(anvil_dir, v), v); },
        versions::read_withdrawn(anvil_dir));
    if (choice.write) {
        // Without waiting: an updater that holds the folder writes current.toml itself; this start
        // then goes uncounted, and the next one decides again.
        const versions::FolderLock lock(game_dir, 0);
        std::string error;
        if (!lock.held()) {
            choice.log.push_back("anvil/versions/current.toml is not written: " +
                                 std::string(versions::kFolderBusyReason));
        } else if (!versions::write_current(current, choice.updated, error)) {
            choice.log.push_back("cannot write anvil/versions/current.toml: " + error +
                                 (choice.updated.pending ? "; the starts of a new version are not counted, so Anvil "
                                                           "cannot go back on its own in this folder (anvil#865)"
                                                         : ""));
        }
    }
    if (choice.version.empty()) {
        write_own_log(anvil_dir, choice.log);
        return;
    }
    const fs::path folder = versions::version_dir(anvil_dir, choice.version);
    start_core(game_dir, anvil_dir, folder / versions::kCoreDll, std::move(choice), folder.wstring());
}

}  // namespace

extern "C" int __stdcall AnvilLoaderEntry(void* parameter) {
    // Restore first, so the core, plugins and [[expect]] checks see the unmodified image.
    write_code(g_entry, g_savedEntry, sizeof(g_savedEntry));
    wchar_t path[MAX_PATH * 2] = {};
    const DWORD length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    if (length > 0 && length < std::size(path)) {
        try {
            start_anvil(fs::path(path).parent_path());
        } catch (...) {
            // Never take the game down: it starts without Anvil.
        }
    }
    return reinterpret_cast<EntryFn>(g_entry)(parameter);
}

namespace {

bool install_entry_hook() {
    auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
        nt->OptionalHeader.AddressOfEntryPoint == 0) {
        return false;
    }
    g_entry = base + nt->OptionalHeader.AddressOfEntryPoint;
    std::memcpy(g_savedEntry, g_entry, sizeof(g_savedEntry));
    uint8_t jump[14] = {0xFF, 0x25, 0, 0, 0, 0};  // jmp qword ptr [rip+0]; dq AnvilLoaderEntry
    const auto target = reinterpret_cast<uintptr_t>(&AnvilLoaderEntry);
    std::memcpy(jump + 6, &target, sizeof(target));
    return write_code(g_entry, jump, sizeof(jump));
}

}  // namespace

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(instance);  // the core's DllMain guards the game's threads
    wchar_t path[MAX_PATH * 2] = {};
    const DWORD length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    if (length == 0 || length >= std::size(path) || !is_game_process(path)) return TRUE;
    if (!install_entry_hook()) {
        // Without it the game starts without Anvil. Say so in anvil.log, with kernel32 calls only
        // (this runs under the loader lock).
        std::wstring log(path, length);
        const size_t slash = log.find_last_of(L"\\/");
        log = (slash == std::wstring::npos ? std::wstring() : log.substr(0, slash + 1)) + L"anvil\\anvil.log";
        const HANDLE h = CreateFileW(log.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                                     FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            static const char text[] = "[anvil] loader: cannot hook eu4.exe's entry point; the game starts without Anvil\n";
            DWORD written = 0;
            WriteFile(h, text, sizeof(text) - 1, &written, nullptr);
            CloseHandle(h);
        }
    }
    return TRUE;
}
