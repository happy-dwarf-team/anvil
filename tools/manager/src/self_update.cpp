#include "self_update.hpp"

#include "core/versions.hpp"

#include <cctype>
#include <thread>

namespace anvil::manager {
namespace {

namespace fs = std::filesystem;

std::string utf8(const fs::path& path) {
    const auto u8 = path.u8string();
    return std::string(u8.begin(), u8.end());
}

bool same_hex(std::string_view a, std::string_view b) {
    if (a.size() != b.size() || a.empty()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    }
    return true;
}

bool exists(const fs::path& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::wstring widen(std::string_view text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

// One argument as CommandLineToArgvW reads it back.
std::wstring quoted(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    size_t backslashes = 0;
    for (const wchar_t c : arg) {
        if (c == L'\\') {
            ++backslashes;
            continue;
        }
        if (c == L'"') out.append(backslashes * 2 + 1, L'\\');
        else out.append(backslashes, L'\\');
        backslashes = 0;
        out += c;
    }
    out.append(backslashes * 2, L'\\');
    return out + L"\"";
}

// Starts `exe` from where it is; the downloaded copy is hashed right before.
Relaunch start_downloaded(Relaunch r, const fs::path& downloaded, std::string_view sha256, const std::wstring& arguments,
                          const Launch& launch) {
    if (!same_hex(versions::sha256_file(downloaded), sha256)) {
        r.error = "the downloaded Manager changed after its check; nothing was started";
        return r;
    }
    if (const DWORD code = launch(downloaded, arguments); code != 0) {
        r.error = "cannot start " + utf8(downloaded);
        r.win32 = code;
        return r;
    }
    r.ok = true;
    r.started = downloaded;
    r.log.push_back("started the new Manager from " + utf8(downloaded));
    return r;
}

}  // namespace

ManagerUpdateCheck check_manager_update(const update::Fetch& fetch, int64_t seen, std::string_view running_version) {
    ManagerUpdateCheck out;
    update::PinFetch fetched = update::fetch_pin(fetch, update::PinTrust::FromMain, seen);
    out.log = fetched.log;
    out.sequence = fetched.sequence;
    if (!fetched.ok()) {
        static_cast<update::Outcome&>(out) = static_cast<const update::Outcome&>(fetched);
        return out;
    }
    out.pin = std::move(fetched.pin);
    // The player asked: a declined version is offered too (spec §8).
    out.newer = out.pin && update::pin_is_newer(*out.pin, running_version, {});
    return out;
}

ManagerDownload download_manager(const update::Fetch& fetch, const update::Pin& pin, const fs::path& dir,
                                 const update::Progress& progress, const update::Cancelled& cancelled) {
    ManagerDownload out;
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::string name = "AnvilManager-" + pin.version + ".exe";
    update::DownloadResult got = update::download(fetch, pin.manager, dir, name, progress, cancelled);
    out.log = std::move(got.log);
    out.file = got.file;
    static_cast<update::Outcome&>(out) = static_cast<const update::Outcome&>(got);
    return out;
}

Launch launch_process() {
    return [](const fs::path& exe, const std::wstring& arguments) -> DWORD {
        std::wstring command = quoted(exe.wstring()) + (arguments.empty() ? L"" : L" " + arguments);
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION process{};
        const fs::path folder = exe.parent_path();
        if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, folder.c_str(), &startup,
                            &process)) {
            return GetLastError();
        }
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return 0;
    };
}

std::wstring relaunch_arguments(std::string_view old_version, const fs::path& game_dir) {
    std::wstring out = L"--updated-from " + quoted(widen(old_version));
    if (!game_dir.empty()) out += L" --game " + quoted(game_dir.wstring());
    return out;
}

Relaunch replace_and_relaunch(const fs::path& running_exe, const fs::path& downloaded, std::string_view sha256,
                              std::string_view old_version, const fs::path& game_dir, const Launch& launch) {
    Relaunch r;
    const std::wstring arguments = relaunch_arguments(old_version, game_dir);
    if (!same_hex(versions::sha256_file(downloaded), sha256)) {
        r.error = "the downloaded Manager does not have the pinned SHA-256; nothing was started";
        return r;
    }
    const fs::path old = running_exe.parent_path() / kOldManagerName;
    // An old copy from an earlier update goes first; when it cannot, the folder keeps this one.
    if (exists(old) && !DeleteFileW(old.c_str())) {
        r.log.push_back("cannot remove " + utf8(old) + " (error " + std::to_string(GetLastError()) +
                        "); the new Manager starts from where it was downloaded");
        return start_downloaded(std::move(r), downloaded, sha256, arguments, launch);
    }
    // A running exe may be renamed, not replaced.
    if (!MoveFileExW(running_exe.c_str(), old.c_str(), MOVEFILE_WRITE_THROUGH)) {
        r.log.push_back("cannot rename " + utf8(running_exe) + " (error " + std::to_string(GetLastError()) +
                        "); the new Manager starts from where it was downloaded");
        return start_downloaded(std::move(r), downloaded, sha256, arguments, launch);
    }
    const auto put_back = [&](bool new_in_place) {
        if (new_in_place) MoveFileExW(running_exe.c_str(), downloaded.c_str(), MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH);
        MoveFileExW(old.c_str(), running_exe.c_str(), MOVEFILE_WRITE_THROUGH);
    };
    if (!MoveFileExW(downloaded.c_str(), running_exe.c_str(), MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        put_back(false);
        r.log.push_back("cannot move the new Manager to " + utf8(running_exe) + " (error " + std::to_string(code) +
                        "); the new Manager starts from where it was downloaded");
        return start_downloaded(std::move(r), downloaded, sha256, arguments, launch);
    }
    // Hashed again where it starts from: the download's folder is the player's to write.
    if (!same_hex(versions::sha256_file(running_exe), sha256)) {
        put_back(true);
        r.error = "the new Manager changed while it was moved; nothing was started";
        return r;
    }
    if (const DWORD code = launch(running_exe, arguments); code != 0) {
        put_back(true);
        r.error = "cannot start the new Manager";
        r.win32 = code;
        return r;
    }
    r.ok = true;
    r.in_place = true;
    r.started = running_exe;
    r.log.push_back("the new Manager replaced " + utf8(running_exe) + "; the old one is " + utf8(old) + " until it exits");
    return r;
}

bool remove_old_manager(const fs::path& running_exe, std::chrono::milliseconds wait) {
    const fs::path old = running_exe.parent_path() / kOldManagerName;
    const auto until = std::chrono::steady_clock::now() + wait;
    while (true) {
        if (!exists(old) || DeleteFileW(old.c_str())) return true;
        if (std::chrono::steady_clock::now() >= until) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

}  // namespace anvil::manager
