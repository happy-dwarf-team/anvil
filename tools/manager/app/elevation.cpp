#include "elevation.hpp"

#include "core/log.hpp"
#include "files.hpp"
#include "platform.hpp"

#include <objbase.h>
#include <shellapi.h>

#include <atomic>

namespace anvil::manager {
namespace {

namespace fs = std::filesystem;

// After an elevated uninstall that left <game>/AnvilManager.exe running (as
// AnvilManager.removed-<pid>-<n>.exe by now): the elevated copy may remove it,
// the Manager that runs it may not, so Windows removes it at its next restart
// (MoveFileEx needs administrator rights for that).
bool remove_at_restart(const fs::path& exe) {
    return MoveFileExW(exe.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT) != FALSE;
}

// A folder of its own in the temporary folder: AnvilManager-step-<pid>-<n>.
fs::path fresh_step_folder(std::string& error) {
    static std::atomic<unsigned> counter{0};
    wchar_t temp[MAX_PATH + 1] = {};
    if (GetTempPathW(MAX_PATH + 1, temp) == 0) {
        error = "no temporary folder";
        return {};
    }
    for (int attempt = 0; attempt < 100; ++attempt) {
        const fs::path folder = fs::path(temp) / (L"AnvilManager-step-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                                  std::to_wstring(counter++));
        if (CreateDirectoryW(folder.c_str(), nullptr)) return folder;
        if (GetLastError() != ERROR_ALREADY_EXISTS) break;
    }
    error = "cannot create a folder for the step (error " + std::to_string(GetLastError()) + ")";
    return {};
}

}  // namespace

ElevatedRun run_elevated(HWND owner, const ElevatedStep& step, const std::vector<uint8_t>& zip) {
    ElevatedRun run;
    const fs::path folder = fresh_step_folder(run.error);
    if (folder.empty()) return run;
    const std::string sha256 = write_step_request(folder, step, &zip, run.error);
    if (!sha256.empty()) {
        // ShellExecuteEx wants COM on its thread; this one is a worker of its own.
        const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
        const fs::path exe = own_exe_path();
        const std::wstring parameters = L"--elevated-step \"" + folder.wstring() + L"\" " + widen(sha256);
        SHELLEXECUTEINFOW info{sizeof(info)};
        info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
        info.hwnd = owner;
        info.lpVerb = L"runas";
        info.lpFile = exe.c_str();
        info.lpParameters = parameters.c_str();
        info.nShow = SW_HIDE;
        if (!ShellExecuteExW(&info)) {
            const DWORD code = GetLastError();
            run.cancelled = code == ERROR_CANCELLED;
            if (!run.cancelled) run.error = "Windows did not start it (error " + std::to_string(code) + ")";
        } else if (info.hProcess == nullptr) {
            run.error = "Windows started it without a process to wait for";
        } else {
            WaitForSingleObject(info.hProcess, INFINITE);
            CloseHandle(info.hProcess);
            run.result = read_step_result(folder, run.error);
        }
        if (com) CoUninitialize();
    }
    remove_tree(folder);
    return run;
}

int run_elevated_step_command(const fs::path& folder, const std::wstring& sha256) {
    ElevatedResult result;
    std::string error;
    if (const auto step = read_step_request(folder, narrow(sha256), error)) {
        if (std::optional<Package> package = load_embedded_package(error)) {
            result = run_step(*step, folder, *package, own_exe_path(), remove_at_restart);
        } else {
            result.error = error;
        }
    } else {
        result.error = error;
    }
    std::string write_error;
    if (!write_step_result(folder, result, write_error)) return 2;
    return result.ok ? 0 : 1;
}

}  // namespace anvil::manager
