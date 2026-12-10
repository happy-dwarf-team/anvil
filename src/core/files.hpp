#pragma once

#include <windows.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace anvil {

// Writes `bytes` to `file` through a temporary file next to it, replacing it
// in one step; creates the folder. A reader that has `file` open blocks the
// replace, which is tried again for up to 250 ms. False with `error` (and
// `access_denied` set when Windows refused access).
bool write_file_atomic(const std::filesystem::path& file, std::string_view bytes, std::string& error,
                       bool* access_denied = nullptr);

// The files below `folder`, and the links (junctions, symbolic links) as
// entries of their own: nothing behind a link is listed.
void list_files(const std::filesystem::path& folder, std::vector<std::filesystem::path>& out);

// Removes `path` and what is in it without following links: a junction or
// symbolic link is removed itself, never what it points to. Read-only files
// go too. 0, or the Windows error of the first thing that could not go; a
// missing path is 0.
DWORD remove_tree(const std::filesystem::path& path);

// Holds a folder in place while files are written into it, so that nobody
// puts a link where it was: an open file keeps Windows from renaming or
// removing the folders above it, and a folder with a file in it cannot become
// a link. The file (".pin<n>") goes with the FolderPin.
class FolderPin {
public:
    FolderPin() = default;
    FolderPin(FolderPin&& other) noexcept : file_(other.file_) { other.file_ = INVALID_HANDLE_VALUE; }
    FolderPin& operator=(FolderPin&& other) noexcept;
    ~FolderPin() { release(); }

    // Holds `folder`, below `root` (which exists, and may be reached through a
    // link); creates it when it is missing. 0, or the Windows error:
    // ERROR_STOPPED_ON_SYMLINK when a link leads from `root` to another place.
    DWORD hold(const std::filesystem::path& root, const std::filesystem::path& folder);
    void release();

private:
    HANDLE file_ = INVALID_HANDLE_VALUE;
};

}  // namespace anvil
