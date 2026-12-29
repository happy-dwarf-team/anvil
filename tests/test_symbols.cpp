// Unit tests for symbols.toml: parsing, and verification against a small
// synthetic PE image, both as a file and mapped in memory. Usage: anvil_symbols_tests
#include "harness.hpp"
#include "core/changes.hpp"
#include "core/game_build.hpp"
#include "core/plugin_symbols.hpp"
#include "core/pe_image.hpp"
#include "core/plugin_check.hpp"
#include "core/symbol_check.hpp"
#include "core/symbols.hpp"
#include "test_image.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <string>
#include <vector>

namespace {


using namespace anvil;

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// The image mapped in this process; the pointer slot is relocated to the
// actual base, as the Windows loader would do.
struct MappedImage {
    uint8_t* base;
    explicit MappedImage(const TestImage& image) {
        base = static_cast<uint8_t*>(VirtualAlloc(nullptr, TestImage::kSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        std::memcpy(base, image.mapped.data(), TestImage::kSize);
        const uint64_t slot = reinterpret_cast<uint64_t>(base) + 0x1000;
        std::memcpy(base + 0x2000, &slot, sizeof(slot));
    }
    ~MappedImage() { VirtualFree(base, 0, MEM_RELEASE); }
    uintptr_t address() const { return reinterpret_cast<uintptr_t>(base); }
};

const char* kGoodSymbols = R"toml(
build = "test-build"

[symbol.speed_object]
rva = 0x1000
bytes = "4A 8B ?? 18 04 00 00 C3"
memory = "code"
signature = "void* (void* session)"

[symbol.root_and_date]
rva = 0x1010
bytes = "48 8B 05 F1 1F 00 00 8B 98 D0 1D 00 00"
memory = "code"
values.root        = { at = 3, rip_relative = 7, type = "Root" }
values.date_offset = { at = 9, size = 4 }
values.opcode      = { at = 0, size = 1 }
values.modrm       = { at = 7, size = 2 }
values.head        = { at = 0, size = 8 }

[symbol.tick_slot]
rva = 0x2000
memory = "read"
points_to = 0x1000

[symbol.exported]
export = "Exported_fn"
bytes = "41 53"
memory = "code"

[symbol.root]
rva = 0x3008
memory = "write"
type = "Root"

[symbol.bss_tail]
rva = 0x3500
bytes = "00 00 ?? 00"
memory = "write"
)toml";

SymbolFile symbols(const std::string& text) {
    auto r = parse_symbols_text(text);
    if (!r.file) std::printf("  symbols error: %s\n", r.error.c_str());
    return r.file ? *r.file : SymbolFile{};
}

std::string parse_error(const std::string& text) {
    auto r = parse_symbols_text(text);
    return r.file ? std::string() : r.error;
}

// One symbol table appended to a file that names the build.
std::string with_symbol(const std::string& body) { return "build = \"test-build\"\n[symbol.s]\n" + body; }

std::vector<std::string> verify(const std::string& text, const ImageReader& reader) {
    std::string error;
    const auto image = PeImage::parse(reader, error);
    if (!image) {
        std::printf("  image error: %s\n", error.c_str());
        return {"no image"};
    }
    const SymbolVerification v = verify_symbols(symbols(text), *image);
    for (const auto& p : v.problems) std::printf("  (problem) %s\n", p.c_str());
    return v.problems;
}

// The digest `sha256` must hold for `size` bytes at `rva` of the test image.
std::string digest_at(const ImageReader& reader, uint32_t rva, size_t size, std::vector<size_t> any = {}) {
    std::vector<uint8_t> bytes(size);
    reader.read(rva, bytes.data(), size);
    for (size_t i : any) bytes[i] = 0;
    return sha256_bytes(bytes.data(), size);
}

uint64_t value_of(const VerifiedSymbol& s, const std::string& name) {
    for (const auto& [n, v] : s.values) {
        if (n == name) return v;
    }
    return ~0ull;
}

}  // namespace

anvil_test::Sequence main_sequence() {
    const TestImage test_image;
    std::string error;
    const auto file_reader = FileImageReader::from_bytes(test_image.file(), error);
    if (!file_reader) {
        std::printf("cannot build the test image: %s\n", error.c_str());
        co_return 1;
    }

    co_yield "symbols: sha256 verifies the bytes it covers and gives them to what runs later";
    anvil_test::guarded([&] {
        const std::string digest = digest_at(*file_reader, 0x1000, 8, {2});
        const std::string text = "build = \"test-build\"\n[symbol.speed_object]\nrva = 0x1000\nsha256 = \"" + digest +
                                 "\"\nsize = 8\nany = [2]\nmemory = \"code\"\nsignature = \"void* (void* session)\"\n";
        CHECK(verify(text, *file_reader).empty());
        SymbolFile file = symbols(text);
        CHECK(((file.symbols[0].bytes == std::vector<uint8_t>(8, 0)) && file.symbols[0].mask[2] == 0 && file.symbols[0].mask[3] == 0xFF));
        std::string image_error;
        const auto image = PeImage::parse(*file_reader, image_error);
        const SymbolVerification v = verify_symbols(file, *image);
        adopt_verified_bytes(file, v);
        CHECK((file.symbols[0].bytes[0] == 0x4A && file.symbols[0].bytes[7] == 0xC3));
    });

    co_yield "symbols: a wrong sha256 skips the symbol and names both digests";
    anvil_test::guarded([&] {
        const std::string wrong(64, 'A');
        const auto problems = verify("build = \"test-build\"\n[symbol.s]\nrva = 0x1000\nsha256 = \"" + wrong +
                                         "\"\nsize = 8\nmemory = \"code\"\n",
                                     *file_reader);
        CHECK((problems.size() == 1 && contains(problems[0], "SHA-256") && contains(problems[0], wrong)));
    });

    co_yield "symbols: a value of a sha256 symbol comes from the image and checks `is`";
    anvil_test::guarded([&] {
        const std::string digest = digest_at(*file_reader, 0x1010, 13);
        const std::string head = "build = \"test-build\"\n[symbol.s]\nrva = 0x1010\nsha256 = \"" + digest +
                                 "\"\nsize = 13\nmemory = \"code\"\n";
        std::string image_error;
        const auto image = PeImage::parse(*file_reader, image_error);
        const SymbolVerification v = verify_symbols(symbols(head + "values.date = { at = 9, size = 4, is = 0x1DD0 }\n"), *image);
        CHECK((v.ok() && value_of(v.symbols[0], "date") == 0x1DD0));
        const auto wrong = verify(head + "values.date = { at = 9, size = 4, is = 0x1DD4 }\n", *file_reader);
        CHECK((wrong.size() == 1 && contains(wrong[0], "declared 0x1DD4")));
    });

    co_yield "symbols: sha256 schema errors";
    anvil_test::guarded([] {
        const std::string hash(64, 'a');
        CHECK(contains(parse_error(with_symbol("rva = 1\nmemory = \"code\"\nsha256 = \"" + hash + "\"\n")), "needs 'size'"));
        CHECK(contains(parse_error(with_symbol("rva = 1\nmemory = \"code\"\nsha256 = \"ab\"\nsize = 2\n")), "64 hex digits"));
        CHECK(contains(parse_error(with_symbol("rva = 1\nmemory = \"code\"\nbytes = \"48\"\nsha256 = \"" + hash + "\"\nsize = 1\n")), "exclude each other"));
        CHECK(contains(parse_error(with_symbol("rva = 1\nmemory = \"code\"\nbytes = \"48\"\nsize = 1\n")), "go with sha256"));
        CHECK(contains(parse_error(with_symbol("rva = 1\nmemory = \"code\"\nsha256 = \"" + hash + "\"\nsize = 2\nany = [2]\n")), "inside the 2 bytes"));
        CHECK(contains(parse_error(with_symbol("rva = 1\nmemory = \"code\"\nsha256 = \"" + hash + "\"\nsize = 1\nany = [0]\n")), "at least one byte"));
    });

    co_yield "symbols: sha256, size and any may differ per build";
    anvil_test::guarded([&] {
        const std::string a(64, 'a'), b(64, 'b');
        SymbolFile f = symbols("builds = [\"one\", \"two\"]\n[symbol.s]\nmemory = \"code\"\n[symbol.s.build.\"one\"]\nrva = 0x10\nsha256 = \"" + a +
                               "\"\nsize = 4\n[symbol.s.build.\"two\"]\nrva = 0x20\nsha256 = \"" + b + "\"\nsize = 6\n");
        CHECK(f.symbols[0].bytes.size() == 4);
        CHECK((select_build(f, "two") && f.symbols[0].bytes.size() == 6 && f.symbols[0].sha256 == std::string(64, 'B')));
    });

    co_yield "symbols: the design example parses, ids follow declaration order";
    anvil_test::guarded([] {
        const SymbolFile f = symbols(R"toml(
build = "eu4-1.37.5-steam-win64"

[symbol.speed_object]                         # a function
rva = 0x8024D0
sha256 = "AE4C23FB37CE181F11EF2E3EAF4BAC498572CD06FA1783BB0BBCFE0FE93A1407"   # of the 8 bytes at rva
size = 8
memory = "code"                               # code | read | write
signature = "void* (void* session)"           # typed symbol in C/C++/Rust
note = "session vtable slot 0x100: returns the game-speed object"

[symbol.person_name_block]                    # a block for replace_block (Unicode Patch's person_name_hook)
rva = 0xA4B48C
sha256 = "ED07C7919201D8330C29CAA4A14741D1D517D92747563264246F875F3D31C295"
size = 26
memory = "code"
# resume = "<symbol>"                         # optional; default: the end of the block (0xA4B4A6 here)

[symbol.frontend_tick_slot]                   # a pointer slot
rva = 0x1D5A8E8
memory = "read"
points_to = 0x10D2E80

[symbol.root_and_date]                        # values taken from verified bytes
rva = 0x14321FC
sha256 = "1CB3A5F923B2390CEBF07440FFAC7742C7369FB6B8E4AE06E0DECBC38376D5D8"
size = 13
memory = "code"
values.root        = { at = 3, rip_relative = 7, type = "Root", is = 0x233FE78 }   # -> sym::root, Data<Root> at 0x233FE78
values.date_offset = { at = 9, size = 4, is = 0x1DD0 }                          # -> sym::root_and_date.date_offset = 0x1DD0

[symbol.local_example]                        # bytes: the local authoring form (an invented pattern, not eu4.exe's)
rva = 0x123400
bytes = "B8 2A 00 00 00 ?? C3"                # hex pairs, ?? = any byte; anvil check --fill turns it into sha256, size and any
memory = "code"

[symbol.physfs_get_write_dir]                 # by export name instead of RVA
export = "PHYSFS_getWriteDir"
signature = "const char* ()"
)toml");
        CHECK(f.build == "eu4-1.37.5-steam-win64");
        CHECK(f.symbols.size() == 6);
        if (f.symbols.size() != 6) return;
        const char* order[] = {"speed_object",  "person_name_block", "frontend_tick_slot",
                               "root_and_date", "local_example",     "physfs_get_write_dir"};
        for (uint32_t i = 0; i < 6; ++i) {
            CHECK(f.symbols[i].name == order[i]);
            CHECK(f.symbols[i].id == i);
        }
        CHECK(f.symbols[0].kind == SymbolKind::Function);
        CHECK(f.symbols[0].note == "session vtable slot 0x100: returns the game-speed object");
        CHECK(f.symbols[1].kind == SymbolKind::Site);
        CHECK(f.symbols[0].sha256 == "AE4C23FB37CE181F11EF2E3EAF4BAC498572CD06FA1783BB0BBCFE0FE93A1407");
        CHECK((f.symbols[1].bytes.size() == 26 && !f.symbols[1].sha256.empty()));
        CHECK(f.symbols[2].kind == SymbolKind::Slot);
        CHECK(f.symbols[2].points_to == 0x10D2E80u);
        CHECK(f.symbols[2].memory == MemoryKind::Read);
        CHECK(f.symbols[3].values.size() == 2);
        CHECK((f.symbols[3].values[0].name == "root" && f.symbols[3].values[0].rip_relative == 7));
        CHECK(f.symbols[3].values[0].type == "Root");
        CHECK((f.symbols[3].values[1].name == "date_offset" && f.symbols[3].values[1].size == 4));
        CHECK((f.symbols[3].values[0].is == 0x233FE78u && f.symbols[3].values[1].is == 0x1DD0u));
        CHECK((f.symbols[4].sha256.empty() && f.symbols[4].bytes.size() == 7 && f.symbols[4].mask[5] == 0));
        CHECK((f.symbols[5].export_name == "PHYSFS_getWriteDir" && !f.symbols[5].rva));
        CHECK(f.find("root_and_date") == &f.symbols[3]);
        CHECK(f.find("nope") == nullptr);
    });

    co_yield "symbols: declaration order, not key order, gives ids";
    anvil_test::guarded([] {
        const SymbolFile f = symbols("build = \"b\"\n"
                                     "[symbol.zeta]\nrva = 1\nbytes = \"C3\"\nmemory = \"code\"\n"
                                     "[symbol.alpha]\nrva = 2\nbytes = \"C3\"\nmemory = \"code\"\n"
                                     "[symbol.mid]\nrva = 3\nbytes = \"C3\"\nmemory = \"code\"\n");
        CHECK(f.symbols.size() == 3);
        if (f.symbols.size() != 3) return;
        CHECK((f.symbols[0].name == "zeta" && f.symbols[1].name == "alpha" && f.symbols[2].name == "mid"));
    });

    co_yield "symbols: bytes with ?? build a mask";
    anvil_test::guarded([] {
        const SymbolFile f = symbols(with_symbol("rva = 0x10\nbytes = \"48??8B\"\nmemory = \"code\"\n"));
        CHECK(f.symbols.size() == 1);
        if (f.symbols.empty()) return;
        CHECK((f.symbols[0].bytes == std::vector<uint8_t>{0x48, 0x00, 0x8B}));
        CHECK((f.symbols[0].mask == std::vector<uint8_t>{0xFF, 0x00, 0xFF}));
    });

    co_yield "symbols: resume names another symbol";
    anvil_test::guarded([] {
        const SymbolFile f = symbols("build = \"b\"\n"
                                     "[symbol.block]\nrva = 0x10\nbytes = \"90 90\"\nmemory = \"code\"\nresume = \"after\"\n"
                                     "[symbol.after]\nrva = 0x20\nbytes = \"C3\"\nmemory = \"code\"\n");
        CHECK((f.symbols.size() == 2 && f.symbols[0].resume == "after"));
    });

    co_yield "symbols: schema errors";
    anvil_test::guarded([] {
        const std::string site = "rva = 0x1000\nbytes = \"C3\"\nmemory = \"code\"\n";
        CHECK(contains(parse_error("build = \"b\"\nextra = 1\n"), "unknown key 'extra'"));
        CHECK(contains(parse_error(with_symbol(site + "offset = 4\n")), "symbol s: unknown key 'offset'"));
        CHECK(contains(parse_error(with_symbol(site + "values.v = { at = 0, size = 1, sign = true }\n")),
                       "values.v: unknown key 'sign'"));
        CHECK(contains(parse_error("[symbol.s]\n" + site), "missing 'build'"));
        CHECK(contains(parse_error("build = 3\n"), "build must be a string"));
        CHECK(contains(parse_error("build = \"b\"\n[symbol.Bad_Name]\n" + site), "must match [a-z][a-z0-9_]*"));
        CHECK(contains(parse_error(with_symbol(site + "export = \"F\"\n")), "exactly one of 'rva' and 'export'"));
        CHECK(contains(parse_error(with_symbol("bytes = \"C3\"\nmemory = \"code\"\n")), "exactly one of 'rva' and 'export'"));
        CHECK(contains(parse_error(with_symbol("rva = 0\nbytes = \"C3\"\nmemory = \"code\"\n")), "rva must not be 0"));
        CHECK(contains(parse_error(with_symbol("rva = 0x100000000\nbytes = \"C3\"\nmemory = \"code\"\n")),
                       "rva must be an integer"));
        CHECK(contains(parse_error(with_symbol("rva = \"0x10\"\nbytes = \"C3\"\nmemory = \"code\"\n")),
                       "rva must be an integer"));
        CHECK(contains(parse_error(with_symbol("rva = 0x10\nbytes = \"?? ??\"\nmemory = \"code\"\n")), "at least one byte"));
        CHECK(contains(parse_error(with_symbol("rva = 0x10\nbytes = \"48 8\"\nmemory = \"code\"\n")), "pairs of hex digits"));
        CHECK(contains(parse_error(with_symbol("rva = 0x10\nbytes = \"48 ZZ\"\nmemory = \"code\"\n")), "'ZZ' is not a hex byte"));
        CHECK(contains(parse_error(with_symbol("rva = 0x10\nbytes = \"4? 00\"\nmemory = \"code\"\n")), "'4?' is not a hex byte"));
        CHECK(contains(parse_error(with_symbol("rva = 0x10\nbytes = \"C3\"\nmemory = \"exec\"\n")),
                       "memory must be \"code\", \"read\" or \"write\""));
        CHECK(contains(parse_error(with_symbol("rva = 0x10\nbytes = \"C3\"\n")), "needs 'memory'"));
        CHECK(contains(parse_error(with_symbol("rva = 0x10\nmemory = \"code\"\n")), "needs 'bytes', 'sha256' or 'points_to'"));
        CHECK(contains(parse_error(with_symbol("rva = 0x10\nmemory = \"read\"\npoints_to = 0x20\nsignature = \"void ()\"\n")),
                       "more than one of"));
        CHECK(contains(parse_error(with_symbol(site + "signature = \"void*\"\n")), "must look like"));
        CHECK(contains(parse_error(with_symbol(site + "signature = \"void (int\"\n")), "must look like"));
        CHECK(contains(parse_error(with_symbol(site + "signature = \"(int)\"\n")), "must look like"));
        CHECK(parse_error(with_symbol(site + "signature = \"void (*)(int) (int (*cb)(void*), size_t)\"\n")).empty());
        CHECK(contains(parse_error(with_symbol(site + "resume = \"nowhere\"\n")), "'nowhere', which is not declared"));
        CHECK(contains(parse_error(with_symbol(site + "resume = \"s\"\n")), "resume names the symbol itself"));
        CHECK(contains(parse_error(with_symbol("export = \"F\"\nresume = \"s\"\n")), "resume needs 'bytes'"));
        CHECK(contains(parse_error(with_symbol(site + "note = 3\n")), "note must be a string"));
        CHECK(contains(parse_error(with_symbol(site + "values = 3\n")), "values must be a table"));
        CHECK(contains(parse_error("build = \"b\"\nsymbol = 3\n"), "symbol must be a table"));
        CHECK(contains(parse_error("build = \"b\"\nsymbol = [1]\n"), "symbol must be a table"));
        CHECK(contains(parse_error("build = \"b\"\n[symbol.s\n"), "symbols.toml:"));
    });

    co_yield "symbols: a size-8 value's is can be 2^63 or more as a hex string (anvil#545 Y4)";
    anvil_test::guarded([] {
        const std::string mov = "rva = 0x1010\nmemory = \"code\"\nbytes = \"48 B8 00 00 00 00 00 00 00 80\"\n";
        const SymbolFile big = symbols(with_symbol(mov + "values.imm = { at = 2, size = 8, is = \"0x8000000000000000\" }\n"));
        CHECK((big.symbols.size() == 1 && big.symbols[0].values.size() == 1 &&
              big.symbols[0].values[0].is == std::optional<uint64_t>(0x8000000000000000ull)));
        const SymbolFile max = symbols(with_symbol(mov + "values.imm = { at = 2, size = 8, is = \"0XFFFFFFFFFFFFFFFF\" }\n"));
        CHECK((max.symbols.size() == 1 && max.symbols[0].values[0].is == std::optional<uint64_t>(~0ull)));
        const SymbolFile small = symbols(with_symbol(mov + "values.imm = { at = 2, size = 8, is = 0x80 }\n"));
        CHECK((small.symbols.size() == 1 && small.symbols[0].values[0].is == std::optional<uint64_t>(0x80)));
        for (const char* wrong : {"-1", "\"0x\"", "\"12\"", "\"0x10000000000000000\"", "\"0x12g4\"", "1.5"}) {
            CHECK(contains(parse_error(with_symbol(mov + "values.imm = { at = 2, size = 8, is = " + wrong + " }\n")),
                           "values.imm.is must be a non-negative integer"));
        }
    });

    co_yield "symbols: values must lie on fixed bytes";
    anvil_test::guarded([] {
        const std::string load = "rva = 0x1010\nmemory = \"code\"\nbytes = \"48 8B 05 ?? ?? ?? ?? 8B 98 D0 2E 00 00\"\n";
        CHECK(contains(parse_error(with_symbol(load + "values.root = { at = 3, rip_relative = 7 }\n")),
                       "byte +0x3 is \"??\"; values must lie on fixed bytes"));
        CHECK(contains(parse_error(with_symbol(load + "values.part = { at = 5, size = 4 }\n")), "values must lie on fixed bytes"));
        CHECK(parse_error(with_symbol(load + "values.date_offset = { at = 9, size = 4 }\n")).empty());
        CHECK(contains(parse_error(with_symbol(load + "values.x = { at = 10, size = 4 }\n")), "lie outside the declared 13 bytes"));
        CHECK(contains(parse_error(with_symbol(load + "values.x = { at = 13, size = 1 }\n")), "lie outside"));
        CHECK(contains(parse_error(with_symbol(load + "values.x = { at = 9, size = 3 }\n")), "size must be 1, 2, 4 or 8"));
        CHECK(contains(parse_error(with_symbol(load + "values.x = { at = 9 }\n")), "exactly one of 'size' and 'rip_relative'"));
        CHECK(contains(parse_error(with_symbol(load + "values.x = { at = 9, size = 4, rip_relative = 13 }\n")),
                       "exactly one of 'size' and 'rip_relative'"));
        CHECK(contains(parse_error(with_symbol(load + "values.x = { size = 4 }\n")), "missing 'at'"));
        CHECK(contains(parse_error(with_symbol("rva = 0x1010\nmemory = \"code\"\nbytes = \"48 8B 05 F1 1F 00 00\"\n"
                                               "values.x = { at = 3, rip_relative = 6 }\n")),
                       "at least at + 4"));
        CHECK(contains(parse_error(with_symbol("rva = 0x2000\nmemory = \"read\"\npoints_to = 0x1000\n"
                                               "values.x = { at = 0, size = 8 }\n")),
                       "does not declare"));
        CHECK(contains(parse_error(with_symbol(load + "values.Root = { at = 9, size = 4 }\n")), "value name 'Root'"));
        CHECK(contains(parse_error(with_symbol(load + "values.x = 4\n")), "values.x must be a table"));
    });

    co_yield "symbols: `changes` lists the symbols the plugin changes";
    anvil_test::guarded([] {
        const std::string two = "build = \"b\"\nchanges = %\n"
                                "[symbol.one]\nrva = 0x1000\nbytes = \"48 8B\"\nmemory = \"code\"\n"
                                "[symbol.two]\nrva = 0x1010\nbytes = \"48 8B\"\nmemory = \"code\"\n";
        const auto with = [&](const std::string& list) { return std::string(two).replace(two.find('%'), 1, list); };
        const SymbolFile file = symbols(with("[\"two\"]"));
        CHECK((file.symbols.size() == 2 && !file.symbols[0].changed && file.symbols[1].changed));
        const SymbolFile none = symbols(with("[]"));
        CHECK((none.symbols.size() == 2 && !none.symbols[0].changed && !none.symbols[1].changed));
        for (const Symbol& s : symbols(kGoodSymbols).symbols) CHECK(s.changed);  // without the list: any of them
        CHECK(contains(parse_error(with("\"two\"")), "changes must be a list"));
        CHECK(contains(parse_error(with("[2]")), "changes[] must be a string"));
        CHECK(contains(parse_error(with("[\"three\"]")), "changes names 'three', which is not declared"));
        CHECK(contains(parse_error(with("[\"two\", \"two\"]")), "changes lists two twice"));
        CHECK(parse_symbols_text(with("[\"three\"]")).line == 2);
    });

    co_yield "symbols: several builds share a declaration, rva, bytes and points_to per build";
    anvil_test::guarded([] {
        const std::string text = "builds = [\"build-a\", \"build-b\"]\n"
                                 "[symbol.s]\n"
                                 "memory = \"code\"\n"
                                 "values.op = { at = 0, size = 1 }\n"
                                 "bytes = \"48 8B\"\n"
                                 "build.\"build-a\" = { rva = 0x1000 }\n"
                                 "build.\"build-b\" = { rva = 0x1010 }\n"
                                 "[symbol.t]\n"
                                 "memory = \"code\"\n"
                                 "values.reg = { at = 2, size = 1 }\n"
                                 "[symbol.t.build.\"build-a\"]\n"
                                 "rva = 0x1000\n"
                                 "bytes = \"48 8B 81\"\n"
                                 "[symbol.t.build.\"build-b\"]\n"
                                 "rva = 0x1010\n"
                                 "bytes = \"48 8B 05\"\n";
        auto file = symbols(text);
        CHECK((file.builds_listed && file.builds.size() == 2 && file.build == "build-a" && file.build_line == 1));
        CHECK(file.build_words() == "builds build-a, build-b");
        CHECK((file.symbols.size() == 2 && file.symbols[0].placements.size() == 2));
        CHECK((file.symbols[0].rva == 0x1000u && file.symbols[0].bytes.size() == 2 && file.symbols[0].placement_line == 6));
        CHECK((file.symbols[1].bytes[2] == 0x81 && file.symbols[1].placement_line == 11 && file.symbols[1].line == 8));
        CHECK((select_build(file, "build-b") && file.build == "build-b"));
        CHECK((file.symbols[0].rva == 0x1010u && file.symbols[0].placement_line == 7));
        CHECK((file.symbols[1].rva == 0x1010u && file.symbols[1].bytes[2] == 0x05 && file.symbols[1].placement_line == 14));
        CHECK((!select_build(file, "build-c") && file.build == "build-b"));
        // A file with `build` has one placement, without a table of its own.
        const SymbolFile one = symbols(kGoodSymbols);
        CHECK((!one.builds_listed && one.builds.size() == 1 && one.symbols[0].placements.size() == 1 &&
              one.symbols[0].placement_line == 0));
        // Everything shared: an export with the same bytes in every build needs no tables.
        CHECK(parse_error("builds = [\"a\", \"b\"]\n[symbol.f]\nexport = \"F\"\nbytes = \"40 53\"\nmemory = \"code\"\n").empty());
        // A slot whose pointer differs.
        CHECK(parse_error("builds = [\"a\", \"b\"]\n[symbol.slot]\nmemory = \"read\"\n"
                          "build.\"a\" = { rva = 0x2000, points_to = 0x1000 }\nbuild.\"b\" = { rva = 0x2008, points_to = 0x1010 }\n")
                  .empty());
    });

    co_yield "symbols: several builds, schema errors";
    anvil_test::guarded([] {
        const std::string head = "builds = [\"a\", \"b\"]\n[symbol.s]\nmemory = \"code\"\n";
        CHECK(contains(parse_error("build = \"a\"\nbuilds = [\"a\"]\n"), "either 'build' or 'builds'"));
        CHECK(contains(parse_error("builds = []\n"), "builds must be a list of build ids"));
        CHECK(contains(parse_error("builds = \"a\"\n"), "builds must be a list of build ids"));
        CHECK(contains(parse_error("builds = [\"a\", 3]\n"), "builds[] must be a string"));
        CHECK(contains(parse_error("builds = [\"a\", \"a\"]\n"), "builds lists a twice"));
        CHECK(contains(parse_error("build = \"a\"\n[symbol.s]\nmemory = \"code\"\nbuild.\"a\" = { rva = 0x10, bytes = \"C3\" }\n"),
                       "need the list of builds at the top"));
        CHECK(contains(parse_error(head + "bytes = \"C3\"\nbuild.\"a\" = { rva = 0x10 }\nbuild.\"c\" = { rva = 0x10 }\n"),
                       "symbol s: build.\"c\": builds does not list c"));
        CHECK(contains(parse_error(head + "bytes = \"C3\"\nbuild.\"a\" = { rva = 0x10, memory = \"read\" }\n"),
                       "build.\"a\": unknown key 'memory'"));
        CHECK(contains(parse_error(head + "bytes = \"C3\"\nbuild.\"a\" = { rva = 0x10, bytes = \"C3\" }\n"),
                       "build.\"a\": bytes is already given for every build"));
        CHECK(contains(parse_error(head + "bytes = \"C3\"\nbuild = 3\n"), "build must be a table"));
        CHECK(contains(parse_error(head + "bytes = \"C3\"\nbuild.\"a\" = 3\n"), "build.\"a\" must be a table"));
        CHECK(contains(parse_error(head + "bytes = \"C3\"\nbuild.\"a\" = { rva = 0x10 }\n"),
                       "symbol s: in build b: needs exactly one of 'rva' and 'export'"));
        CHECK(contains(parse_error(head + "values.x = { at = 2, size = 1 }\nbuild.\"a\" = { rva = 0x10, bytes = \"48 8B 05\" }\n"
                                          "build.\"b\" = { rva = 0x10, bytes = \"48 8B\" }\n"),
                       "in build b: values.x: bytes +0x2..0x3 lie outside the declared 2 bytes"));
        CHECK(contains(parse_error("builds = [\"a\", \"b\"]\n[symbol.s]\nmemory = \"read\"\nrva = 0x10\n"
                                   "build.\"a\" = { points_to = 0x20 }\nbuild.\"b\" = { bytes = \"00\" }\n"),
                       "in build b: is a site here and a slot in a; give points_to for every build or for none"));
        // Lines: the key of the build's table, or the value's.
        auto line_of = [](const std::string& text) { return parse_symbols_text(text).line; };
        CHECK(line_of(head + "bytes = \"C3\"\nbuild.\"a\" = { rva = 0x10 }\nbuild.\"b\" = { rva = 0 }\n") == 6);
        CHECK(line_of(head + "bytes = \"C3\"\nbuild.\"a\" = { rva = 0x10 }\n") == 2);
        CHECK(line_of(head + "values.x = { at = 2, size = 1 }\nbuild.\"a\" = { rva = 0x10, bytes = \"48 8B 05\" }\n"
                             "build.\"b\" = { rva = 0x10, bytes = \"48 8B\" }\n") == 4);
        CHECK(line_of(head + "\n[symbol.s.build.\"a\"]\nrva = 0x10\nbytes = \"C3\"\n[symbol.s.build.\"b\"]\nbytes = \"C3\"\n") == 8);
    });

    co_yield "symbols: a symbol absent on a build (#193)";
    anvil_test::guarded([] {
        const std::string text = "builds = [\"build-a\", \"build-b\"]\n"
                                 "[symbol.lobby]\n"
                                 "memory = \"code\"\n"
                                 "signature = \"void (void* lobby)\"\n"
                                 "rva = 0x1000\n"
                                 "bytes = \"48 8B\"\n"
                                 "values.op = { at = 0, size = 1 }\n"
                                 "absent = [\"build-a\"]\n"
                                 "[symbol.frame]\n"
                                 "memory = \"code\"\n"
                                 "bytes = \"48 8B\"\n"
                                 "build.\"build-a\" = { rva = 0x1000 }\n"
                                 "build.\"build-b\" = { rva = 0x1010 }\n";
        auto file = symbols(text);
        CHECK((file.symbols.size() == 2 && file.symbols[0].placements.size() == 2));
        const Symbol& lobby = file.symbols[0];
        CHECK((lobby.absent && !lobby.rva && lobby.bytes.empty() && lobby.kind == SymbolKind::Function));
        CHECK((lobby.placements[0].absent && !lobby.placements[1].absent && lobby.values.size() == 1));
        CHECK((!file.symbols[1].absent && file.symbols[1].rva == 0x1000u));
        CHECK((select_build(file, "build-b") && !file.symbols[0].absent && file.symbols[0].rva == 0x1000u &&
              file.symbols[0].bytes.size() == 2));
        CHECK((select_build(file, "build-a") && file.symbols[0].absent && !file.symbols[0].rva));

        const std::string head = "builds = [\"a\", \"b\"]\n[symbol.s]\nmemory = \"code\"\nrva = 0x10\nbytes = \"C3\"\n";
        CHECK(contains(parse_error("build = \"a\"\n[symbol.s]\nmemory = \"code\"\nrva = 0x10\nbytes = \"C3\"\nabsent = [\"a\"]\n"),
                       "absent needs the list of builds at the top"));
        CHECK(contains(parse_error(head + "absent = [\"c\"]\n"), "absent: builds does not list c"));
        CHECK(contains(parse_error(head + "absent = [\"a\", \"b\"]\n"), "absent lists every build; remove the symbol"));
        CHECK(contains(parse_error(head + "absent = [\"a\", \"a\"]\n"), "absent lists a twice"));
        CHECK(contains(parse_error(head + "absent = []\n"), "absent must be a list of build ids"));
        CHECK(contains(parse_error(head + "absent = \"a\"\n"), "absent must be a list of build ids"));
        CHECK(contains(parse_error("builds = [\"a\", \"b\"]\n[symbol.s]\nmemory = \"code\"\nbytes = \"C3\"\nabsent = [\"b\"]\n"
                                   "build.\"a\" = { rva = 0x10 }\nbuild.\"b\" = { rva = 0x20 }\n"),
                       "build.\"b\": absent lists b"));
        // The builds the symbol is in still follow every rule: here a needs an rva.
        CHECK(contains(parse_error("builds = [\"a\", \"b\"]\n[symbol.s]\nmemory = \"code\"\nbytes = \"C3\"\nabsent = [\"b\"]\n"),
                       "symbol s: in build a: needs exactly one of 'rva' and 'export'"));
        // An absent build needs nothing: only b gives an rva.
        CHECK(parse_error("builds = [\"a\", \"b\"]\n[symbol.s]\nmemory = \"code\"\nbytes = \"C3\"\nabsent = [\"a\"]\n"
                          "build.\"b\" = { rva = 0x10 }\n")
                  .empty());
        // A block resumes at a symbol that is in every build the block is in.
        const std::string block = "builds = [\"a\", \"b\"]\n[symbol.block]\nrva = 0x10\nbytes = \"90 90\"\nmemory = \"code\"\n"
                                  "resume = \"after\"\n";
        CHECK(contains(parse_error(block + "[symbol.after]\nrva = 0x20\nbytes = \"C3\"\nmemory = \"code\"\nabsent = [\"b\"]\n"),
                       "resume names 'after', which is absent in build b"));
        CHECK(parse_error(block + "absent = [\"b\"]\n[symbol.after]\nrva = 0x20\nbytes = \"C3\"\nmemory = \"code\"\n"
                                  "absent = [\"b\"]\n")
                  .empty());
    });

    co_yield "image: the file reader maps sections and zero-fills past raw data";
    anvil_test::guarded([&] {
        uint8_t bytes[4] = {1, 1, 1, 1};
        CHECK(file_reader->read(0x3500, bytes, 4));
        CHECK((bytes[0] == 0 && bytes[3] == 0));
        uint8_t code[8] = {};
        CHECK((file_reader->read(0x1000, code, 8) && code[0] == 0x4A && code[7] == 0xC3));
        CHECK(!file_reader->read(TestImage::kSize - 1, bytes, 2));
        CHECK(file_reader->base() == TestImage::kPreferredBase);
        std::string e;
        CHECK((!FileImageReader::from_bytes(std::vector<uint8_t>(64), e) && !e.empty()));
        auto truncated = test_image.file();
        truncated.resize(0x500);  // .data's raw bytes are gone
        CHECK((!FileImageReader::from_bytes(truncated, e) && contains(e, "past the end of the file")));
    });

    co_yield "image: sections, kinds and exports";
    anvil_test::guarded([&] {
        std::string e;
        const auto image = PeImage::parse(*file_reader, e);
        CHECK(image.has_value());
        if (!image) return;
        CHECK(image->sections().size() == 3);
        CHECK((image->section_of(0x1000, 8) != nullptr && image->section_of(0x1000, 8)->kind == MemoryKind::Code));
        CHECK(image->section_of(0x2000, 8)->kind == MemoryKind::Read);
        CHECK(image->section_of(0x3FF8, 8)->kind == MemoryKind::Write);
        CHECK(image->section_of(0x10FC, 8) == nullptr);  // crosses the end of .text
        CHECK(image->section_of(0x100, 1) == nullptr);   // headers
        CHECK((image->find_export("Exported_fn", e) == 0x1040u && e.empty()));
        CHECK((!image->find_export("Exported", e) && e.empty()));
        CHECK((!image->find_export("Exported_fn2", e) && e.empty()));
        CHECK((!image->find_export("Forwarded_fn", e) && contains(e, "forwarded")));
    });

    co_yield "verify: every kind passes on the file image, values computed";
    anvil_test::guarded([&] {
        std::string e;
        const auto image = PeImage::parse(*file_reader, e);
        const SymbolVerification v = verify_symbols(symbols(kGoodSymbols), *image);
        for (const auto& p : v.problems) std::printf("  (problem) %s\n", p.c_str());
        CHECK(v.ok());
        CHECK(v.symbols.size() == 6);
        if (v.symbols.size() != 6) return;
        CHECK(v.symbols[0].rva == 0x1000);
        CHECK(value_of(v.symbols[1], "root") == 0x3008);
        CHECK(value_of(v.symbols[1], "date_offset") == 0x1DD0);
        CHECK(value_of(v.symbols[1], "opcode") == 0x48);
        CHECK(value_of(v.symbols[1], "modrm") == 0x988B);
        CHECK(value_of(v.symbols[1], "head") == 0x8B00001FF1058B48ull);
        CHECK(v.symbols[3].rva == 0x1040);  // resolved export
    });

    co_yield "verify: mismatches name the symbol, the rva and the first differing byte";
    anvil_test::guarded([&] {
        auto problems = verify(with_symbol("rva = 0x1000\nbytes = \"4A 8B 80 18 04 00 00 C4\"\nmemory = \"code\"\n"),
                               *file_reader);
        CHECK(problems.size() == 1);
        if (!problems.empty()) {
            CHECK(contains(problems[0], "symbol s (rva 0x1000): byte +0x2 (rva 0x1002) expected 0x80, found 0x81"));
        }
        // ?? accepts any byte
        CHECK(verify(with_symbol("rva = 0x1000\nbytes = \"4A 8B ?? ?? 04\"\nmemory = \"code\"\n"), *file_reader).empty());
    });

    co_yield "verify: memory kind against the section flags";
    anvil_test::guarded([&] {
        auto problems = verify(with_symbol("rva = 0x1000\nbytes = \"4A\"\nmemory = \"read\"\n"), *file_reader);
        CHECK((problems.size() == 1 && contains(problems[0], "declared read memory, section .text is code")));
        problems = verify(with_symbol("rva = 0x2000\nmemory = \"write\"\npoints_to = 0x1000\n"), *file_reader);
        CHECK((problems.size() == 1 && contains(problems[0], "declared write memory, section .rdata is read")));
        problems = verify(with_symbol("rva = 0x3008\nmemory = \"code\"\ntype = \"Root\"\n"), *file_reader);
        CHECK((problems.size() == 1 && contains(problems[0], "declared code memory, section .data is write")));
        problems = verify(with_symbol("rva = 0x10FC\nbytes = \"00 00 00 00 00 00 00 00\"\nmemory = \"code\"\n"), *file_reader);
        CHECK((problems.size() == 1 && contains(problems[0], "do not lie inside one section")));
        problems = verify(with_symbol("rva = 0x5000\nbytes = \"00\"\nmemory = \"code\"\n"), *file_reader);
        CHECK((problems.size() == 1 && contains(problems[0], "do not lie inside one section")));
    });

    co_yield "verify: points_to compares the stored pointer minus the image base";
    anvil_test::guarded([&] {
        auto problems = verify(with_symbol("rva = 0x2000\nmemory = \"read\"\npoints_to = 0x1008\n"), *file_reader);
        CHECK((problems.size() == 1 && contains(problems[0], "points to rva 0x1000, expected rva 0x1008")));
        problems = verify(with_symbol("rva = 0x2100\nmemory = \"read\"\npoints_to = 0x1000\n"), *file_reader);
        CHECK((problems.size() == 1 && contains(problems[0], "(outside the image)")));
    });

    co_yield "verify: exports";
    anvil_test::guarded([&] {
        CHECK(verify(with_symbol("export = \"Exported_fn\"\nsignature = \"void ()\"\n"), *file_reader).empty());
        auto problems = verify(with_symbol("export = \"Exported_fn\"\nbytes = \"41 54\"\n"), *file_reader);
        CHECK((problems.size() == 1 && contains(problems[0], "symbol s (export Exported_fn, rva 0x1040): byte +0x1")));
        problems = verify(with_symbol("export = \"Exported_fn\"\nmemory = \"read\"\n"), *file_reader);
        CHECK((problems.size() == 1 && contains(problems[0], "declared read memory")));
        problems = verify(with_symbol("export = \"Missing_fn\"\n"), *file_reader);
        CHECK((problems.size() == 1 && contains(problems[0], "export Missing_fn not found")));
        problems = verify(with_symbol("export = \"Forwarded_fn\"\n"), *file_reader);
        CHECK((problems.size() == 1 && contains(problems[0], "forwarded")));
    });

    co_yield "verify: a RIP-relative value outside the image fails";
    anvil_test::guarded([&] {
        auto problems = verify(with_symbol("rva = 0x1020\nbytes = \"48 8B 05 00 00 00 10\"\nmemory = \"code\"\n"
                                           "values.far = { at = 3, rip_relative = 7 }\n"),
                               *file_reader);
        CHECK((problems.size() == 1 && contains(problems[0], "value far points outside the image")));
    });

    co_yield "verify: every failing symbol is reported, ids stay aligned";
    anvil_test::guarded([&] {
        std::string e;
        const auto image = PeImage::parse(*file_reader, e);
        const SymbolVerification v = verify_symbols(
            symbols("build = \"b\"\n"
                    "[symbol.a]\nexport = \"Missing_fn\"\n"
                    "[symbol.b]\nrva = 0x1000\nbytes = \"00\"\nmemory = \"code\"\n"
                    "[symbol.c]\nexport = \"Exported_fn\"\n"),
            *image);
        CHECK(v.problems.size() == 2);
        CHECK((v.symbols.size() == 3 && v.symbols[2].rva == 0x1040));
    });

    co_yield "verify: the same rules on the image mapped in memory";
    anvil_test::guarded([&] {
        const MappedImage mapped(test_image);
        const MemoryImageReader reader(mapped.address(), TestImage::kSize);
        CHECK(reader.base() == mapped.address());
        CHECK(verify(kGoodSymbols, reader).empty());
        uint8_t byte = 0;
        CHECK(!reader.read(TestImage::kSize, &byte, 1));
        CHECK(!reader.read(0xFFFFFFFFu, &byte, 2));
    });

    co_yield "loader: bytes another plugin changed are compared in their original form";
    anvil_test::guarded([&] {
        const MappedImage mapped(test_image);
        ChangeRegistry patches(mapped.address(), TestImage::kSize);
        const uint8_t original[] = {0x4A, 0x8B, 0x81, 0x18, 0x04, 0x00, 0x00, 0xC3};
        const uint8_t nops[] = {0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
        const ChangeTarget at{mapped.address() + 0x1000, true, original, nullptr, sizeof(original)};
        CHECK(patches.patch_bytes(patches.owner("other"), at, nops, sizeof(nops)) == ChangeStatus::Ok);
        CHECK(mapped.base[0x1000] == 0x90);

        const MemoryImageReader live(mapped.address(), TestImage::kSize);
        const auto live_problems = verify(kGoodSymbols, live);
        CHECK((live_problems.size() == 1 && contains(live_problems[0], "symbol speed_object")));
        const OriginalImageReader shipped(patches, mapped.address());
        CHECK(verify(kGoodSymbols, shipped).empty());
        uint8_t copy[10] = {};
        CHECK(patches.read_original(mapped.address() + 0xFFF, copy, sizeof(copy)));
        CHECK((copy[1] == 0x4A && copy[8] == 0xC3));
        CHECK(!patches.read_original(mapped.address() + TestImage::kSize - 4, copy, 8));
    });

    co_yield "loader: the plugin check applies the build of symbols.toml";
    anvil_test::guarded([&] {
        const MappedImage mapped(test_image);
        ChangeRegistry patches(mapped.address(), TestImage::kSize);
        const auto folder = std::filesystem::temp_directory_path() /
                            ("anvil-symbols-tests-" + std::to_string(GetCurrentProcessId()));
        std::filesystem::create_directories(folder);
        const auto file = folder / "symbols.toml";
        {
            std::ofstream out(file, std::ios::binary);
            out << "\xEF\xBB\xBF" << kGoodSymbols;  // with a UTF-8 BOM
        }
        std::ofstream(folder / "plugin.toml", std::ios::binary)
            << "id = \"probe\"\nname = \"Probe\"\nversion = \"1.0.0\"\napi = 2\nentry = \"probe.dll\"\nphase = \"main\"\n"
               "affects_gameplay = false\nsymbols = \"symbols.toml\"\n";
        std::ofstream(folder / "probe.dll", std::ios::binary) << "MZ";
        // The loader's one check of a plugin folder (ADR 0014), against the game as it shipped:
        // why it cannot load, and with none the verified symbols and the file with their bytes.
        const auto checked = [&](const char* build, SymbolVerification* verified = nullptr, SymbolFile* declared = nullptr,
                                 i18n::Message unknown = i18n::Message("build_unknown", {})) {
            const OriginalImageReader reader(patches, mapped.address());
            const PluginCheck check = check_plugin_folder(folder, game_image(reader, build, std::move(unknown)));
            if (check.skip.empty() && check.symbols) {
                if (verified != nullptr) *verified = check.verification;
                if (declared != nullptr) {
                    *declared = *check.symbols;
                    adopt_verified_bytes(*declared, check.verification);
                }
            }
            return check.skip;
        };
        SymbolVerification verified;
        CHECK(checked("test-build", &verified).empty());
        CHECK((verified.symbols.size() == 6 && value_of(verified.symbols[1], "root") == 0x3008));
        CHECK(contains(english(checked(nullptr)), "Anvil doesn't know this eu4.exe"));
        CHECK(contains(english(checked(nullptr, nullptr, nullptr, i18n::Message("build_unknown_gog", {known_gog_version()}))),
                       "(Anvil runs on 1.37.5.2). If it was changed, in GOG Galaxy"));
        // Both GOG builds of 1.37.5 are known, by header and by hash; the advice names the newer one.
        const KnownBuild* gog0 = find_known_build_by_sha256(
            "5F4145CE5FF9A4140CC4D14440920382B698DD91E1CDAE1D1DC053357D9388EE");
        CHECK((gog0 != nullptr && std::string_view(gog0->id) == "eu4-1.37.5.0-gog-win64"));
        PeIdentity gog0_header;
        gog0_header.pe_timestamp = 0x66FE67E2u;
        gog0_header.size_of_image = 0x25C3000u;
        gog0_header.pe_checksum = 0x0249D09Eu;
        gog0_header.entry_point_rva = 0x1A1D448u;
        CHECK(find_known_build(gog0_header) == gog0);
        CHECK(known_gog_version() == "1.37.5.2");
        // The folder holds probe.dll, which is neither EU4's nor Anvil's: the reason names it.
        const auto first_part = [&] { return i18n::unknown_build_parts(unknown_build_reason(folder)).front().code; };
        CHECK(unknown_build_reason(folder).code == "build_dlls");
        CHECK(first_part() == "build_unknown");
        std::ofstream(folder / "goggame-2057001589.info") << "{}";
        CHECK(first_part() == "build_unknown_gog");
        CHECK(contains(english(checked("eu4-9.9.9")),
                       "symbols.toml is for build test-build, the game is eu4-9.9.9"));
        {
            std::ofstream out(file, std::ios::binary);
            out << "build = \"test-build\"\n[symbol.s]\nrva = 0x1000\nbytes = \"00\"\nmemory = \"code\"\n"
                   "[symbol.t]\nrva = 0x1000\nbytes = \"01\"\nmemory = \"code\"\n";
        }
        const std::string reason = english(checked("test-build"));
        CHECK((contains(reason, "symbol s (rva 0x1000): byte +0x0") && contains(reason, "and 1 more")));
        // Several builds: the game's build is selected and verified.
        {
            std::ofstream out(file, std::ios::binary);
            out << "builds = [\"build-a\", \"build-b\"]\n[symbol.s]\nmemory = \"code\"\nvalues.reg = { at = 2, size = 1 }\n"
                   "build.\"build-a\" = { rva = 0x1000, bytes = \"4A 8B 81\" }\n"
                   "build.\"build-b\" = { rva = 0x1010, bytes = \"48 8B 05\" }\n";
        }
        SymbolFile declared;
        CHECK(checked("build-b", &verified, &declared).empty());
        CHECK((declared.build == "build-b" && verified.symbols[0].rva == 0x1010 && value_of(verified.symbols[0], "reg") == 0x05));
        CHECK(checked("build-a", &verified).empty());
        CHECK((verified.symbols[0].rva == 0x1000 && value_of(verified.symbols[0], "reg") == 0x81));
        CHECK(contains(english(checked("build-c")),
                       "symbols.toml is for builds build-a, build-b, the game is build-c"));
        // A digest: after verification the declaration holds the image's bytes, for the
        // checks of a later change and for values.
        {
            std::ofstream out(file, std::ios::binary);
            out << "build = \"test-build\"\n[symbol.s]\nrva = 0x1010\nsha256 = \"" << digest_at(*file_reader, 0x1010, 13)
                << "\"\nsize = 13\nmemory = \"code\"\nvalues.date = { at = 9, size = 4, is = 0x1DD0 }\n";
        }
        CHECK(checked("test-build", &verified, &declared).empty());
        CHECK((value_of(verified.symbols[0], "date") == 0x1DD0 && declared.symbols[0].bytes[0] == 0x48 &&
              declared.symbols[0].bytes[9] == 0xD0));
        std::error_code ignored;
        std::filesystem::remove_all(folder, ignored);
    });

    co_yield "loader: verified symbols per plugin and changes on symbols";
    anvil_test::guarded([&] {
        MappedImage mapped(test_image);
        DWORD old = 0;
        CHECK(VirtualProtect(mapped.base + 0x1000, 0x1000, PAGE_EXECUTE_READWRITE, &old));
        ChangeRegistry changes(mapped.address(), TestImage::kSize);
        const OwnerId owner = changes.add_owner("p");
        const SymbolFile file = symbols(kGoodSymbols);
        const OriginalImageReader reader(changes, mapped.address());
        std::string error;
        const auto image = PeImage::parse(reader, error);
        CHECK(image.has_value());
        if (!image) return;
        const SymbolVerification verified = verify_symbols(file, *image);
        CHECK(verified.ok());
        const PluginSymbols syms(file, verified, mapped.address());
        CHECK((syms.size() == 6 && syms.get(6) == nullptr));
        CHECK((syms.get(0)->declaration.name == "speed_object" && syms.get(0)->address == mapped.address() + 0x1000));
        CHECK(syms.address_of(3) == mapped.base + 0x1040);  // resolved export
        CHECK(syms.address_of(99) == nullptr);
        CHECK((syms.value(1, "root") == 0x3008u && syms.value(1, "date_offset") == 0x1DD0u));
        CHECK((!syms.value(1, "missing") && !syms.value(42, "root")));

        void* next = nullptr;
        auto* detour = reinterpret_cast<void*>(+[](void*) -> void* { return nullptr; });
        CHECK(hook_function(changes, owner, syms, 99, detour, &next) == ChangeStatus::NotDeclared);
        CHECK(hook_function(changes, owner, syms, 2, detour, &next) == ChangeStatus::WrongKind);  // a slot
        CHECK(redirect_call(changes, owner, syms, 0, detour, &next) == ChangeStatus::WrongKind);  // a function
        CHECK(redirect_call(changes, owner, syms, 1, detour, &next) == ChangeStatus::WrongKind);  // not call rel32
        const uint8_t nops[2] = {0x90, 0x90};
        CHECK(patch_bytes(changes, owner, syms, 2, nops, 2) == ChangeStatus::WrongKind);       // swap_pointer
        // A slot in read-only memory: the pointer must still be its points_to.
        CHECK(VirtualProtect(mapped.base + 0x2000, 0x1000, PAGE_READONLY, &old));
        void* previous = nullptr;
        int replacement = 0;
        CHECK(swap_pointer(changes, owner, syms, 99, &replacement, &previous) == ChangeStatus::NotDeclared);
        CHECK(swap_pointer(changes, owner, syms, 0, &replacement, &previous) == ChangeStatus::WrongKind);
        ChangeId swapped = 0;
        CHECK(swap_pointer(changes, owner, syms, 2, &replacement, &previous, &swapped) == ChangeStatus::Ok);
        CHECK((previous == mapped.base + 0x1000 && swapped != 0));
        CHECK(*reinterpret_cast<void**>(mapped.base + 0x2000) == &replacement);
        CHECK(changes.remove(owner, swapped) == ChangeStatus::Ok);
        CHECK(*reinterpret_cast<void**>(mapped.base + 0x2000) == mapped.base + 0x1000);
        CHECK(VirtualProtect(mapped.base + 0x2000, 0x1000, PAGE_READWRITE, &old));
        void* const moved = mapped.base + 0x1008;
        std::memcpy(mapped.base + 0x2000, &moved, sizeof(moved));
        CHECK(swap_pointer(changes, owner, syms, 2, &replacement, &previous) == ChangeStatus::BytesMismatch);
        void* const back = mapped.base + 0x1000;
        std::memcpy(mapped.base + 0x2000, &back, sizeof(back));
        CHECK(patch_bytes(changes, owner, syms, 4, nops, 2) == ChangeStatus::InvalidArgument);  // no declared bytes
        CHECK(patch_bytes(changes, owner, syms, 1, nops, 14) == ChangeStatus::InvalidArgument);  // past the bytes
        ChangeId patched = 0;
        CHECK(patch_bytes(changes, owner, syms, 1, nops, 2, &patched) == ChangeStatus::Ok);
        CHECK((mapped.base[0x1010] == 0x90 && patched != 0));
        // A function symbol: mov rax, [rcx+0x418]; ret.
        CHECK(hook_function(changes, owner, syms, 0, detour, &next) == ChangeStatus::Ok);
        CHECK((next != nullptr && mapped.base[0x1000] != 0x4A));
        using Speed = void* (*)(void*);
        struct Session {
            uint8_t pad[0x418];
            void* speed;
        } session{{}, &session};
        CHECK(reinterpret_cast<Speed>(next)(&session) == &session);  // the original through the chain
        CHECK(reinterpret_cast<Speed>(mapped.base + 0x1000)(&session) == nullptr);
        CHECK((changes.rollback(owner) == 2 && mapped.base[0x1000] == 0x4A && mapped.base[0x1010] == 0x48));
    });

    co_yield "loader: a change on a symbol that `changes` leaves out is refused";
    anvil_test::guarded([&] {
        MappedImage mapped(test_image);
        DWORD old = 0;
        CHECK(VirtualProtect(mapped.base + 0x1000, 0x1000, PAGE_EXECUTE_READWRITE, &old));
        ChangeRegistry changes(mapped.address(), TestImage::kSize);
        const OwnerId owner = changes.add_owner("p");
        const OriginalImageReader reader(changes, mapped.address());
        std::string error;
        const auto image = PeImage::parse(reader, error);
        CHECK(image.has_value());
        if (!image) return;
        const SymbolFile file = symbols("changes = []\n" + std::string(kGoodSymbols));
        const SymbolVerification verified = verify_symbols(file, *image);
        CHECK(verified.ok());
        if (!verified.ok()) return;
        const PluginSymbols syms(file, verified, mapped.address());
        void* next = nullptr;
        auto* detour = reinterpret_cast<void*>(+[](void*) -> void* { return nullptr; });
        const auto callback = +[](AnvilCpuContext*, void*) {};
        const uint8_t nops[2] = {0x90, 0x90};
        CHECK(hook_function(changes, owner, syms, 0, detour, &next) == ChangeStatus::NotDeclared);
        CHECK(mid_hook(changes, owner, syms, 1, callback, nullptr) == ChangeStatus::NotDeclared);
        CHECK(replace_block(changes, owner, syms, 1, callback, nullptr) == ChangeStatus::NotDeclared);
        CHECK(redirect_call(changes, owner, syms, 1, detour, &next) == ChangeStatus::NotDeclared);
        CHECK(patch_bytes(changes, owner, syms, 1, nops, 2) == ChangeStatus::NotDeclared);
        CHECK(swap_pointer(changes, owner, syms, 2, detour, &next) == ChangeStatus::NotDeclared);
        CHECK((mapped.base[0x1000] == 0x4A && mapped.base[0x1010] == 0x48 && changes.rollback(owner) == 0));
        // Reading stays: the address and the values.
        CHECK((syms.address_of(0) == mapped.base + 0x1000 && syms.value(1, "date_offset") == 0x1DD0u));
        // The listed one is changed as in a file without the list.
        const SymbolFile listed = symbols("changes = [\"speed_object\"]\n" + std::string(kGoodSymbols));
        const PluginSymbols some(listed, verified, mapped.address());
        CHECK(patch_bytes(changes, owner, some, 1, nops, 2) == ChangeStatus::NotDeclared);
        CHECK(hook_function(changes, owner, some, 0, detour, &next) == ChangeStatus::Ok);
        CHECK(changes.rollback(owner) == 1);
    });

    co_yield "loader: a hook needs code even when an export declares no memory";
    anvil_test::guarded([&] {
        MappedImage mapped(test_image);
        ChangeRegistry changes(mapped.address(), TestImage::kSize);
        const OwnerId owner = changes.add_owner("p");
        // An export resolves to data; its bytes match (zeros) and nothing declares `memory`.
        const SymbolFile file = symbols("build = \"test-build\"\n"
                                        "[symbol.data_fn]\nexport = \"Data_export\"\nbytes = \"00 00 00 00 00\"\n"
                                        "signature = \"void ()\"\n"
                                        "[symbol.data_site]\nexport = \"Data_export\"\nbytes = \"00 00 00 00 00\"\n"
                                        "[symbol.code_fn]\nexport = \"Exported_fn\"\nbytes = \"41 53 48 83 EC\"\n"
                                        "signature = \"void ()\"\n");
        const OriginalImageReader reader(changes, mapped.address());
        std::string error;
        const auto image = PeImage::parse(reader, error);
        CHECK(image.has_value());
        if (!image) return;
        const SymbolVerification verified = verify_symbols(file, *image);
        for (const auto& p : verified.problems) std::printf("  (problem) %s\n", p.c_str());
        CHECK(verified.ok());
        if (!verified.ok()) return;
        CHECK((verified.symbols[0].rva == 0x3500u && verified.symbols[0].memory == MemoryKind::Write));
        CHECK(verified.symbols[2].memory == MemoryKind::Code);
        const PluginSymbols syms(file, verified, mapped.address());
        void* next = nullptr;
        auto* detour = reinterpret_cast<void*>(+[](void*) -> void* { return nullptr; });
        CHECK(hook_function(changes, owner, syms, 0, detour, &next) == ChangeStatus::WrongKind);
        CHECK(mid_hook(changes, owner, syms, 1, +[](AnvilCpuContext*, void*) {}, nullptr) == ChangeStatus::WrongKind);
        CHECK(replace_block(changes, owner, syms, 1, +[](AnvilCpuContext*, void*) {}, nullptr) == ChangeStatus::WrongKind);
        CHECK(std::all_of(mapped.base + 0x3500, mapped.base + 0x3505, [](uint8_t b) { return b == 0; }));
        CHECK(changes.rollback(owner) == 0);
    });

    co_yield "loader: a symbol absent on the running build is not verified and has no address";
    anvil_test::guarded([&] {
        MappedImage mapped(test_image);
        DWORD old = 0;
        CHECK(VirtualProtect(mapped.base + 0x1000, 0x1000, PAGE_EXECUTE_READWRITE, &old));
        ChangeRegistry changes(mapped.address(), TestImage::kSize);
        const OwnerId owner = changes.add_owner("p");
        // lobby's bytes are not in the image: it verifies nowhere, so only `absent` keeps the plugin.
        SymbolFile file = symbols("builds = [\"steam\", \"gog\"]\n"
                                  "[symbol.speed_object]\nrva = 0x1000\nbytes = \"4A 8B ?? 18 04 00 00 C3\"\nmemory = \"code\"\n"
                                  "signature = \"void* (void* session)\"\n"
                                  "[symbol.lobby]\nrva = 0x1000\nbytes = \"FF FF FF FF FF\"\nmemory = \"code\"\n"
                                  "signature = \"void (void* lobby)\"\nvalues.op = { at = 0, size = 1 }\nabsent = [\"gog\"]\n");
        const OriginalImageReader reader(changes, mapped.address());
        std::string error;
        const auto image = PeImage::parse(reader, error);
        CHECK(image.has_value());
        if (!image) return;
        // Declared for steam: it must verify there, and does not.
        const SymbolVerification steam = verify_symbols(file, *image);
        CHECK((steam.problems.size() == 1 && steam.failed == std::vector<uint32_t>{1}));
        CHECK(select_build(file, "gog"));
        const SymbolVerification gog = verify_symbols(file, *image);
        CHECK((gog.ok() && gog.symbols.size() == 2 && gog.symbols[1].absent && !gog.symbols[0].absent));
        const PluginSymbols syms(file, gog, mapped.address());
        CHECK((syms.get(1) != nullptr && syms.get(1)->absent && syms.present(1) == nullptr && syms.present(0) != nullptr));
        CHECK((syms.address_of(1) == nullptr && syms.address_of(0) == mapped.base + 0x1000));
        CHECK(!syms.value(1, "op"));
        void* next = nullptr;
        auto* detour = reinterpret_cast<void*>(+[](void*) {});
        CHECK(hook_function(changes, owner, syms, 1, detour, &next) == ChangeStatus::NotDeclared);
        CHECK(mid_hook(changes, owner, syms, 1, [](AnvilCpuContext*, void*) {}, nullptr) == ChangeStatus::NotDeclared);
        const uint8_t nop = 0x90;
        CHECK(patch_bytes(changes, owner, syms, 1, &nop, 1) == ChangeStatus::NotDeclared);
        CHECK(mapped.base[0x1000] == 0x4A);
    });

    co_yield "loader: mid hooks and block replacements on symbols";
    anvil_test::guarded([&] {
        MappedImage mapped(test_image);
        DWORD old = 0;
        CHECK(VirtualProtect(mapped.base + 0x1000, 0x1000, PAGE_EXECUTE_READWRITE, &old));
        ChangeRegistry changes(mapped.address(), TestImage::kSize);
        const OwnerId owner = changes.add_owner("p");
        const SymbolFile file = symbols(R"toml(
build = "test-build"

[symbol.block]
rva = 0x1010
bytes = "48 8B 05 F1 1F 00 00 8B 98 D0 1D 00 00"
memory = "code"
resume = "speed_object"

[symbol.speed_object]
rva = 0x1000
bytes = "4A 8B 81 18 04 00 00 C3"
memory = "code"
signature = "void* (void* session)"

[symbol.exported]
export = "Exported_fn"
bytes = "41 53"
memory = "code"
signature = "void ()"

[symbol.tick_slot]
rva = 0x2000
memory = "read"
points_to = 0x1000

[symbol.bss_tail]
rva = 0x3500
bytes = "00 00 00 00 00 00"
memory = "write"
)toml");
        const OriginalImageReader reader(changes, mapped.address());
        std::string error;
        const auto image = PeImage::parse(reader, error);
        CHECK(image.has_value());
        if (!image) return;
        const SymbolVerification verified = verify_symbols(file, *image);
        CHECK(verified.ok());
        const PluginSymbols syms(file, verified, mapped.address());
        CHECK((syms.find("speed_object") == syms.get(1) && syms.find("nothing") == nullptr));

        const AnvilCpuCallback callback = [](AnvilCpuContext* cpu, void*) { cpu->rcx = cpu->rdx; };
        void* next = nullptr;
        auto* detour = reinterpret_cast<void*>(+[](void*) -> void* { return nullptr; });
        // Fewer than the 5 declared bytes of the jump: unsafe for every hook.
        CHECK(mid_hook(changes, owner, syms, 2, callback, nullptr) == ChangeStatus::UnsafeSite);
        CHECK(replace_block(changes, owner, syms, 2, callback, nullptr) == ChangeStatus::UnsafeSite);
        CHECK(hook_function(changes, owner, syms, 2, detour, &next) == ChangeStatus::UnsafeSite);
        CHECK(hook_function(changes, owner, syms, 0, detour, &next) == ChangeStatus::WrongKind);  // not a function
        CHECK(mid_hook(changes, owner, syms, 3, callback, nullptr) == ChangeStatus::WrongKind);   // a slot
        CHECK(mid_hook(changes, owner, syms, 4, callback, nullptr) == ChangeStatus::WrongKind);   // not code
        CHECK(replace_block(changes, owner, syms, 4, callback, nullptr) == ChangeStatus::WrongKind);
        CHECK(mid_hook(changes, owner, syms, 9, callback, nullptr) == ChangeStatus::NotDeclared);
        CHECK(replace_block(changes, owner, syms, 9, callback, nullptr) == ChangeStatus::NotDeclared);

        // A mid hook on a function symbol: rcx (the session) taken from rdx.
        ChangeId mid = 0;
        CHECK(mid_hook(changes, owner, syms, 1, callback, nullptr, &mid) == ChangeStatus::Ok);
        struct Session {
            uint8_t pad[0x418];
            void* speed;
        } first{{}, &first}, second{{}, &second};
        using Speed = void* (*)(void*, void*);
        CHECK(reinterpret_cast<Speed>(mapped.base + 0x1000)(&first, &second) == &second);
        CHECK(changes.remove(owner, mid) == ChangeStatus::Ok);
        CHECK(reinterpret_cast<Speed>(mapped.base + 0x1000)(&first, &second) == &first);

        // The block is the declared bytes; it resumes at its `resume` symbol.
        ChangeId block = 0;
        CHECK(replace_block(changes, owner, syms, 0, callback, nullptr, &block) == ChangeStatus::Ok);
        CHECK((block != 0 && mapped.base[0x1010] == 0xE9));
        CHECK(mid_hook(changes, owner, syms, 1, callback, nullptr) == ChangeStatus::Ok);  // outside the block
        CHECK(changes.describe(owner) ==
              (std::vector<std::string>{"block replacement rva 0x1010 (13 B)", "mid hook rva 0x1000"}));
        CHECK(target_of(*syms.get(0)).symbol == std::string("block"));  // named in the call counters
        CHECK((changes.rollback(owner) == 2 && mapped.base[0x1010] == 0x48 && mapped.base[0x1000] == 0x4A));
    });
    co_return 0;
}

ANVIL_SEQUENCE(main_steps, main_sequence(),
    "symbols: sha256 verifies the bytes it covers and gives them to what runs later",
    "symbols: a wrong sha256 skips the symbol and names both digests",
    "symbols: a value of a sha256 symbol comes from the image and checks `is`",
    "symbols: sha256 schema errors",
    "symbols: sha256, size and any may differ per build",
    "symbols: the design example parses, ids follow declaration order",
    "symbols: declaration order, not key order, gives ids",
    "symbols: bytes with ?? build a mask",
    "symbols: resume names another symbol",
    "symbols: schema errors",
    "symbols: a size-8 value's is can be 2^63 or more as a hex string (anvil#545 Y4)",
    "symbols: values must lie on fixed bytes",
    "symbols: `changes` lists the symbols the plugin changes",
    "symbols: several builds share a declaration, rva, bytes and points_to per build",
    "symbols: several builds, schema errors",
    "symbols: a symbol absent on a build (#193)",
    "image: the file reader maps sections and zero-fills past raw data",
    "image: sections, kinds and exports",
    "verify: every kind passes on the file image, values computed",
    "verify: mismatches name the symbol, the rva and the first differing byte",
    "verify: memory kind against the section flags",
    "verify: points_to compares the stored pointer minus the image base",
    "verify: exports",
    "verify: a RIP-relative value outside the image fails",
    "verify: every failing symbol is reported, ids stay aligned",
    "verify: the same rules on the image mapped in memory",
    "loader: bytes another plugin changed are compared in their original form",
    "loader: the plugin check applies the build of symbols.toml",
    "loader: verified symbols per plugin and changes on symbols",
    "loader: a change on a symbol that `changes` leaves out is refused",
    "loader: a hook needs code even when an export declares no memory",
    "loader: a symbol absent on the running build is not verified and has no address",
    "loader: mid hooks and block replacements on symbols");
TEST_CASE("symbols: sha256 verifies the bytes it covers and gives them to what runs later", "[test_symbols]") { main_steps.step("symbols: sha256 verifies the bytes it covers and gives them to what runs later"); }
TEST_CASE("symbols: a wrong sha256 skips the symbol and names both digests", "[test_symbols]") { main_steps.step("symbols: a wrong sha256 skips the symbol and names both digests"); }
TEST_CASE("symbols: a value of a sha256 symbol comes from the image and checks `is`", "[test_symbols]") { main_steps.step("symbols: a value of a sha256 symbol comes from the image and checks `is`"); }
TEST_CASE("symbols: sha256 schema errors", "[test_symbols]") { main_steps.step("symbols: sha256 schema errors"); }
TEST_CASE("symbols: sha256, size and any may differ per build", "[test_symbols]") { main_steps.step("symbols: sha256, size and any may differ per build"); }
TEST_CASE("symbols: the design example parses, ids follow declaration order", "[test_symbols]") { main_steps.step("symbols: the design example parses, ids follow declaration order"); }
TEST_CASE("symbols: declaration order, not key order, gives ids", "[test_symbols]") { main_steps.step("symbols: declaration order, not key order, gives ids"); }
TEST_CASE("symbols: bytes with ?? build a mask", "[test_symbols]") { main_steps.step("symbols: bytes with ?? build a mask"); }
TEST_CASE("symbols: resume names another symbol", "[test_symbols]") { main_steps.step("symbols: resume names another symbol"); }
TEST_CASE("symbols: schema errors", "[test_symbols]") { main_steps.step("symbols: schema errors"); }
TEST_CASE("symbols: a size-8 value's is can be 2^63 or more as a hex string (anvil#545 Y4)", "[test_symbols]") { main_steps.step("symbols: a size-8 value's is can be 2^63 or more as a hex string (anvil#545 Y4)"); }
TEST_CASE("symbols: values must lie on fixed bytes", "[test_symbols]") { main_steps.step("symbols: values must lie on fixed bytes"); }
TEST_CASE("symbols: `changes` lists the symbols the plugin changes", "[test_symbols]") { main_steps.step("symbols: `changes` lists the symbols the plugin changes"); }
TEST_CASE("symbols: several builds share a declaration, rva, bytes and points_to per build", "[test_symbols]") { main_steps.step("symbols: several builds share a declaration, rva, bytes and points_to per build"); }
TEST_CASE("symbols: several builds, schema errors", "[test_symbols]") { main_steps.step("symbols: several builds, schema errors"); }
TEST_CASE("symbols: a symbol absent on a build (#193)", "[test_symbols]") { main_steps.step("symbols: a symbol absent on a build (#193)"); }
TEST_CASE("image: the file reader maps sections and zero-fills past raw data", "[test_symbols]") { main_steps.step("image: the file reader maps sections and zero-fills past raw data"); }
TEST_CASE("image: sections, kinds and exports", "[test_symbols]") { main_steps.step("image: sections, kinds and exports"); }
TEST_CASE("verify: every kind passes on the file image, values computed", "[test_symbols]") { main_steps.step("verify: every kind passes on the file image, values computed"); }
TEST_CASE("verify: mismatches name the symbol, the rva and the first differing byte", "[test_symbols]") { main_steps.step("verify: mismatches name the symbol, the rva and the first differing byte"); }
TEST_CASE("verify: memory kind against the section flags", "[test_symbols]") { main_steps.step("verify: memory kind against the section flags"); }
TEST_CASE("verify: points_to compares the stored pointer minus the image base", "[test_symbols]") { main_steps.step("verify: points_to compares the stored pointer minus the image base"); }
TEST_CASE("verify: exports", "[test_symbols]") { main_steps.step("verify: exports"); }
TEST_CASE("verify: a RIP-relative value outside the image fails", "[test_symbols]") { main_steps.step("verify: a RIP-relative value outside the image fails"); }
TEST_CASE("verify: every failing symbol is reported, ids stay aligned", "[test_symbols]") { main_steps.step("verify: every failing symbol is reported, ids stay aligned"); }
TEST_CASE("verify: the same rules on the image mapped in memory", "[test_symbols]") { main_steps.step("verify: the same rules on the image mapped in memory"); }
TEST_CASE("loader: bytes another plugin changed are compared in their original form", "[test_symbols]") { main_steps.step("loader: bytes another plugin changed are compared in their original form"); }
TEST_CASE("loader: the plugin check applies the build of symbols.toml", "[test_symbols]") { main_steps.step("loader: the plugin check applies the build of symbols.toml"); }
TEST_CASE("loader: verified symbols per plugin and changes on symbols", "[test_symbols]") { main_steps.step("loader: verified symbols per plugin and changes on symbols"); }
TEST_CASE("loader: a change on a symbol that `changes` leaves out is refused", "[test_symbols]") { main_steps.step("loader: a change on a symbol that `changes` leaves out is refused"); }
TEST_CASE("loader: a hook needs code even when an export declares no memory", "[test_symbols]") { main_steps.step("loader: a hook needs code even when an export declares no memory"); }
TEST_CASE("loader: a symbol absent on the running build is not verified and has no address", "[test_symbols]") { main_steps.step("loader: a symbol absent on the running build is not verified and has no address"); }
TEST_CASE("loader: mid hooks and block replacements on symbols", "[test_symbols]") { main_steps.step("loader: mid hooks and block replacements on symbols"); }


// ---- an unknown build: the cause and the step that fixes it (design §6) --------------

namespace {

anvil::BuildEvidence steam_evidence(std::string version, std::vector<std::string> dlls = {}) {
    anvil::BuildEvidence e;
    e.store = "steam";
    e.version = std::move(version);
    e.foreign_dlls = std::move(dlls);
    return e;
}

std::string english_parts(const anvil::i18n::Message& m) {
    std::string out;
    for (const anvil::i18n::Message& part : anvil::i18n::unknown_build_parts(m)) out += "[" + anvil::i18n::english(part) + "]";
    return out;
}

// A game folder with launcher-settings.json and files, removed at the end.
struct TempGame {
    std::filesystem::path dir;
    explicit TempGame(const char* name) {
        dir = std::filesystem::temp_directory_path() /
              ("anvil-build-evidence-" + std::to_string(GetCurrentProcessId()) + "-" + name);
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
        std::ofstream(dir / "eu4.exe", std::ios::binary) << "MZ";
    }
    ~TempGame() {
        std::error_code ignored;
        std::filesystem::remove_all(dir, ignored);
    }
    void file(const char* name, const std::string& text) const { std::ofstream(dir / name, std::ios::binary) << text; }
};

}  // namespace

TEST_CASE("unknown build: versions compare to 1.37.5", "[test_symbols]") {
    using anvil::compare_to_1_37_5;
    CHECK(compare_to_1_37_5("1.37.5") == 0);
    CHECK(compare_to_1_37_5("1.37.5.0") == 0);
    CHECK(compare_to_1_37_5("1.37.5.2") == 0);
    CHECK(compare_to_1_37_5("1.36.2") == -1);
    CHECK(compare_to_1_37_5("1.37") == -1);
    CHECK(compare_to_1_37_5("1.37.4.1") == -1);
    CHECK(compare_to_1_37_5("1.37.6") == 1);
    CHECK(compare_to_1_37_5("1.38.0.0") == 1);
    CHECK(compare_to_1_37_5("2.0") == 1);
    CHECK_FALSE(compare_to_1_37_5("").has_value());
    CHECK_FALSE(compare_to_1_37_5("1").has_value());
    CHECK_FALSE(compare_to_1_37_5("v1.37.5").has_value());
    CHECK_FALSE(compare_to_1_37_5("1.37.x").has_value());
    CHECK_FALSE(compare_to_1_37_5("1..5").has_value());
    CHECK_FALSE(compare_to_1_37_5("1.37.5.").has_value());
}

TEST_CASE("unknown build: another version says which way to switch, per store", "[test_symbols]") {
    using anvil::diagnose_unknown_build;
    using anvil::i18n::english;
    const anvil::i18n::Message older = diagnose_unknown_build(steam_evidence("1.36.2.0"));
    CHECK((older.code == "build_older" && older.args.size() == 1 && older.args[0].text == "1.36.2.0"));
    CHECK(english(older) == "This is EU4 1.36.2.0, and Anvil runs on 1.37.5. To update, in Steam: right-click Europa "
                            "Universalis IV > Properties > Betas, and choose None.");
    const anvil::i18n::Message newer = diagnose_unknown_build(steam_evidence("1.38.0.0"));
    CHECK(newer.code == "build_newer");
    CHECK(english(newer).find("Anvil doesn't run on EU4 1.38.0.0 yet: wait for an Anvil update.") == 0);
    CHECK(english(newer).find("Properties > Betas, and choose 1.37.5.") != std::string::npos);

    anvil::BuildEvidence gog = steam_evidence("1.36.2.0");
    gog.store = "gog";
    gog.gog = true;
    const anvil::i18n::Message older_gog = diagnose_unknown_build(gog);
    CHECK(older_gog.code == "build_older_gog");
    CHECK(english(older_gog) == "This is EU4 1.36.2.0, and Anvil runs on " + anvil::known_gog_version() +
                                    ". To update, in GOG Galaxy: EU4 > Customize > Manage installation > Configure, and "
                                    "choose " + anvil::known_gog_version() + ".");
    gog.version = "1.38.1.0";
    CHECK(diagnose_unknown_build(gog).code == "build_newer_gog");
    // A GOG folder without the launcher's word for the store is still GOG.
    gog.store.clear();
    CHECK(diagnose_unknown_build(gog).code == "build_newer_gog");
    // Another version is the cause, whatever DLLs lie next to it.
    CHECK(diagnose_unknown_build(steam_evidence("1.36.2.0", {"winmm.dll"})).code == "build_older");
}

TEST_CASE("unknown build: 1.37.5 by the launcher's word means a changed eu4.exe", "[test_symbols]") {
    using anvil::diagnose_unknown_build;
    const anvil::i18n::Message modified = diagnose_unknown_build(steam_evidence("1.37.5.0"));
    CHECK(modified.code == "build_modified");
    CHECK(anvil::i18n::english(modified) ==
          "eu4.exe was changed: it isn't the 1.37.5 file Steam installs. To restore it, in Steam: right-click Europa "
          "Universalis IV > Properties > Installed Files > Verify integrity of game files.");
    // On GOG the launcher writes 1.37.5.0 for every build of 1.37.5, so a changed file and a
    // newer GOG build look the same: the GOG reason names both ways out.
    anvil::BuildEvidence gog = steam_evidence("1.37.5.0");
    gog.store = "gog";
    gog.gog = true;
    const anvil::i18n::Message unknown_gog = diagnose_unknown_build(gog);
    CHECK((unknown_gog.code == "build_unknown_gog" && unknown_gog.args.size() == 1 &&
           unknown_gog.args[0].text == anvil::known_gog_version()));
    CHECK(anvil::i18n::english(unknown_gog).find("Verify / Repair. If GOG updated EU4, wait for an Anvil update.") !=
          std::string::npos);
    // Nothing recorded: the build alone, with the Steam step.
    CHECK(diagnose_unknown_build(steam_evidence("")).code == "build_unknown");
    CHECK(diagnose_unknown_build(anvil::BuildEvidence{}).code == "build_unknown");
}

TEST_CASE("unknown build: other programs' DLLs next to eu4.exe are named", "[test_symbols]") {
    using anvil::diagnose_unknown_build;
    CHECK((anvil::foreign_dlls({"eu4.exe", "d3dx9_43.dll", "dbghelp.dll", "EOSSDK-Win64-Shipping.dll", "Galaxy64.dll", "nakama-cpp.dll",
                                "pops_api.dll", "steam_api64.dll", "tbb.dll", "version.dll", "VERSION.DLL", "readme.txt",
                                "winmm.dll", "D3D9.dll", "dinput8.dll"}) ==
           std::vector<std::string>{"D3D9.dll", "dinput8.dll", "winmm.dll"}));
    const anvil::i18n::Message changed = diagnose_unknown_build(steam_evidence("1.37.5.0", {"dinput8.dll", "winmm.dll"}));
    CHECK(changed.code == "build_dlls");
    const std::vector<anvil::i18n::Message> parts = anvil::i18n::unknown_build_parts(changed);
    CHECK((parts.size() == 2 && parts[0].code == "build_modified" && parts[1].code == "foreign_dlls"));
    CHECK(english_parts(changed).find("][Also next to eu4.exe, not from EU4 or Anvil: dinput8.dll, winmm.dll. If one of "
                                      "them came with a patch or another mod loader, remove it too.]") !=
          std::string::npos);
    CHECK(diagnose_unknown_build(steam_evidence("", {"winmm.dll"})).code == "build_dlls");
    // Not with another version or store, where the DLLs are not the cause.
    CHECK(diagnose_unknown_build(steam_evidence("1.38.0", {"winmm.dll"})).code == "build_newer");
    // Any other message is one part.
    CHECK(anvil::i18n::unknown_build_parts(anvil::i18n::Message("build_older", {"1.36"})).size() == 1);
    CHECK(anvil::i18n::is_unknown_build("build_dlls"));
    CHECK_FALSE(anvil::i18n::is_unknown_build("symbols_build"));
}

TEST_CASE("unknown build: another store", "[test_symbols]") {
    anvil::BuildEvidence e = steam_evidence("1.37.5.0");
    e.store = "msstore";
    const anvil::i18n::Message store = anvil::diagnose_unknown_build(e);
    CHECK(store.code == "build_other_store");
    CHECK(anvil::i18n::english(store) == "This copy of EU4 is from msstore. Anvil runs on EU4 1.37.5 from Steam or GOG only.");
}

TEST_CASE("unknown build: the evidence comes from the game folder", "[test_symbols]") {
    const TempGame steam("steam");
    // As Steam writes it for 1.37.5, with a BOM.
    steam.file("launcher-settings.json",
               "\xEF\xBB\xBF{\n\t\"gameId\": \"eu4\",\n\t\"version\": \"EU4 v1.37.5.0 Inca (491d)\",\n\t\"rawVersion\": "
               "\"v1.37.5.0\",\n\t\"distPlatform\": \"steam\"\n}\n");
    steam.file("steam_api64.dll", "MZ");
    steam.file("version.dll", "MZ");
    anvil::BuildEvidence e = anvil::read_build_evidence(steam.dir);
    CHECK((!e.gog && e.store == "steam" && e.version == "1.37.5.0" && e.foreign_dlls.empty()));
    CHECK(anvil::unknown_build_reason(steam.dir).code == "build_modified");
    steam.file("winmm.dll", "MZ");
    CHECK(anvil::read_build_evidence(steam.dir).foreign_dlls == std::vector<std::string>{"winmm.dll"});
    // A name that is not valid UTF-16 (a lone surrogate, which NTFS keeps) is
    // skipped: converting it throws, and the start must not end there.
    const std::filesystem::path odd = steam.dir / std::wstring(L"odd\xD800.dll");
    { std::ofstream(odd, std::ios::binary) << "MZ"; }
    REQUIRE(std::filesystem::exists(odd));
    CHECK_NOTHROW(e = anvil::read_build_evidence(steam.dir));
    CHECK(e.foreign_dlls == std::vector<std::string>{"winmm.dll"});

    // Only "version": its first word that is a version.
    const TempGame old("old");
    old.file("launcher-settings.json", "{\"version\": \"EU4 v1.36.2.0 Lions (5f1a)\", \"distPlatform\": \"Steam\"}");
    e = anvil::read_build_evidence(old.dir);
    CHECK((e.store == "steam" && e.version == "1.36.2.0"));
    CHECK(anvil::unknown_build_reason(old.dir).code == "build_older");

    // GOG writes "gog"; a file that does not parse leaves the fields empty.
    const TempGame gog("gog");
    gog.file("launcher-settings.json", "{\"rawVersion\": \"v1.37.5.0\", \"distPlatform\": \"gog\"}");
    gog.file("Galaxy64.dll", "MZ");
    e = anvil::read_build_evidence(gog.dir);
    CHECK((e.gog && e.store == "gog" && e.foreign_dlls.empty()));
    CHECK(anvil::unknown_build_reason(gog.dir).code == "build_unknown_gog");
    const TempGame broken("broken");
    broken.file("launcher-settings.json", "{\"rawVersion\": ");
    e = anvil::read_build_evidence(broken.dir);
    CHECK((e.store.empty() && e.version.empty()));
    CHECK(anvil::unknown_build_reason(broken.dir).code == "build_unknown");
}
