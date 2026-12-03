#include "cli/load_test.hpp"

#include "core/benchmark.hpp"
#include "core/changes.hpp"
#include "core/control.hpp"
#include "core/files.hpp"
#include "core/game_build.hpp"
#include "core/gameplay_policy.hpp"
#include "core/host.hpp"
#include "core/log.hpp"
#include "core/manifest.hpp"
#include "core/mod_plugins.hpp"
#include "core/modset.hpp"
#include "core/pe_image.hpp"
#include "core/plugin_check.hpp"
#include "core/plugin_inventory.hpp"
#include "core/plugin_set.hpp"
#include "core/plugin_symbols.hpp"
#include "core/services.hpp"
#include "core/start_plan.hpp"
#include "core/symbol_check.hpp"
#include "core/symbols.hpp"
#include "i18n/message.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>

namespace anvil::cli {
namespace {

constexpr uint32_t kPage = 0x1000;

uint32_t page_floor(uint64_t value) { return static_cast<uint32_t>(value & ~uint64_t{kPage - 1}); }
uint64_t page_ceil(uint64_t value) { return (value + kPage - 1) & ~uint64_t{kPage - 1}; }

std::string hex(uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof(text), "0x%llX", static_cast<unsigned long long>(value));
    return text;
}

std::string shown(const std::filesystem::path& path) {
    const auto u8 = path.lexically_normal().generic_u8string();
    return std::string(u8.begin(), u8.end());
}

std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + "\"";
}

// The image the plugins load against: memory of this process, never run.
class Image {
public:
    Image() = default;
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;
    ~Image() {
        if (base_ != nullptr && !kept_) VirtualFree(base_, 0, MEM_RELEASE);
    }
    bool allocate(uint64_t size) {
        if (size == 0 || size > 0x7FFF0000ull) return false;
        size_ = static_cast<uint32_t>(size);
        base_ = static_cast<uint8_t*>(VirtualAlloc(nullptr, size_, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        return base_ != nullptr;
    }
    uint8_t* base() const { return base_; }
    // Never freed: what plugins changed in it stays reachable until the process ends.
    void keep() { kept_ = true; }
    uint32_t size() const { return size_; }
    template <typename T> void put(uint32_t rva, const T& value) { std::memcpy(base_ + rva, &value, sizeof(value)); }
    bool zero(uint32_t rva, size_t size) const {
        return std::all_of(base_ + rva, base_ + rva + size, [](uint8_t b) { return b == 0; });
    }
    // The protections Windows gives each section, once the image is written.
    void protect(const std::vector<Section>& sections) {
        DWORD old = 0;
        VirtualProtect(base_, kPage, PAGE_READONLY, &old);
        for (const Section& s : sections) {
            if (s.size == 0) continue;
            const DWORD protection = s.kind == MemoryKind::Code    ? PAGE_EXECUTE_READ
                                     : s.kind == MemoryKind::Write ? PAGE_READWRITE
                                                                   : PAGE_READONLY;
            VirtualProtect(base_ + s.rva, static_cast<size_t>(page_ceil(s.size)), protection, &old);
        }
    }

private:
    uint8_t* base_ = nullptr;
    uint32_t size_ = 0;
    bool kept_ = false;
};

// eu4.exe as Windows maps it: headers and sections at their RVAs, every
// address in the relocation table moved to this base. Imports, TLS and the
// entry point are left alone: none of its code runs.
// Fills the import address table as Windows does, from the DLLs of System32
// only: a DLL of the game's folder (Steam's, the game's own) is never loaded
// into this process, and its imports keep the file's values (`unbound`).
void bind_imports(Image& image, const IMAGE_NT_HEADERS64& nt, std::vector<std::string>& unbound) {
    const IMAGE_DATA_DIRECTORY& dir = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    uint8_t* base = image.base();
    const auto inside = [&](uint64_t rva, uint64_t size) { return rva != 0 && rva + size <= image.size(); };
    if (!inside(dir.VirtualAddress, sizeof(IMAGE_IMPORT_DESCRIPTOR))) return;
    for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
         inside(reinterpret_cast<uint8_t*>(d) - base, sizeof(*d)) && d->Name != 0; ++d) {
        if (!inside(d->Name, 1) || !inside(d->FirstThunk, 8)) continue;
        const char* name = reinterpret_cast<const char*>(base + d->Name);
        const HMODULE module = LoadLibraryExA(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (module == nullptr) {
            unbound.emplace_back(name);
            continue;
        }
        const uint32_t names = d->OriginalFirstThunk != 0 ? d->OriginalFirstThunk : d->FirstThunk;
        for (uint32_t i = 0; inside(names + 8ull * i, 8) && inside(d->FirstThunk + 8ull * i, 8); ++i) {
            uint64_t thunk = 0;
            std::memcpy(&thunk, base + names + 8ull * i, 8);
            if (thunk == 0) break;
            FARPROC function = nullptr;
            if (IMAGE_SNAP_BY_ORDINAL64(thunk)) {
                function = GetProcAddress(module, MAKEINTRESOURCEA(IMAGE_ORDINAL64(thunk)));
            } else if (inside(thunk + 2, 1)) {
                function = GetProcAddress(module, reinterpret_cast<const char*>(base + thunk + 2));
            }
            if (function != nullptr) image.put<uint64_t>(d->FirstThunk + 8 * i, reinterpret_cast<uintptr_t>(function));
        }
    }
}

bool map_exe(const std::filesystem::path& exe, Image& image, std::vector<std::string>& unbound, std::string& error) {
    const std::optional<FileImageReader> file = FileImageReader::load(exe, error);
    if (!file) return false;
    const std::optional<PeImage> pe = PeImage::parse(*file, error);
    if (!pe) return false;
    if (!image.allocate(pe->size_of_image())) {
        error = "cannot reserve " + hex(pe->size_of_image()) + " bytes for its image";
        return false;
    }
    if (!file->read(0, image.base(), std::min<uint32_t>(kPage, pe->size_of_image()))) {
        error = "cannot read its headers";
        return false;
    }
    for (const Section& s : pe->sections()) {
        if (s.size != 0 && !file->read(s.rva, image.base() + s.rva, s.size)) {
            error = "cannot read section " + s.name;
            return false;
        }
    }
    const std::optional<std::vector<uint32_t>> relocations = pe->relocations(error);
    if (!relocations) return false;
    const uint64_t delta = reinterpret_cast<uintptr_t>(image.base()) - pe->preferred_base();
    for (const uint32_t rva : *relocations) {
        if (static_cast<uint64_t>(rva) + 8 > image.size()) {
            error = "a relocation at " + hex(rva) + " lies outside the image";
            return false;
        }
        uint64_t value = 0;
        std::memcpy(&value, image.base() + rva, 8);
        value += delta;
        std::memcpy(image.base() + rva, &value, 8);
    }
    // In memory the header holds the base it loaded at.
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(image.base() + reinterpret_cast<IMAGE_DOS_HEADER*>(image.base())->e_lfanew);
    nt->OptionalHeader.ImageBase = reinterpret_cast<uintptr_t>(image.base());
    bind_imports(image, *nt, unbound);
    image.protect(pe->sections());
    return true;
}

// The section a symbol goes in: its `memory`; without one, code for a
// function or a site and read-only data for the rest.
MemoryKind memory_of(const Symbol& s) {
    if (s.memory) return *s.memory;
    return s.kind == SymbolKind::Function || s.kind == SymbolKind::Site ? MemoryKind::Code : MemoryKind::Read;
}

// A value's constant in one build: `is` for a digest, else from the declared
// bytes; the constant anvil gen compiles into the plugin (gen.cpp).
std::optional<uint64_t> constant_in(const SymbolPlacement& p, const SymbolValue& v) {
    if (!p.sha256.empty()) return v.is;
    const uint32_t width = v.rip_relative != 0 ? 4 : v.size;
    if (width == 0 || width > 8 || static_cast<size_t>(v.at) + width > p.bytes.size()) return std::nullopt;
    uint64_t raw = 0;
    std::memcpy(&raw, p.bytes.data() + v.at, width);
    if (v.rip_relative == 0) return raw;
    if (!p.rva) return std::nullopt;
    const int64_t target = static_cast<int64_t>(*p.rva) + v.rip_relative + static_cast<int32_t>(static_cast<uint32_t>(raw));
    if (target < 0 || target > 0xFFFFFFFFll) return std::nullopt;
    return static_cast<uint64_t>(target);
}

std::optional<uint64_t> constant_of(const Symbol& s, const SymbolValue& v) {
    std::optional<uint64_t> out;
    for (const SymbolPlacement& p : s.placements) {
        if (p.absent) continue;
        const auto c = constant_in(p, v);
        if (!c || (out && *out != *c)) return std::nullopt;
        out = c;
    }
    return out;
}

// A plugin folder of the test.
struct Tested {
    std::filesystem::path source;  // as the author passed it
    std::filesystem::path copy;    // anvil/plugins/<name>
    std::optional<Manifest> manifest;
    std::optional<SymbolFile> symbols;  // as declared, every build
};

// Where the synthetic image puts what symbols.toml gives no RVA for.
struct Layout {
    std::map<std::string, uint32_t> exports;  // `export` symbols, by export name
    std::map<std::string, uint32_t> cells;    // addresses no build gives as a constant, by value name
};

// A synthetic image for `build`: a section per run of symbols of one memory
// kind, in RVA order; then the `export` symbols, packed by kind after them,
// the cells, and an export table that names the exports. The image reaches
// every `points_to` and every address a value names.
bool lay_out_sections(const std::vector<Tested>& plugins, const std::string& build, Image& image,
                      std::vector<Section>& sections, Layout& layout,
                      std::vector<std::string>& notes, std::string& error) {
    struct Span {
        uint32_t rva;
        uint64_t end;
        MemoryKind kind;
        std::string what;
    };
    struct Export {
        uint64_t size;
        MemoryKind kind;
    };
    std::vector<Span> spans;
    std::map<std::string, Export> named;  // by export name, as the export table lists them
    uint64_t reach = 0;                   // past the last RVA a pointer or a value names
    for (const Tested& t : plugins) {
        if (!t.symbols || !t.symbols->declares(build)) continue;
        SymbolFile file = *t.symbols;
        select_build(file, build);
        for (const Symbol& s : file.symbols) {
            const std::string what = t.manifest->id + " symbol " + s.name;
            if (s.absent) {
                notes.push_back(what + " is absent in " + build + ", as at a start on that build");
                continue;
            }
            const uint64_t size = std::max<uint64_t>({s.mask.size(), s.points_to ? 8u : 0u, 1u});
            if (s.points_to) reach = std::max<uint64_t>(reach, static_cast<uint64_t>(*s.points_to) + 1);
            for (const SymbolValue& v : s.values) {
                if (v.rip_relative == 0) continue;
                if (const auto c = constant_of(t.symbols->symbols[s.id], v)) {
                    reach = std::max<uint64_t>(reach, *c + 1);
                } else {
                    layout.cells.emplace(v.name, 0);
                }
            }
            if (!s.export_name.empty()) {
                Export& e = named[s.export_name];
                e.size = std::max(e.size, size);
                e.kind = memory_of(s);
                continue;
            }
            if (!s.rva) continue;
            if (*s.rva < kPage) {
                error = what + " lies in the image's headers (rva " + hex(*s.rva) + ")";
                return false;
            }
            spans.push_back({*s.rva, *s.rva + size, memory_of(s), what});
        }
    }
    std::sort(spans.begin(), spans.end(), [](const Span& a, const Span& b) { return a.rva < b.rva; });
    struct Run {
        MemoryKind kind;
        uint32_t start;
        uint64_t end;
        std::string first;
    };
    std::vector<Run> runs;
    for (const Span& s : spans) {
        if (!runs.empty() && runs.back().kind == s.kind) {
            runs.back().end = std::max(runs.back().end, page_ceil(s.end));
            continue;
        }
        if (!runs.empty() && page_floor(s.rva) < runs.back().end) {
            error = s.what + " (" + memory_kind_name(s.kind) + ") shares a page with " + runs.back().first + " (" +
                    memory_kind_name(runs.back().kind) + "), which a synthetic image cannot lay out: give --exe";
            return false;
        }
        runs.push_back({s.kind, page_floor(s.rva), page_ceil(s.end), s.what});
    }
    if (runs.empty()) runs.push_back({MemoryKind::Code, kPage, 2 * kPage, ""});
    // The exports, 16 bytes apart, a run per kind past everything else.
    uint64_t end = std::max<uint64_t>(runs.back().end, page_ceil(reach));
    for (const MemoryKind kind : {MemoryKind::Code, MemoryKind::Read, MemoryKind::Write}) {
        uint64_t at = end;
        for (const auto& [name, e] : named) {
            if (e.kind != kind) continue;
            layout.exports[name] = static_cast<uint32_t>(at);
            at += (e.size + 15) & ~uint64_t{15};
        }
        if (at == end) continue;
        runs.push_back({kind, static_cast<uint32_t>(end), page_ceil(at), ""});
        end = page_ceil(at);
    }
    // The cells, 16 bytes apart in a writable run.
    if (!layout.cells.empty()) {
        uint64_t at = end;
        for (auto& [name, rva] : layout.cells) {
            rva = static_cast<uint32_t>(at);
            at += 16;
        }
        runs.push_back({MemoryKind::Write, static_cast<uint32_t>(end), page_ceil(at), ""});
        end = page_ceil(at);
    }
    // The export table: the directory, the three arrays, then the names.
    uint32_t edata = 0, edata_size = 0;
    if (!layout.exports.empty()) {
        edata = static_cast<uint32_t>(end);
        uint64_t size = sizeof(IMAGE_EXPORT_DIRECTORY) + layout.exports.size() * 10 + sizeof("eu4.exe");
        for (const auto& [name, rva] : layout.exports) size += name.size() + 1;
        edata_size = static_cast<uint32_t>(size);
        runs.push_back({MemoryKind::Read, edata, page_ceil(edata + size), ""});
        end = page_ceil(edata + size);
    }
    if (end > 0x7FFF0000ull) {
        error = "the symbols reach past 2 GiB: give --exe";
        return false;
    }
    if (!image.allocate(end)) {
        error = "cannot reserve " + hex(end) + " bytes for a synthetic image";
        return false;
    }
    std::map<MemoryKind, int> count;
    for (const Run& r : runs) {
        Section s;
        const int n = ++count[r.kind];
        s.name = std::string(r.start == edata && edata != 0 ? ".edata"
                             : r.kind == MemoryKind::Code  ? ".text"
                             : r.kind == MemoryKind::Write ? ".data"
                                                           : ".rdata") +
                 (n > 1 && r.start != edata ? std::to_string(n) : "");
        s.rva = r.start;
        s.size = static_cast<uint32_t>(r.end - r.start);
        s.kind = r.kind;
        s.characteristics = r.kind == MemoryKind::Code
                                ? IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ
                                : IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ |
                                      (r.kind == MemoryKind::Write ? IMAGE_SCN_MEM_WRITE : 0u);
        sections.push_back(std::move(s));
    }
    if (0x80 + sizeof(IMAGE_NT_HEADERS64) + sections.size() * sizeof(IMAGE_SECTION_HEADER) > kPage) {
        error = "the symbols need more than " + std::to_string(sections.size()) + " sections: give --exe";
        return false;
    }
    if (!layout.exports.empty()) {
        const auto count_of = static_cast<uint32_t>(layout.exports.size());
        IMAGE_EXPORT_DIRECTORY dir{};
        dir.Base = 1;
        dir.NumberOfFunctions = count_of;
        dir.NumberOfNames = count_of;
        dir.AddressOfFunctions = edata + sizeof(dir);
        dir.AddressOfNames = dir.AddressOfFunctions + 4 * count_of;
        dir.AddressOfNameOrdinals = dir.AddressOfNames + 4 * count_of;
        uint32_t text = dir.AddressOfNameOrdinals + 2 * count_of;
        dir.Name = text;
        std::memcpy(image.base() + text, "eu4.exe", sizeof("eu4.exe"));
        text += sizeof("eu4.exe");
        uint32_t i = 0;
        for (const auto& [name, rva] : layout.exports) {
            image.put<uint32_t>(dir.AddressOfFunctions + 4 * i, rva);
            image.put<uint32_t>(dir.AddressOfNames + 4 * i, text);
            image.put<uint16_t>(dir.AddressOfNameOrdinals + 2 * i, static_cast<uint16_t>(i));
            std::memcpy(image.base() + text, name.c_str(), name.size() + 1);
            text += static_cast<uint32_t>(name.size() + 1);
            ++i;
        }
        image.put(edata, dir);
    }
    IMAGE_DOS_HEADER dos{};
    dos.e_magic = IMAGE_DOS_SIGNATURE;
    dos.e_lfanew = 0x80;
    image.put(0, dos);
    IMAGE_NT_HEADERS64 nt{};
    nt.Signature = IMAGE_NT_SIGNATURE;
    nt.FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
    nt.FileHeader.NumberOfSections = static_cast<WORD>(sections.size());
    nt.FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
    nt.OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
    nt.OptionalHeader.ImageBase = reinterpret_cast<uintptr_t>(image.base());
    nt.OptionalHeader.SectionAlignment = kPage;
    nt.OptionalHeader.FileAlignment = 0x200;
    nt.OptionalHeader.SizeOfImage = image.size();
    nt.OptionalHeader.SizeOfHeaders = 0x400;
    nt.OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
    nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT] = {edata, edata_size};
    image.put(0x80, nt);
    uint32_t at = 0x80 + sizeof(IMAGE_NT_HEADERS64);
    for (const Section& s : sections) {
        IMAGE_SECTION_HEADER h{};
        std::memcpy(h.Name, s.name.data(), std::min<size_t>(s.name.size(), 8));
        h.VirtualAddress = s.rva;
        h.Misc.VirtualSize = s.size;
        h.SizeOfRawData = s.size;
        h.PointerToRawData = s.rva;
        h.Characteristics = s.characteristics;
        image.put(at, h);
        at += sizeof(h);
    }
    return true;
}

// A pattern as symbols.toml writes it: the digest of the masked bytes, `size`
// and the `any` offsets.
std::string digest_keys(std::vector<uint8_t> bytes, const std::vector<uint8_t>& mask) {
    std::string any;
    for (size_t k = 0; k < bytes.size(); ++k) {
        if (mask[k] != 0) continue;
        bytes[k] = 0;
        any += (any.empty() ? "" : ", ") + std::to_string(k);
    }
    std::string out = "sha256 = " + quoted(sha256_bytes(bytes.data(), bytes.size())) + "\nsize = " +
                      std::to_string(bytes.size()) + "\n";
    return any.empty() ? out : out + "any = [" + any + "]\n";
}

// The build a copy's symbols.toml names besides the tested one when a symbol
// is absent in it: `absent` needs a list of builds. Never selected.
constexpr const char* kOtherBuild = "anvil-load-test-other";

// Where a value goes in the synthetic image: the constant anvil gen compiled
// into the plugin; without one, an address the cell of its name (so that the
// values of one name, as the game root in several symbols, agree as in the
// game) and a number 0. Nothing for an address with no cell.
std::optional<uint64_t> value_in_image(const Symbol& declared, const SymbolValue& v, const Layout& layout) {
    if (const auto c = constant_of(declared, v)) return c;
    if (v.rip_relative == 0) return 0;
    const auto cell = layout.cells.find(v.name);
    return cell != layout.cells.end() ? std::optional<uint64_t>(cell->second) : std::nullopt;
}

// Writes one plugin's symbols for `build` into the synthetic image. Bytes
// another plugin's symbols laid out first stay; values are written over them.
void place_symbols(const Tested& t, const std::string& build, const Layout& layout, Image& image) {
    SymbolFile file = *t.symbols;
    select_build(file, build);
    uint8_t* base = image.base();
    for (const Symbol& s : file.symbols) {
        if (s.absent) continue;
        const uint32_t rva = s.rva ? *s.rva : layout.exports.at(s.export_name);
        const uint32_t size = static_cast<uint32_t>(s.mask.size());
        const bool code = memory_of(s) == MemoryKind::Code;
        bool filled = false;
        if (size > 0 && image.zero(rva, size)) {
            if (s.sha256.empty()) {
                // The declared pattern; "??" stays 0.
                for (uint32_t k = 0; k < size; ++k) base[rva + k] = static_cast<uint8_t>(s.bytes[k] & s.mask[k]);
            } else if (code && size == 5 && s.signature.empty()) {
                // A 5-byte site: a call, so that redirect_call finds one.
                const uint8_t call[] = {0xE8, 0, 0, 0, 0};
                std::memcpy(base + rva, call, sizeof(call));
            } else if (code) {
                std::memset(base + rva, 0x90, size);
                filled = true;
            }
        }
        if (s.points_to && image.zero(rva, 8)) {
            image.put<uint64_t>(rva, reinterpret_cast<uintptr_t>(base) + *s.points_to);
        }
        std::vector<bool> taken(size, false);
        for (const SymbolValue& v : s.values) {
            const uint32_t width = v.rip_relative != 0 ? 4 : v.size;
            for (uint32_t k = v.at; k < v.at + width && k < size; ++k) taken[k] = true;
        }
        for (const SymbolValue& v : s.values) {
            const std::optional<uint64_t> value = value_in_image(t.symbols->symbols[s.id], v, layout);
            const uint32_t width = v.rip_relative != 0 ? 4 : v.size;
            if (!value || static_cast<uint64_t>(v.at) + width > size) continue;
            if (v.rip_relative != 0) {
                const auto disp = static_cast<int32_t>(static_cast<int64_t>(*value) - (static_cast<int64_t>(rva) + v.rip_relative));
                std::memcpy(base + rva + v.at, &disp, 4);
            } else {
                std::memcpy(base + rva + v.at, &*value, width);
            }
            if (!filled) continue;
            // In NOPs the value rides in an instruction, so the bytes still decode.
            const auto free_before = [&](uint32_t n) {
                if (v.at < n) return false;
                for (uint32_t k = v.at - n; k < v.at; ++k) {
                    if (taken[k] || base[rva + k] != 0x90) return false;
                }
                return true;
            };
            if (width == 8 && free_before(2)) {
                const uint8_t mov_rax[] = {0x48, 0xB8};
                std::memcpy(base + rva + v.at - 2, mov_rax, 2);
            } else if (width <= 4 && v.at + 4 <= size && free_before(3)) {
                const uint8_t nop7[] = {0x0F, 0x1F, 0x80};
                std::memcpy(base + rva + v.at - 3, nop7, 3);
                for (uint32_t k = v.at; k < v.at + 4; ++k) taken[k] = true;
            } else if (width <= 4 && v.at + 4 <= size && free_before(1)) {
                base[rva + v.at - 1] = 0xB8;  // mov eax, imm32
                for (uint32_t k = v.at; k < v.at + 4; ++k) taken[k] = true;
            }
        }
    }
}

// Writes the copy's symbols.toml with the digests of the bytes now in the
// image, once every plugin's symbols are there (tests/synthetic_symbols.hpp
// does the same for the tests). Every symbol keeps its place in the file,
// which is its id in the DLL, and the constants stay those anvil gen
// compiled into the plugin, so the DLL and the copy agree. A symbol absent in
// `build` stays absent, with its keys of another build under kOtherBuild.
bool write_copy(const Tested& t, const std::string& build, const Layout& layout, const Image& image, std::string& error) {
    SymbolFile file = *t.symbols;
    select_build(file, build);
    const uint8_t* base = image.base();
    const bool any_absent = std::any_of(file.symbols.begin(), file.symbols.end(), [](const Symbol& s) { return s.absent; });
    std::ostringstream out;
    out << "# Written by anvil load-test for a synthetic image: the digests are of\n"
           "# bytes it laid out itself, not of eu4.exe.\n";
    if (any_absent) {
        out << "builds = [" << quoted(build) << ", " << quoted(kOtherBuild) << "]\n";
    } else {
        out << "build = " << quoted(build) << "\n";
    }
    for (const Symbol& s : file.symbols) {
        const Symbol& declared = t.symbols->symbols[s.id];
        out << "\n[symbol." << s.name << "]\n";
        if (s.absent) {
            out << "absent = [" << quoted(build) << "]\n";
            const auto other = std::find_if(declared.placements.begin(), declared.placements.end(),
                                            [](const SymbolPlacement& p) { return !p.absent; });
            if (other->rva) out << "rva = " << hex(*other->rva) << "\n";
            if (!declared.export_name.empty()) out << "export = " << quoted(declared.export_name) << "\n";
            if (!other->bytes.empty()) out << digest_keys(other->bytes, other->mask);
            if (other->points_to) out << "points_to = " << hex(*other->points_to) << "\n";
        } else {
            const uint32_t rva = s.rva ? *s.rva : layout.exports.at(s.export_name);
            if (s.export_name.empty()) {
                out << "rva = " << hex(rva) << "\n";
            } else {
                out << "export = " << quoted(s.export_name) << "\n";
            }
            if (!s.mask.empty()) out << digest_keys(std::vector<uint8_t>(base + rva, base + rva + s.mask.size()), s.mask);
            if (s.points_to) out << "points_to = " << hex(*s.points_to) << "\n";
        }
        if (s.memory) out << "memory = " << quoted(memory_kind_name(*s.memory)) << "\n";
        if (!s.type.empty()) out << "type = " << quoted(s.type) << "\n";
        if (!s.signature.empty()) out << "signature = " << quoted(s.signature) << "\n";
        if (!s.resume.empty()) out << "resume = " << quoted(s.resume) << "\n";
        for (const SymbolValue& v : s.values) {
            out << "values." << v.name << " = { at = " << v.at;
            out << (v.rip_relative != 0 ? ", rip_relative = " + std::to_string(v.rip_relative) : ", size = " + std::to_string(v.size));
            if (!v.type.empty()) out << ", type = " << quoted(v.type);
            if (const auto c = s.absent ? std::nullopt : constant_of(declared, v)) {
                out << ", is = " << (*c < (1ull << 63) ? hex(*c) : quoted(hex(*c)));
            }
            out << " }\n";
        }
    }
    if (!write_file_atomic(t.copy / std::filesystem::path(widen(t.manifest->symbols)), out.str(), error)) {
        error = "cannot write the copy's symbols.toml: " + error;
        return false;
    }
    return true;
}

// The folders earlier load tests left: the DLLs they loaded stayed mapped until
// their process ended, so they could not remove them.
void remove_left_folders(const std::filesystem::path& temp, const std::string& prefix) {
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(temp, ec)) {
        const std::string name = narrow(entry.path().filename().wstring());
        if (!name.starts_with(prefix)) continue;
        const unsigned long pid = std::strtoul(name.c_str() + prefix.size(), nullptr, 10);
        if (pid == GetCurrentProcessId()) continue;
        if (HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
            const bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
            CloseHandle(process);
            if (running) continue;
        }
        std::filesystem::remove_all(entry.path(), ec);
    }
}

// One start of the loader: what the plugins hold pointers into. Never freed.
struct Start {
    Start(uintptr_t base, uint32_t size) : changes(base, size) {}

    // A line of a plugin, a module or the core; dropped once the report is made.
    void add(std::string source, AnvilLogLevel level, std::string message) {
        std::lock_guard lock(mutex);
        if (!closed) lines.push_back({std::move(source), level, std::move(message)});
    }
    std::vector<LoadTestLine> close() {
        std::lock_guard lock(mutex);
        closed = true;
        return std::move(lines);
    }

    std::mutex mutex;
    std::vector<LoadTestLine> lines;
    bool closed = false;
    ChangeRegistry changes;
    ServiceBus bus;
    HostContext context;
    std::string build_id;
    AnvilGameInfo game{};
    AnvilHost host{};
    std::unique_ptr<GameplayPolicy> policy;
    std::unique_ptr<PluginInventory> inventory;
    ModDiscovery mods;
    std::unique_ptr<PluginSet> plugins;
    std::unique_ptr<Control> control;
    std::unique_ptr<Benchmark> benchmark;
    std::unique_ptr<Modset> modset;
};

const char* level_word(AnvilLogLevel level) {
    switch (level) {
    case ANVIL_LOG_DEBUG: return "debug";
    case ANVIL_LOG_INFO: return "info";
    case ANVIL_LOG_WARNING: return "warning";
    default: return "error";
    }
}

}  // namespace

LoadTestReport load_test(const LoadTestOptions& options) {
    LoadTestReport report;
    const auto cannot = [&](const std::string& why) {
        report.exit_code = kExitCannotCheck;
        report.cannot_test = why;
        return report;
    };
    std::vector<Tested> plugins;
    for (const auto& folder : [&] {
             std::vector<std::filesystem::path> all{options.plugin_dir};
             all.insert(all.end(), options.with.begin(), options.with.end());
             return all;
         }()) {
        Tested t;
        t.source = folder;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(folder / "plugin.toml", ec)) return cannot("no plugin.toml in " + shown(folder));
        const ManifestResult manifest = load_manifest(folder);
        if (!manifest.manifest) return cannot(shown(folder / "plugin.toml") + ": " + manifest.error);
        t.manifest = manifest.manifest;
        if (!t.manifest->symbols.empty()) {
            SymbolFileResult parsed = load_symbols(folder / std::filesystem::path(widen(t.manifest->symbols)));
            if (parsed.file) t.symbols = std::move(parsed.file);  // one that does not parse: the plan skips the plugin
        }
        plugins.push_back(std::move(t));
    }

    // A start of its own: anvil/plugins holds copies of the folders.
    const std::string prefix = "anvil-load-test-";
    const std::filesystem::path temp = std::filesystem::temp_directory_path();
    remove_left_folders(temp, prefix);
    // A folder no other start shares: one process may run several (the tests
    // do), within one tick of the clock.
    static std::atomic<unsigned> serial{0};
    std::filesystem::path root;
    for (;;) {
        root = temp / (prefix + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()) + "-" +
                       std::to_string(++serial));
        std::error_code ec;
        if (std::filesystem::create_directory(root, ec)) break;
        if (ec) return cannot("cannot create " + shown(root) + ": " + ec.message());
    }
    const std::filesystem::path anvil_dir = root / "anvil";
    std::set<std::string> names;
    for (Tested& t : plugins) {
        std::string name = t.manifest->id;
        for (int n = 2; !names.insert(name).second; ++n) name = t.manifest->id + "-" + std::to_string(n);
        t.copy = anvil_dir / "plugins" / widen(name);
        std::error_code ec;
        std::filesystem::create_directories(t.copy, ec);
        std::filesystem::copy(t.source, t.copy, std::filesystem::copy_options::recursive, ec);
        if (ec) return cannot("cannot copy " + shown(t.source) + " to " + shown(t.copy) + ": " + ec.message());
    }

    // The image.
    Image image;
    std::string error;
    std::string build_id;  // what AnvilGameInfo::build_id and the checks see
    bool known = true;
    if (!options.exe.empty()) {
        std::error_code ec;
        const auto exe_name = narrow(options.exe.filename().wstring());
        if (!std::filesystem::is_regular_file(options.exe, ec)) return cannot("--exe: " + exe_name + " is not a file");
        std::vector<std::string> unbound;
        if (!map_exe(options.exe, image, unbound, error)) return cannot(exe_name + ": " + error);
        if (!unbound.empty()) {
            std::string list;
            for (const std::string& dll : unbound) list += (list.empty() ? "" : ", ") + dll;
            report.notes.push_back("the imports of " + list + " stay unbound: only DLLs of System32 are loaded here");
        }
        const std::string sha256 = sha256_file(options.exe);
        const char* id = nullptr;
        if (options.build_of) {
            id = options.build_of(sha256);
        } else if (const KnownBuild* b = find_known_build_by_sha256(sha256)) {
            id = b->id;
        }
        known = id != nullptr;
        if (known) build_id = id;
        report.image = exe_name + " (" + (known ? build_id : "a build this Anvil does not know") + "), mapped at " +
                       hex(reinterpret_cast<uintptr_t>(image.base()));
    } else {
        build_id = options.build;
        if (build_id.empty() && plugins.front().symbols) build_id = plugins.front().symbols->builds.front();
        if (build_id.empty()) build_id = "eu4-1.37.5-steam-win64";  // no symbols: the build players have most
        known = find_known_build_by_id(build_id) != nullptr;
        if (!known && !options.build.empty()) return cannot("--build: Anvil does not know the build " + build_id);
        std::vector<Section> sections;
        Layout layout;
        if (!lay_out_sections(plugins, build_id, image, sections, layout, report.notes, error)) return cannot(error);
        // Every plugin's bytes first, then the digests: plugins that declare
        // the same bytes of the game share them.
        for (const Tested& t : plugins) {
            if (!t.symbols) continue;
            if (!t.symbols->declares(build_id)) {
                report.notes.push_back(t.manifest->id + ": its symbols.toml does not declare " + build_id +
                                       ", so the start skips it as it would on that build");
                continue;
            }
            place_symbols(t, build_id, layout, image);
        }
        for (const Tested& t : plugins) {
            if (!t.symbols || !t.symbols->declares(build_id)) continue;
            if (!write_copy(t, build_id, layout, image, error)) return cannot(t.manifest->id + ": " + error);
        }
        image.protect(sections);
        report.image = "a synthetic image for " + build_id;
    }

    // The start, as runtime.cpp makes it. The plugins keep pointers into it
    // and their DLLs stay loaded, so it lives as long as the process, as in
    // the game: a plugin's thread may call its host after this returns.
    image.keep();
    auto& start = *new Start(reinterpret_cast<uintptr_t>(image.base()), image.size());
    const uintptr_t base = reinterpret_cast<uintptr_t>(image.base());
    const auto add_line = [&start](std::string source, AnvilLogLevel level, std::string message) {
        start.add(std::move(source), level, std::move(message));
    };
    // The registry calls these holding its lock: the owner's name comes from
    // the plugin set, as in runtime.cpp.
    const auto owner_name = [&start](OwnerId owner) {
        const AnvilPlugin* h = start.plugins ? start.plugins->handle_of(owner) : nullptr;
        return h != nullptr ? h->name : std::string("anvil");
    };
    start.changes.set_refusal_sink(
        [&start, owner_name](OwnerId owner, const std::string& m) { start.add(owner_name(owner), ANVIL_LOG_WARNING, m); });
    start.changes.set_notice_sink(
        [&start, owner_name](OwnerId owner, const std::string& m) { start.add(owner_name(owner), ANVIL_LOG_INFO, m); });
    start.context.changes = &start.changes;
    start.context.bus = &start.bus;
    start.context.image = reinterpret_cast<HMODULE>(image.base());
    start.context.log = [&start](const AnvilPlugin& p, AnvilLogLevel level, std::string_view m) {
        start.add(p.name, level, std::string(m));
    };
    start.build_id = build_id;
    start.game.size = sizeof(start.game);
    start.game.build_id = known ? start.build_id.c_str() : nullptr;
    start.game.image_base = base;
    start.game.image_size = image.size();
    start.host = make_host(&start.game);
    start.policy = std::make_unique<GameplayPolicy>(
        start.changes, start.bus, GameplayOptIns{},
        [&start](AnvilLogLevel level, const std::string& id, const std::string& m) { start.add(id, level, m); });
    start.policy->subscribe();

    {
        const OriginalImageReader reader(start.changes, base);
        start.inventory = std::make_unique<PluginInventory>(take_inventory(
            anvil_dir, root / "user",
            game_image(reader, start.game.build_id, known ? i18n::Message() : unknown_build_reason(options.exe.parent_path()))));
    }
    const PluginInventory& inventory = *start.inventory;
    AnvilSettings lists;
    if (options.all_modules) {
        for (const Tested& t : plugins) {
            for (const Module& m : t.manifest->modules) lists.enabled_modules.push_back(t.manifest->id + "." + m.id);
        }
    }
    const PlayerChoices choices = read_player_choices(inventory, lists);
    const StartPlan plan = plan_start(inventory, choices, StartConditions{});
    for (const auto& w : plan.warnings) add_line("anvil", ANVIL_LOG_WARNING, w);

    std::map<std::string, size_t> verified;
    std::vector<ResolvedPlugin> to_load;
    for (const PlannedPlugin& p : plan.load) {
        ResolvedPlugin r;
        const PluginCheck* check = check_of(inventory, plan, p);
        if (check != nullptr && check->symbols && check->verified) {
            SymbolFile declared = *check->symbols;
            adopt_verified_bytes(declared, check->verification);
            r.symbols = PluginSymbols(declared, check->verification, base);
            verified[p.id] = check->verification.symbols.size();
        }
        if (check != nullptr && check->settings_fit) r.settings = check->settings;
        r.data_dir = anvil_dir / "data" / widen(p.id);
        r.modules_on = p.modules_on;
        r.profile = p.profile;
        r.manifest = *p.manifest;
        to_load.push_back(std::move(r));
    }
    std::vector<Skipped> skipped;
    for (const PlannedPlugin& p : plan.skipped) {
        Skipped s;
        s.id = p.id;
        s.reason = p.reason;
        s.why = p.why;
        s.folder = p.folder;
        s.disabled = p.disabled;
        s.kind = p.kind;
        skipped.push_back(std::move(s));
    }
    start.policy->set_opt_ins(GameplayOptIns{plan.lists.allow_ironman, plan.lists.allow_multiplayer});
    PluginSet::Dependencies deps;
    deps.context = &start.context;
    deps.policy = start.policy.get();
    deps.host = &start.host;
    deps.log = [&start](AnvilLogLevel level, const std::string& id, const std::string& m) { start.add(id, level, m); };
    // No ANVIL_<ID>_<NAME> overrides: each run starts from the declared defaults.
    deps.environment = [](const std::string&) { return std::optional<std::string>(); };
    start.plugins = std::make_unique<PluginSet>(std::move(to_load), std::move(skipped), std::move(deps));
    const PluginSet& set = *start.plugins;

    // The core's services, registered before any plugin loads (the overlay
    // is early): anvil.control, anvil.benchmark (no benchmark start) and
    // anvil.modset (no mods), as at a start without mods in English.
    start.mods.playset = inventory.playset;
    start.mods.trust = choices.trust;
    start.mods.plugins = plan.mods;
    ControlSources sources;
    sources.anvil_dir = anvil_dir;
    sources.anvil_version = ANVIL_VERSION;
    sources.game_build = start.game.build_id;
    sources.plugins = start.plugins.get();
    sources.policy = start.policy.get();
    sources.disabled = plan.lists.disabled_plugins;
    sources.allow_ironman = plan.lists.allow_ironman;
    sources.allow_multiplayer = plan.lists.allow_multiplayer;
    sources.enabled_modules = plan.lists.enabled_modules;
    sources.disabled_modules = plan.lists.disabled_modules;
    sources.inventory = start.inventory.get();
    sources.mods = &start.mods;
    start.control = std::make_unique<Control>(std::move(sources));
    start.benchmark = std::make_unique<Benchmark>(
        false, [&start](const AnvilPlugin& plugin, const std::string& m) { start.add(plugin.name, ANVIL_LOG_WARNING, m); });
    start.modset = std::make_unique<Modset>(inventory.playset.mods, [](AnvilPlugin* self) {
        return self->record != nullptr && self->record->settings().profile() ? &*self->record->settings().profile() : nullptr;
    });
    const auto offer = [&](const char* name, uint32_t version, const void* service) {
        if (start.bus.register_service("anvil", name, version, service) != ANVIL_OK) {
            add_line("anvil", ANVIL_LOG_WARNING, std::string("cannot register ") + name);
        }
    };
    offer(ANVIL_CONTROL_SERVICE, ANVIL_CONTROL_VERSION, start.control->service());
    offer(ANVIL_BENCHMARK_SERVICE, ANVIL_BENCHMARK_SERVICE_VERSION, start.benchmark->service());
    offer(ANVIL_MODSET_SERVICE, ANVIL_MODSET_SERVICE_VERSION, start.modset->service());

    start.plugins->load(Phase::Early);
    start.plugins->load(Phase::Main);
    start.bus.publish(ANVIL_EVENT_PLUGINS_LOADED, nullptr);

    // What each plugin holds now.
    std::map<std::string, std::string> folder_of;
    for (const Tested& t : plugins) folder_of[t.manifest->id] = shown(t.source);
    bool ok = true;
    for (const PluginRecord& record : set) {
        LoadTestPlugin p;
        p.id = record.id();
        p.folder = folder_of.contains(p.id) ? folder_of[p.id] : std::string();
        const Outcome* outcome = record.outcome();
        p.outcome = outcome_name(outcome);
        if (outcome != nullptr && outcome->kind != Outcome::Kind::loaded) p.reason = outcome->reason;
        ok = ok && outcome != nullptr && outcome->kind == Outcome::Kind::loaded;
        if (const auto v = verified.find(p.id); v != verified.end()) p.symbols = v->second;
        if (const AnvilPlugin* handle = record.handle()) {
            for (std::string& c : start.changes.describe(handle->owner)) p.changes.push_back(std::move(c));
        }
        for (const auto& m : record.modules()) {
            p.modules.push_back(m.key + ": " + (m.handle != nullptr ? "on" : "off"));
            if (m.handle == nullptr) continue;
            for (const std::string& c : start.changes.describe(m.handle->owner)) p.changes.push_back(m.key + ": " + c);
        }
        report.plugins.push_back(std::move(p));
    }
    report.log = start.close();
    for (const LoadTestLine& line : report.log) {
        if (line.level >= ANVIL_LOG_ERROR || (options.strict && line.level >= ANVIL_LOG_WARNING)) ok = false;
    }
    report.notes.push_back("the start's folder: " + shown(root));
    report.exit_code = ok ? kExitOk : kExitProblems;
    return report;
}

std::string format_load_test(const LoadTestReport& report, Format format) {
    if (report.exit_code == kExitCannotCheck) {
        if (format == Format::Json) {
            return "{\n  \"tool\": " + json_string(tool_name()) + ",\n  \"result\": \"cannot-test\",\n  \"exit_code\": 2,\n"
                   "  \"cannot_test\": " + json_string(report.cannot_test) + "\n}\n";
        }
        if (format == Format::Github) return "::error title=anvil load-test::" + github_escape(report.cannot_test, false) + "\n";
        return "anvil load-test: cannot test: " + report.cannot_test + "\n";
    }
    size_t loaded = 0;
    for (const auto& p : report.plugins) loaded += p.outcome == "loaded" ? 1 : 0;
    if (format == Format::Json) {
        std::string out = "{\n  \"tool\": " + json_string(tool_name()) + ",\n  \"result\": \"" +
                          (report.exit_code == kExitOk ? "ok" : "problems") + "\",\n  \"exit_code\": " +
                          std::to_string(report.exit_code) + ",\n  \"image\": " + json_string(report.image) +
                          ",\n  \"plugins\": [";
        for (size_t i = 0; i < report.plugins.size(); ++i) {
            const auto& p = report.plugins[i];
            out += std::string(i == 0 ? "" : ",") + "\n    {\"id\": " + json_string(p.id) + ", \"folder\": " +
                   json_string(p.folder) + ", \"outcome\": " + json_string(p.outcome) + ", \"reason\": " +
                   json_string(p.reason) + ", \"symbols\": " + std::to_string(p.symbols) + ",\n     \"modules\": [";
            for (size_t k = 0; k < p.modules.size(); ++k) out += (k == 0 ? "" : ", ") + json_string(p.modules[k]);
            out += "],\n     \"changes\": [";
            for (size_t k = 0; k < p.changes.size(); ++k) out += (k == 0 ? "" : ", ") + json_string(p.changes[k]);
            out += "]}";
        }
        out += "\n  ],\n  \"log\": [";
        for (size_t i = 0; i < report.log.size(); ++i) {
            const auto& l = report.log[i];
            out += std::string(i == 0 ? "" : ",") + "\n    {\"source\": " + json_string(l.source) + ", \"level\": \"" +
                   level_word(l.level) + "\", \"message\": " + json_string(l.message) + "}";
        }
        out += "\n  ],\n  \"notes\": [";
        for (size_t i = 0; i < report.notes.size(); ++i) out += (i == 0 ? "" : ", ") + json_string(report.notes[i]);
        return out + "]\n}\n";
    }
    std::string out;
    if (format == Format::Text) out += "anvil load-test against " + report.image + "\n";
    for (const auto& p : report.plugins) {
        if (format == Format::Github) {
            if (p.outcome != "loaded") {
                out += "::error title=anvil load-test::" + github_escape(p.id + ": " + p.outcome + " - " + p.reason, false) + "\n";
            }
            continue;
        }
        out += p.id + ": " + p.outcome + (p.reason.empty() ? "" : " - " + p.reason);
        if (p.outcome == "loaded") out += " (" + std::to_string(p.symbols) + " symbol(s) verified)";
        out += "\n";
        for (const auto& m : p.modules) out += "  module " + m + "\n";
        for (const auto& c : p.changes) out += "  change " + c + "\n";
    }
    for (const auto& l : report.log) {
        if (format == Format::Github) {
            if (l.level < ANVIL_LOG_WARNING) continue;
            out += std::string(l.level >= ANVIL_LOG_ERROR ? "::error" : "::warning") + " title=anvil load-test::" +
                   github_escape("[" + l.source + "] " + l.message, false) + "\n";
            continue;
        }
        out += std::string("  ") + level_word(l.level) + ": [" + l.source + "] " + l.message + "\n";
    }
    if (format == Format::Text) {
        for (const auto& n : report.notes) out += "note: " + n + "\n";
        out += std::to_string(loaded) + " of " + std::to_string(report.plugins.size()) + " plugin(s) loaded: " +
               (report.exit_code == kExitOk ? "OK" : "problems") + "\n";
    }
    return out;
}

}  // namespace anvil::cli
