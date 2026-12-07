#pragma once

// File helpers of anvil_update. The core's (src/core/files.hpp) are in
// anvil_core, which the in-game updater (a standard plugin, like the overlay)
// does not link; these are the few it needs.
#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace anvil::update::detail {

std::wstring widen(std::string_view text);
std::string narrow(const std::wstring& text);
// The path in UTF-8, for messages.
std::string utf8(const std::filesystem::path& path);

// A junction or symbolic link (a reparse point).
bool is_link(const std::filesystem::path& path);

// Removes `path` and what is in it without following links: a link is
// removed itself. 0, or the Windows error of the first thing that could not
// go; a missing path is 0.
DWORD remove_tree(const std::filesystem::path& path);

// Writes `bytes` to a new or truncated `file`; creates its folder. 0 or the error.
DWORD write_file(const std::filesystem::path& file, std::string_view bytes);
// `file`.tmp, then MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH). 0 or the error.
DWORD write_file_atomic(const std::filesystem::path& file, std::string_view bytes);
// The file's bytes when it exists and holds at most `limit`.
std::optional<std::string> read_file(const std::filesystem::path& file, uint64_t limit);

// "<what> (error N)".
std::string with_code(const std::string& what, DWORD code);

// One updater at a time per game folder: the Manager and the in-game updater
// take this named mutex (Local\, keyed by the folder's full path in lower
// case) around everything that writes anvil/versions, version.dll,
// current.toml or update-state.toml. The owning thread may take it again.
class FolderLock {
public:
    FolderLock(const std::filesystem::path& game_dir, DWORD wait_ms);
    ~FolderLock();
    FolderLock(const FolderLock&) = delete;
    FolderLock& operator=(const FolderLock&) = delete;
    bool held() const { return held_; }

private:
    HANDLE mutex_ = nullptr;
    bool held_ = false;
};

// How long an updater waits for another one on the same folder.
inline constexpr DWORD kFolderLockWaitMs = 30'000;
// The message when it did not get the lock.
inline constexpr const char* kFolderBusy = "another Anvil update works on this game folder; try again when it ends";

}  // namespace anvil::update::detail
