#include "update/files.hpp"

#include <cstdio>
#include <system_error>
#include <vector>

namespace anvil::update::detail {

namespace fs = std::filesystem;

std::wstring widen(std::string_view text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(size > 0 ? size : 0), L'\0');
    if (size > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

std::string narrow(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr,
                                         nullptr);
    std::string out(static_cast<size_t>(size > 0 ? size : 0), '\0');
    if (size > 0) {
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    }
    return out;
}

std::string utf8(const fs::path& path) { return narrow(path.wstring()); }

bool is_link(const fs::path& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

DWORD remove_tree(const fs::path& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) {
        const DWORD code = GetLastError();
        return code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND ? 0 : code;
    }
    if ((a & FILE_ATTRIBUTE_READONLY) != 0) SetFileAttributesW(path.c_str(), a & ~FILE_ATTRIBUTE_READONLY);
    if ((a & FILE_ATTRIBUTE_DIRECTORY) == 0) return DeleteFileW(path.c_str()) ? 0 : GetLastError();
    if ((a & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
        std::error_code ec;
        std::vector<fs::path> children;
        for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) children.push_back(it->path());
        if (ec) return static_cast<DWORD>(ec.value());
        for (const fs::path& child : children) {
            if (const DWORD code = remove_tree(child); code != 0) return code;
        }
    }
    // A directory link is removed as a directory: the link, not its target.
    return RemoveDirectoryW(path.c_str()) ? 0 : GetLastError();
}

DWORD write_file(const fs::path& file, std::string_view bytes) {
    std::error_code ec;
    if (!file.parent_path().empty()) {
        fs::create_directories(file.parent_path(), ec);
        if (ec) return static_cast<DWORD>(ec.value());
    }
    const HANDLE out = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD code = 0;
    while (code == 0 && !bytes.empty()) {
        const DWORD piece = static_cast<DWORD>(std::min<size_t>(bytes.size(), 1u << 26));
        DWORD written = 0;
        if (!WriteFile(out, bytes.data(), piece, &written, nullptr) || written != piece) {
            code = GetLastError() != 0 ? GetLastError() : ERROR_WRITE_FAULT;
        }
        bytes.remove_prefix(piece);
    }
    if (code == 0 && !FlushFileBuffers(out)) code = GetLastError();
    CloseHandle(out);
    if (code != 0) DeleteFileW(file.c_str());
    return code;
}

DWORD write_file_atomic(const fs::path& file, std::string_view bytes) {
    fs::path temporary = file;
    temporary += L".tmp";
    if (const DWORD code = write_file(temporary, bytes); code != 0) return code;
    if (!MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        DeleteFileW(temporary.c_str());
        return code;
    }
    return 0;
}

std::optional<std::string> read_file(const fs::path& file, uint64_t limit) {
    const HANDLE in = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (in == INVALID_HANDLE_VALUE) return std::nullopt;
    LARGE_INTEGER size{};
    std::optional<std::string> out;
    if (GetFileSizeEx(in, &size) && static_cast<uint64_t>(size.QuadPart) <= limit) {
        std::string bytes(static_cast<size_t>(size.QuadPart), '\0');
        DWORD read = 0;
        if (bytes.empty() || (ReadFile(in, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) &&
                              read == bytes.size())) {
            out = std::move(bytes);
        }
    }
    CloseHandle(in);
    return out;
}

std::string with_code(const std::string& what, DWORD code) { return what + " (error " + std::to_string(code) + ")"; }

FolderLock::FolderLock(const std::filesystem::path& game_dir, DWORD wait_ms) {
    std::error_code ec;
    std::wstring key = std::filesystem::absolute(game_dir, ec).lexically_normal().wstring();
    while (!key.empty() && (key.back() == L'\\' || key.back() == L'/')) key.pop_back();
    CharLowerBuffW(key.data(), static_cast<DWORD>(key.size()));
    uint64_t hash = 14695981039346656037ull;  // FNV-1a: a mutex name holds no backslash
    for (const wchar_t c : key) {
        hash ^= static_cast<uint16_t>(c);
        hash *= 1099511628211ull;
    }
    wchar_t name[64];
    swprintf_s(name, L"Local\\anvil-update-%016llx", static_cast<unsigned long long>(hash));
    mutex_ = CreateMutexW(nullptr, FALSE, name);
    if (mutex_ == nullptr) return;
    const DWORD wait = WaitForSingleObject(mutex_, wait_ms);
    held_ = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;  // abandoned: its owner ended, the state is on disk
}

FolderLock::~FolderLock() {
    if (held_) ReleaseMutex(mutex_);
    if (mutex_ != nullptr) CloseHandle(mutex_);
}

}  // namespace anvil::update::detail
