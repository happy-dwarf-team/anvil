#include "version_resource.hpp"

#include <cstdint>
#include <cstring>
#include <string_view>

namespace anvil {
namespace {

std::string narrow(std::wstring_view text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

// One block of a version resource: wLength, wValueLength, wType, a key, then
// the value and the children, each aligned to 4 bytes from the start.
struct Block {
    size_t start = 0;
    size_t end = 0;  // start + wLength
    uint16_t value_length = 0;
    uint16_t type = 0;  // 1: text, value_length in characters
    std::wstring key;
    size_t value = 0;     // offset of the value
    size_t children = 0;  // offset of the first child
};

size_t align4(size_t offset) { return (offset + 3) & ~size_t{3}; }

uint16_t read16(const uint8_t* data, size_t offset) {
    uint16_t v;
    std::memcpy(&v, data + offset, sizeof(v));
    return v;
}

std::optional<Block> read_block(const uint8_t* data, size_t size, size_t start, size_t limit) {
    if (start + 6 > limit) return std::nullopt;
    Block b;
    b.start = start;
    const uint16_t length = read16(data, start);
    if (length < 6 || start + length > limit || start + length > size) return std::nullopt;
    b.end = start + length;
    b.value_length = read16(data, start + 2);
    b.type = read16(data, start + 4);
    size_t p = start + 6;
    for (;; p += 2) {
        if (p + 2 > b.end) return std::nullopt;
        const wchar_t c = static_cast<wchar_t>(read16(data, p));
        if (c == 0) break;
        b.key.push_back(c);
    }
    b.value = align4(p + 2);
    const size_t value_bytes = b.type == 1 ? size_t{b.value_length} * 2 : b.value_length;
    b.children = align4(b.value + value_bytes);
    if (b.value > b.end) b.value = b.end;
    if (b.children > b.end) b.children = b.end;
    return b;
}

// The text value of a String block, up to its terminator or the block's end
// (writers disagree on whether wValueLength counts characters or bytes).
std::wstring block_text(const uint8_t* data, const Block& b) {
    std::wstring text;
    for (size_t p = b.value; p + 2 <= b.end; p += 2) {
        const wchar_t c = static_cast<wchar_t>(read16(data, p));
        if (c == 0) break;
        text.push_back(c);
    }
    return text;
}

template <class F>
void for_each_child(const uint8_t* data, size_t size, const Block& parent, F&& f) {
    size_t p = parent.children;
    while (p < parent.end) {
        const auto child = read_block(data, size, p, parent.end);
        if (!child) return;
        f(*child);
        p = align4(child->end);
    }
}

}  // namespace

VersionResource parse_version_resource(const void* data, size_t size) {
    VersionResource out;
    if (!data) return out;
    const auto* bytes = static_cast<const uint8_t*>(data);
    const auto root = read_block(bytes, size, 0, size);
    if (!root || root->key != L"VS_VERSION_INFO") return out;
    if (root->value_length >= sizeof(VS_FIXEDFILEINFO) && root->value + sizeof(VS_FIXEDFILEINFO) <= root->end) {
        VS_FIXEDFILEINFO fixed;
        std::memcpy(&fixed, bytes + root->value, sizeof(fixed));
        if (fixed.dwSignature == 0xFEEF04BD) {
            out.file_version = std::to_string(HIWORD(fixed.dwFileVersionMS)) + "." +
                               std::to_string(LOWORD(fixed.dwFileVersionMS)) + "." +
                               std::to_string(HIWORD(fixed.dwFileVersionLS)) + "." +
                               std::to_string(LOWORD(fixed.dwFileVersionLS));
        }
    }
    bool table_read = false;
    for_each_child(bytes, size, *root, [&](const Block& info) {
        if (info.key != L"StringFileInfo") return;
        for_each_child(bytes, size, info, [&](const Block& table) {
            if (table_read) return;
            table_read = true;
            for_each_child(bytes, size, table, [&](const Block& entry) {
                out.strings[narrow(entry.key)] = narrow(block_text(bytes, entry));
            });
        });
    });
    return out;
}

VersionResource module_version_resource(HMODULE module) {
    HRSRC info = FindResourceW(module, MAKEINTRESOURCEW(VS_VERSION_INFO), MAKEINTRESOURCEW(16) /* RT_VERSION */);
    if (!info) return {};
    HGLOBAL loaded = LoadResource(module, info);
    if (!loaded) return {};
    return parse_version_resource(LockResource(loaded), SizeofResource(module, info));
}

namespace {

// The version resource of the file on disk. LoadLibraryExW answers with the
// module the process has loaded from the same path, also once the file there
// is another one (version.dll renamed in a running game, design §2), so the
// file is mapped as an image of its own.
std::optional<VersionResource> file_version_resource(const std::filesystem::path& dll) {
    std::optional<VersionResource> out;
    const HANDLE file = CreateFileW(dll.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return out;
    const HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY | SEC_IMAGE_NO_EXECUTE, 0, 0, nullptr);
    CloseHandle(file);
    if (mapping == nullptr) {
        // No image of its own (a Wine without SEC_IMAGE_NO_EXECUTE, not tried): the loader's.
        if (const HMODULE module = LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE)) {
            out = module_version_resource(module);
            FreeLibrary(module);
        }
        return out;
    }
    if (void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0); view != nullptr) {
        // Bit 1 is how LoadLibraryExW marks an image mapped for its resources.
        out = module_version_resource(reinterpret_cast<HMODULE>(reinterpret_cast<uintptr_t>(view) | 2));
        UnmapViewOfFile(view);
    }
    CloseHandle(mapping);
    return out;
}

}  // namespace

std::optional<DllProduct> read_dll_product(const std::filesystem::path& dll) {
    const std::optional<VersionResource> read = file_version_resource(dll);
    if (!read) return std::nullopt;
    const VersionResource& resource = *read;
    const auto string_of = [&](const char* key) {
        const auto it = resource.strings.find(key);
        return it == resource.strings.end() ? std::string() : it->second;
    };
    DllProduct product{string_of("ProductName"), string_of("ProductVersion")};
    if (product.name.empty()) return std::nullopt;
    return product;
}

}  // namespace anvil
