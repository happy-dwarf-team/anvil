#include "self_update.hpp"

#include "core/game_build.hpp"
#include "core/platform.hpp"
#include "core/versions.hpp"

#include <algorithm>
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

bool on_disk(const fs::path& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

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

// An exe opened for reading with FILE_SHARE_READ only: while it is held no
// program can write, rename or delete it, and CreateProcessW (which reads it)
// still can. Hashed through this handle, so what was hashed is what starts.
class HeldFile {
public:
    explicit HeldFile(const fs::path& file)
        : handle_(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_FLAG_SEQUENTIAL_SCAN, nullptr)),
          open_error_(handle_ == INVALID_HANDLE_VALUE ? GetLastError() : 0) {}
    ~HeldFile() {
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
    }
    HeldFile(const HeldFile&) = delete;
    HeldFile& operator=(const HeldFile&) = delete;

    // Windows' error when the file could not be opened (a scanner or a sync
    // client holding it, say); 0 when it is held.
    DWORD open_error() const { return open_error_; }

    // The SHA-256 of the whole file as upper-case hex; "" when it cannot be read.
    std::string sha256() const {
        if (handle_ == INVALID_HANDLE_VALUE) return {};
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(handle_, &size) || size.QuadPart > (512ll << 20)) return {};
        std::vector<uint8_t> bytes(static_cast<size_t>(size.QuadPart));
        size_t done = 0;
        while (done < bytes.size()) {
            DWORD read = 0;
            const DWORD want = static_cast<DWORD>(std::min<size_t>(bytes.size() - done, 1u << 20));
            if (!ReadFile(handle_, bytes.data() + done, want, &read, nullptr) || read == 0) return {};
            done += read;
        }
        return anvil::sha256_bytes(bytes.data(), bytes.size());
    }

private:
    HANDLE handle_;
    DWORD open_error_ = 0;
};

// Why a held file cannot start: it could not be opened, or its hash differs.
std::string not_startable(const HeldFile& held, const fs::path& file, std::string_view sha256, DWORD& win32,
                          const std::string& changed) {
    if (held.open_error() != 0) {
        win32 = held.open_error();
        return "cannot open " + utf8(file) + " to check it (error " + std::to_string(win32) +
               "); nothing was started";
    }
    return same_hex(held.sha256(), sha256) ? std::string() : changed;
}

// Copies `from` to `to` (which must not exist; a leftover of an earlier try
// goes first) and flushes it to the disk. 0, or Windows' error; nothing is
// left at `to` on an error.
DWORD copy_flushed(const fs::path& from, const fs::path& to) {
    if (on_disk(to) && !DeleteFileW(to.c_str())) return GetLastError();
    if (!CopyFileW(from.c_str(), to.c_str(), TRUE)) return GetLastError();
    const HANDLE h = CreateFileW(to.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD code = h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    if (h != INVALID_HANDLE_VALUE) {
        if (!FlushFileBuffers(h)) code = GetLastError();
        CloseHandle(h);
    }
    if (code != 0) DeleteFileW(to.c_str());
    return code;
}

// Starts `exe` from where it is, held from its hash to its start.
Relaunch start_downloaded(Relaunch r, const fs::path& downloaded, std::string_view sha256, const std::wstring& arguments,
                          const Launch& launch) {
    const HeldFile held(downloaded);
    if (std::string why = not_startable(held, downloaded, sha256, r.win32,
                                        "the downloaded Manager changed after its check; nothing was started");
        !why.empty()) {
        r.error = std::move(why);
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
    out.withdrawn = std::move(fetched.withdrawn);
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

std::wstring relaunch_arguments(std::string_view old_version, const fs::path& game_dir, bool retry_elevated,
                                std::string_view staged) {
    std::wstring out = L"--updated-from " + quoted(widen(old_version));
    if (!game_dir.empty()) out += L" --game " + quoted(game_dir.wstring());
    if (retry_elevated) out += L" --retry-elevated";
    if (!staged.empty()) out += L" --staged " + quoted(widen(staged));
    return out;
}

Relaunch replace_and_relaunch(const fs::path& running_exe, const fs::path& downloaded, std::string_view sha256,
                              std::string_view old_version, const fs::path& game_dir, const Launch& launch,
                              bool retry_elevated, std::string_view staged) {
    Relaunch r;
    const std::wstring arguments = relaunch_arguments(old_version, game_dir, retry_elevated, staged);
    if (!same_hex(versions::sha256_file(downloaded), sha256)) {
        r.error = "the downloaded Manager does not have the pinned SHA-256; nothing was started";
        return r;
    }
    const fs::path old = running_exe.parent_path() / kOldManagerName;
    // An old copy from an earlier update goes first; when it cannot, the folder keeps this one.
    // It is not checked like remove_old_manager does: the name is the Manager's own in its own
    // folder, and the rename below needs the name free.
    if (on_disk(old) && !DeleteFileW(old.c_str())) {
        r.log.push_back("cannot remove " + utf8(old) + " (error " + std::to_string(GetLastError()) +
                        "); the new Manager starts from where it was downloaded");
        return start_downloaded(std::move(r), downloaded, sha256, arguments, launch);
    }
    // The new copy is written whole beside the running one first (#856): the download's folder may be on
    // another volume, and a copy cut short there must not cost the folder its Manager. The renames
    // below are then on one volume and follow each other at once.
    const fs::path fresh = running_exe.parent_path() / kNewManagerName;
    if (const DWORD code = copy_flushed(downloaded, fresh); code != 0) {
        r.log.push_back("cannot write " + utf8(fresh) + " (error " + std::to_string(code) +
                        "); the new Manager starts from where it was downloaded");
        return start_downloaded(std::move(r), downloaded, sha256, arguments, launch);
    }
    // A running exe may be renamed, not replaced.
    if (!MoveFileExW(running_exe.c_str(), old.c_str(), MOVEFILE_WRITE_THROUGH)) {
        r.log.push_back("cannot rename " + utf8(running_exe) + " (error " + std::to_string(GetLastError()) +
                        "); the new Manager starts from where it was downloaded");
        DeleteFileW(fresh.c_str());
        return start_downloaded(std::move(r), downloaded, sha256, arguments, launch);
    }
    // The files as they were; "" when they are, else what is where now.
    // The download stays where it is until the end: the new copy in place is a copy of it.
    const auto put_back = [&](bool new_in_place) -> std::string {
        std::string problem;
        if (new_in_place && !DeleteFileW(running_exe.c_str())) {
            problem = "the new Manager is still at " + utf8(running_exe) + " (error " + std::to_string(GetLastError()) + ")";
            return problem;  // the old one cannot go back over it
        }
        if (!MoveFileExW(old.c_str(), running_exe.c_str(), MOVEFILE_WRITE_THROUGH)) {
            problem = (problem.empty() ? "" : problem + "; ") + utf8(running_exe) + " is missing; the old Manager is " + utf8(old) + " (error " +
                      std::to_string(GetLastError()) + ")";
        }
        return problem;
    };
    const auto failed = [&](std::string error, bool new_in_place) {
        if (const std::string problem = put_back(new_in_place); !problem.empty()) error += "; " + problem;
        r.error = std::move(error);
        return r;
    };
    if (!MoveFileExW(fresh.c_str(), running_exe.c_str(), MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        DeleteFileW(fresh.c_str());
        if (const std::string problem = put_back(false); !problem.empty()) {
            r.error = "cannot move the new Manager to " + utf8(running_exe) + " (error " + std::to_string(code) + "); " + problem;
            r.win32 = code;
            return r;
        }
        r.log.push_back("cannot move the new Manager to " + utf8(running_exe) + " (error " + std::to_string(code) +
                        "); the new Manager starts from where it was downloaded");
        return start_downloaded(std::move(r), downloaded, sha256, arguments, launch);
    }
    std::string start_error;
    {
        // Hashed again where it starts from, and held until it has started:
        // the download's folder was the player's to write. The hold ends
        // before anything is put back, since it keeps renames out too.
        const HeldFile held(running_exe);
        if (std::string why = not_startable(held, running_exe, sha256, r.win32,
                                            "the new Manager changed while it was moved; nothing was started");
            !why.empty()) {
            start_error = std::move(why);
        } else if (const DWORD code = launch(running_exe, arguments); code != 0) {
            r.win32 = code;
            start_error = "cannot start the new Manager";
        }
    }
    if (!start_error.empty()) return failed(std::move(start_error), true);
    DeleteFileW(downloaded.c_str());  // its copy runs now
    r.ok = true;
    r.in_place = true;
    r.started = running_exe;
    r.log.push_back("the new Manager replaced " + utf8(running_exe) + "; the old one is " + utf8(old) + " until it exits");
    return r;
}

OldManager remove_old_manager(const fs::path& running_exe, std::string_view old_version, std::chrono::milliseconds wait) {
    const fs::path old = running_exe.parent_path() / kOldManagerName;
    // Only the copy this update left: an Anvil Manager of the version it updated from.
    if (on_disk(old)) {
        const std::optional<DllProduct> product = read_dll_product(old);
        if (!product || product->name != "Anvil Manager" || product->version != old_version) return OldManager::NotOurs;
    }
    const auto until = std::chrono::steady_clock::now() + wait;
    while (true) {
        if (!on_disk(old) || DeleteFileW(old.c_str())) return OldManager::Gone;
        if (std::chrono::steady_clock::now() >= until) return OldManager::InUse;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

}  // namespace anvil::manager
