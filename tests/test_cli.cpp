// Unit tests for anvil.exe (design §16): the error lines of the parsers,
// `gen`, `check` with and without --exe against a synthetic PE file,
// instruction boundaries, symbols.lock, the output formats and exit codes.
// Usage: anvil_cli_tests <path of anvil.exe> [<folder of built plugins>]
#include "cli/check.hpp"
#include "cli/fill.hpp"
#include "cli/gen.hpp"
#include "cli/load_test.hpp"
#include "cli/toml_1_0.hpp"
#include "core/game_build.hpp"
#include "core/manifest.hpp"
#include "core/settings.hpp"
#include "core/symbol_fingerprint.hpp"
#include "core/symbols.hpp"
#include "test_image.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

namespace {

using namespace anvil;
using namespace anvil::cli;
namespace fs = std::filesystem;

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

// The test image with code for the instruction-boundary rule in .text, and
// this file's own code for speed_object and Exported_fn.
TestImage boundary_image() {
    TestImage image;
    image.put(0x1000, {0x48, 0x8B, 0x82, 0x18, 0x04, 0x00, 0x00, 0xC3});  // mov rax, [rdx+0x418]; ret
    image.put(0x1040, {0x53, 0x55, 0x48, 0x83, 0xEC, 0x20});              // push rbx; push rbp; sub rsp, 0x20
    image.put(0x1060, {0xE3, 0x10, 0x48, 0x89, 0xC8, 0xC3});              // jrcxz; mov rax, rcx; ret
    image.put(0x1068, {0x48, 0x89, 0xC8, 0xE2, 0xFB, 0xC3});              // mov rax, rcx; loop; ret
    image.put(0x1070, {0x48, 0x83, 0xEC, 0x28, 0x90, 0xE2, 0xF0, 0xC3});  // sub rsp, 0x28; nop; loop at +5; ret
    image.put(0x1080, {0x06, 0x06, 0x06, 0x06, 0x06});                    // push es: invalid in 64-bit mode
    image.put(0x1090, {0x67, 0xE3, 0x10, 0x90, 0x90, 0x90});              // jecxz; nop x3
    image.put(0x10A0, {0x74, 0x01, 0x90, 0x90, 0x90, 0x90, 0xC3});        // jz at +0, then nops: not the last stolen
    image.put(0x10B0, {0x90, 0x90, 0x90, 0x74, 0x01, 0x90, 0xC3});        // jz at +3: the last stolen instruction
    image.put(0x10C0, {0xFF, 0xC9, 0x90, 0x75, 0xFB, 0xC3});              // dec ecx; nop; jnz back to +0
    return image;
}

const char* kGoodSymbols = R"toml(build = "test-build"

[symbol.speed_object]
rva = 0x1000
bytes = "48 8B ?? 18 04 00 00 C3"
memory = "code"
signature = "void* (void* session)"
note = "returns the */ speed object"

[symbol.root_and_date]
rva = 0x1010
bytes = "48 8B 05 F1 1F 00 00 8B 98 D0 1D 00 00"
memory = "code"
values.root        = { at = 3, rip_relative = 7, type = "Root" }
values.date_offset = { at = 9, size = 4 }

[symbol.tick_slot]
rva = 0x2000
memory = "read"
points_to = 0x1000

[symbol.exported]
export = "Exported_fn"
bytes = "53 55 48 83 EC 20"
signature = "int (int a, const char* b)"
values.frame = { at = 5, size = 1 }

[symbol.root_data]
rva = 0x3008
memory = "write"
type = "Root"

[symbol.late_loop]
rva = 0x1070
bytes = "48 83 EC 28 90 E2 F0 C3"
memory = "code"

[symbol.short_site]
rva = 0x1060
bytes = "E3 10"
memory = "code"
)toml";

struct Fixture {
    fs::path root;
    fs::path exe;
    std::string exe_sha256;

    Fixture() {
        root = fs::temp_directory_path() / ("anvil_cli_tests_" + std::to_string(GetCurrentProcessId()));
        fs::remove_all(root);
        exe = root / "game" / "eu4.exe";
        const auto bytes = boundary_image().file();
        write(exe, std::string(bytes.begin(), bytes.end()));
        exe_sha256 = sha256_file(exe);
    }
    ~Fixture() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    // A plugin folder with plugin.toml and, unless empty, symbols.toml.
    fs::path plugin(const std::string& name, const std::string& symbols) const {
        const fs::path dir = root / name;
        fs::remove_all(dir);
        write(dir / "plugin.toml", plugin_toml(name, symbols.empty() ? "" : "symbols = \"symbols.toml\"\n"));
        if (!symbols.empty()) write(dir / "symbols.toml", symbols);
        return dir;
    }

    CheckReport check(const fs::path& dir, bool with_exe, const fs::path& exe_override = {}) const {
        CheckOptions options;
        options.plugin_dir = dir;
        if (with_exe) options.exe = exe_override.empty() ? exe : exe_override;
        const std::string sha = exe_sha256;
        options.build_of = [sha](std::string_view actual) -> const char* { return actual == sha ? "test-build" : nullptr; };
        return check_plugin(options);
    }
};

void print_problems(const CheckReport& report) {
    if (!report.cannot_check.empty()) std::printf("  (cannot check) %s\n", report.cannot_check.c_str());
    for (const auto& p : report.problems) std::printf("  (problem) %s:%u: %s\n", p.file.c_str(), p.line, p.message.c_str());
}

bool has_problem(const CheckReport& report, uint32_t line, const std::string& part) {
    for (const auto& p : report.problems) {
        if (p.line == line && contains(p.message, part)) return true;
    }
    print_problems(report);
    return false;
}

std::string symbol(const std::string& name, const std::string& body) {
    return "build = \"test-build\"\n\n[symbol." + name + "]\n" + body;
}

struct Run {
    int exit_code = -1;
    std::string out;
};

// Runs anvil.exe with `args` through cmd.exe; captures stdout.
Run run_anvil(const std::string& anvil, const std::string& args) {
    const std::string command = "\"\"" + anvil + "\" " + args + " 2>nul\"";
    Run run;
    FILE* pipe = _popen(command.c_str(), "rb");
    if (pipe == nullptr) return run;
    char buffer[4096];
    for (size_t n; (n = std::fread(buffer, 1, sizeof(buffer), pipe)) > 0;) run.out.append(buffer, n);
    run.exit_code = _pclose(pipe);
    return run;
}

std::string quoted(const fs::path& path) { return "\"" + path.string() + "\""; }

}  // namespace

anvil_test::Sequence main_sequence(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: anvil_cli_tests <anvil.exe>\n");
        co_return 2;
    }
    const std::string anvil = fs::path(argv[1]).make_preferred().string();
    // The built plugin folders (<build>/plugin), when CMake passes them.
    const fs::path plugins = argc > 2 ? fs::path(argv[2]) : fs::path();
    const Fixture fx;

    co_yield "symbols.toml errors carry their line";
    anvil_test::guarded([] {
        auto line_of = [](const std::string& text) { return parse_symbols_text(text).line; };
        CHECK(line_of("build = \"b\"\n\n[symbol.a]\nrva = 0x10\nmemroy = \"code\"\n") == 5);
        CHECK(line_of("build = \"b\"\n[symbol.a]\nrva = 0x10\nbytes = \"zz\"\nmemory = \"code\"\n") == 4);
        CHECK(line_of("build = \"b\"\n[symbol.a]\nrva = 0x10\nbytes = \"48\"\nmemory = \"code\"\n"
                      "values.v = { at = 0, size = 3 }\n") == 6);
        CHECK(line_of("build = \"b\"\n\n\n[symbol.Bad]\nrva = 0x10\n") == 4);
        CHECK(line_of("build = \"b\"\n[symbol.a]\nrva = 0x10\nmemory = \"code\"\n") == 2);  // needs bytes: the table
        CHECK(line_of("build = \"b\"\n[symbol.a]\nrva = 0x10\nbytes = \"48\"\nmemory = \"code\"\nresume = \"x\"\n") == 2);
        CHECK(line_of("build = 3\n") == 1);
        CHECK(line_of("[symbol.a]\nrva = 0x10\n") == 0);  // missing build: the whole file
        CHECK(line_of("build = \"b\"\n\nx = [\n") == 3);    // TOML syntax
        CHECK(line_of("build = \"b\"\nextra = 1\n") == 2);
        const auto file = parse_symbols_text(kGoodSymbols);
        CHECK((file.file && file.file->build_line == 1 && file.file->symbols[0].line == 3 && file.file->symbols[1].line == 10));
    });

    co_yield "plugin.toml errors carry their line";
    anvil_test::guarded([] {
        auto line_of = [](const std::string& text) { return parse_manifest_text(text, L"C:\\p").line; };
        CHECK(line_of(plugin_toml("a", "colour = 1\n")) == 8);
        CHECK(line_of(plugin_toml("a", "", "1.0.0", "late")) == 6);
        CHECK(line_of(plugin_toml("a", "\n[[dependencies]]\nid = \"b\"\nverison = \"1\"\n")) == 11);
        CHECK(line_of(plugin_toml("a", "\n[[conflicts]]\nid = \"a\"\n")) == 10);
        CHECK(line_of(plugin_toml("a", "symbols = \"../s.toml\"\n")) == 8);
        CHECK(line_of(plugin_toml("a", "authors = [\"x\", 2]\n")) == 8);
        CHECK(line_of("id = \"a\"\napi = 1\n") == 2);
        CHECK(line_of("id = \"a\"\nname = \"a\"\nversion = \"1.0.0\"\napi = 2\n") == 0);  // missing entry
    });

    co_yield "gen writes the symbols fingerprint of names, kinds and constants (design §5.2)";
    anvil_test::guarded([] {
        const auto file = parse_symbols_text(kGoodSymbols);
        const std::string fp = symbols_fingerprint(*file.file);
        CHECK((fp.starts_with("anvil-symbols-1:7:") && fp.size() == 18 + 64 && fingerprint_count(fp) == 7u));
        const GeneratedHeaders h = generate_headers(*file.file, "symbols.toml", true, true, true);
        CHECK(h.error.empty());
        const std::string define = "#define ANVIL_SYMBOLS_FINGERPRINT \"" + fp + "\"\n";
        const std::string definition =
            "__declspec(dllexport) __declspec(selectany) char anvil_symbols_fingerprint[] = ANVIL_SYMBOLS_FINGERPRINT;\n";
        CHECK(contains(h.c, "#ifndef ANVIL_SYMBOLS_FINGERPRINT\n" + define + "#ifdef __cplusplus\nextern \"C\" {\n#endif\n" +
                                definition + "#ifdef __cplusplus\n}\n#endif\n#endif\n"));
        CHECK(contains(h.cpp, "#ifndef ANVIL_SYMBOLS_FINGERPRINT\n" + define + "extern \"C\" {\n" + definition + "}\n#endif\n"));
        CHECK(contains(h.rust, "#[allow(non_upper_case_globals)]\n#[unsafe(no_mangle)]\npub static anvil_symbols_fingerprint: [u8; 83] = *b\"" +
                                   fp + "\\0\";\n"));
        // The generated text stays ASCII: a C compiler on any code page reads it.
        for (const std::string* text : {&h.c, &h.cpp, &h.rust}) {
            CHECK(std::all_of(text->begin(), text->end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; }));
        }

        const auto fingerprint_of = [](const std::string& text) {
            const auto f = parse_symbols_text(text);
            CHECK(f.file.has_value());
            return f.file ? symbols_fingerprint(*f.file) : std::string();
        };
        const auto replaced = [](std::string text, const std::string& from, const std::string& to) {
            const size_t at = text.find(from);
            CHECK(at != std::string::npos);
            if (at != std::string::npos) text.replace(at, from.size(), to);
            return text;
        };
        const std::string good = kGoodSymbols;
        CHECK(fingerprint_of(good) == fp);
        // What the DLL does not compile in: an address, the bytes, a digest for
        // them, a note, a signature's words. A port that keeps every constant
        // keeps the DLL.
        CHECK(fingerprint_of(replaced(good, "rva = 0x1070", "rva = 0x1080")) == fp);
        CHECK(fingerprint_of(replaced(good, "48 83 EC 28 90 E2 F0 C3", "48 83 EC 28 90 E2 F0 C4")) == fp);
        CHECK(fingerprint_of(replaced(good, "bytes = \"48 83 EC 28 90 E2 F0 C3\"",
                                      "sha256 = \"" + std::string(64, 'A') + "\"\nsize = 8")) == fp);
        CHECK(fingerprint_of(replaced(good, "note = \"returns the */ speed object\"\n", "")) == fp);
        CHECK(fingerprint_of(replaced(good, "void* (void* session)", "void* (void* s)")) == fp);
        // What it does: a symbol inserted, two swapped, a name, a kind, a
        // constant, a value's name; and the count.
        const std::string inserted =
            replaced(good, "[symbol.short_site]", "[symbol.extra]\nrva = 0x1050\nbytes = \"90\"\nmemory = \"code\"\n\n[symbol.short_site]");
        CHECK((fingerprint_of(inserted) != fp && fingerprint_count(fingerprint_of(inserted)) == 8u));
        const std::string late = "[symbol.late_loop]\nrva = 0x1070\nbytes = \"48 83 EC 28 90 E2 F0 C3\"\nmemory = \"code\"\n\n";
        const std::string short_site = "[symbol.short_site]\nrva = 0x1060\nbytes = \"E3 10\"\nmemory = \"code\"\n";
        CHECK(fingerprint_of(replaced(good, late + short_site, short_site + "\n" + late)) != fp);
        CHECK(fingerprint_of(replaced(good, "[symbol.late_loop]", "[symbol.late_loops]")) != fp);
        CHECK(fingerprint_of(replaced(good, "signature = \"void* (void* session)\"\n", "")) != fp);  // a site now
        CHECK(fingerprint_of(replaced(good, "98 D0 1D", "98 3D 7F")) != fp);  // date_offset 0x7F3D
        CHECK(fingerprint_of(replaced(good, "rva = 0x1010", "rva = 0x1014")) != fp);              // root is an RVA
        CHECK(fingerprint_of(replaced(good, "values.date_offset", "values.date_offs")) != fp);
        // A digest's constant is its `is`: one without `is` is read at load, so the DLL has none.
        const std::string digest = replaced(good, "bytes = \"48 8B 05 F1 1F 00 00 8B 98 D0 1D 00 00\"",
                                            "sha256 = \"" + std::string(64, 'B') + "\"\nsize = 13");
        CHECK(fingerprint_of(digest) != fp);
        const std::string with_is = replaced(replaced(digest, "type = \"Root\" }", "type = \"Root\", is = 0x3008 }"),
                                             "{ at = 9, size = 4 }", "{ at = 9, size = 4, is = 0x1DD0 }");
        CHECK(fingerprint_of(with_is) == fp);
        // No symbols at all: the fingerprint of an empty list.
        CHECK(symbols_fingerprint(SymbolFile{}).starts_with("anvil-symbols-1:0:"));
        CHECK((fingerprint_count("anvil-symbols-2:3:AB") == std::nullopt && fingerprint_count("anvil-symbols-1:x:AB") == std::nullopt));
        CHECK(contains(fingerprint_mismatch(fingerprint_of(inserted), fp),
                       "its DLL was built from another symbols.toml (the DLL's list: 8 symbol(s), anvil-symbols-1:8:"));
        CHECK(contains(fingerprint_mismatch(fingerprint_of(inserted), fp), "; symbols.toml: 7 symbol(s), anvil-symbols-1:7:"));
    });

    co_yield "gen --split writes a header per symbol that another symbol does not change (design §16)";
    anvil_test::guarded([] {
        const auto split_of = [](const std::string& text) {
            const auto f = parse_symbols_text(text);
            CHECK(f.file.has_value());
            std::map<std::string, std::string> files;
            if (!f.file) return files;
            const GeneratedHeaders h = generate_headers(*f.file, "symbols.toml", false, true, false, false, true);
            CHECK((h.error.empty() && h.cpp.empty()));
            for (const auto& file : h.cpp_files) files[file.path] = file.text;
            return files;
        };
        const auto text_of = [](const std::map<std::string, std::string>& files, const std::string& path) {
            const auto it = files.find(path);
            CHECK(it != files.end());
            return it != files.end() ? it->second : std::string();
        };
        const std::string good = kGoodSymbols;
        const auto files = split_of(good);
        CHECK(files.size() == 7u + 2u);
        const std::string speed = text_of(files, "sym/speed_object.gen.hpp");
        CHECK(contains(speed, "extern const ::anvil::SymbolId speed_object;"));
        CHECK(contains(speed, "inline constexpr Types::speed_object speed_object{{::anvil::SymbolAt{&ids::speed_object}}};"));
        CHECK(contains(text_of(files, "sym/root_and_date.gen.hpp"),
                       "inline constexpr ::anvil::Data<Root> root{::anvil::SymbolAt{&ids::root_and_date}, \"root\"};"));
        CHECK(contains(text_of(files, "symbols.gen.hpp"), "#include \"sym/speed_object.gen.hpp\"\n"));
        CHECK(contains(text_of(files, "symbols.gen.cpp"), "extern const ::anvil::SymbolId speed_object = 0;\n"));
        CHECK(contains(text_of(files, "symbols.gen.cpp"), "extern const ::anvil::SymbolId short_site = 6;\n"));
        CHECK(contains(text_of(files, "symbols.gen.cpp"), "char anvil_symbols_fingerprint[] = ANVIL_SYMBOLS_FINGERPRINT;"));
        CHECK(!contains(text_of(files, "symbols.gen.hpp"), "anvil_symbols_fingerprint"));

        // A symbol added before the others moves every id after it: only the ids,
        // symbols.gen.hpp and the new file change.
        const size_t first = good.find("[symbol.");
        CHECK(first != std::string::npos);
        std::string inserted = good;
        inserted.insert(first, "[symbol.extra]\nrva = 0x1050\nbytes = \"90\"\nmemory = \"code\"\n\n");
        const auto moved = split_of(inserted);
        CHECK(moved.size() == files.size() + 1);
        for (const auto& [path, text] : files) {
            if (!path.starts_with("sym/")) continue;
            CHECK(moved.count(path) == 1u);
            if (moved.count(path)) CHECK(moved.at(path) == text);
        }
        CHECK(contains(text_of(moved, "symbols.gen.cpp"), "extern const ::anvil::SymbolId speed_object = 1;\n"));

        // A name the split files cannot hold: sym::ids.
        const auto error_of = [](const std::string& text) {
            const auto f = parse_symbols_text(text);
            return f.file ? generate_headers(*f.file, "symbols.toml", false, true, false, false, true).error : f.error;
        };
        const std::string extra = "\n[symbol.%s]\nrva = 0x1050\nbytes = \"90\"\nmemory = \"code\"\n";
        const auto with = [&](const std::string& name) {
            std::string e = extra;
            e.replace(e.find("%s"), 2, name);
            return good + e;
        };
        CHECK(contains(error_of(with("ids")), "sym::ids holds the ids with --split"));
        CHECK(error_of(with("other")).empty());
        // Without --split the same names are fine.
        const auto f = parse_symbols_text(with("ids"));
        CHECK((f.file && generate_headers(*f.file, "symbols.toml", false, true).error.empty()));
    });

    co_yield "gen writes ids, function types, values and typed data";
    anvil_test::guarded([] {
        const auto file = parse_symbols_text(kGoodSymbols);
        const GeneratedHeaders h = generate_headers(*file.file, "symbols.toml", true, true);
        CHECK(h.error.empty());
        CHECK(contains(h.c, "SYM_SPEED_OBJECT = 0,"));
        CHECK(contains(h.c, "SYM_SHORT_SITE = 6,"));
        CHECK(contains(h.c, "typedef void* (*sym_speed_object_fn)(void* session);"));
        CHECK(contains(h.c, "typedef int (*sym_exported_fn)(int a, const char* b);"));
        CHECK(contains(h.c, "#define SYMVAL_ROOT_AND_DATE_ROOT UINT64_C(0x3008)"));
        CHECK(contains(h.c, "#define SYMVAL_ROOT_AND_DATE_DATE_OFFSET UINT64_C(0x1DD0)"));
        CHECK(contains(h.c, "#define SYMVAL_EXPORTED_FRAME UINT64_C(0x20)"));
        CHECK(!contains(h.c, "the */ speed"));
        CHECK(contains(h.cpp, "struct speed_object : ::anvil::Function<void*(void* session)> {\n"
                              "    static constexpr const char* symbol_name = \"speed_object\";\n};"));
        CHECK(contains(h.cpp, "inline constexpr Types::speed_object speed_object{{0}};  // returns the */ speed"));
        CHECK(contains(h.cpp, "struct root_and_date : ::anvil::Site {"));
        CHECK(contains(h.cpp, "static constexpr ::std::uint64_t date_offset = 0x1DD0;"));
        CHECK(contains(h.cpp, "inline constexpr Types::root_and_date root_and_date{{1}};"));
        CHECK(contains(h.cpp, "inline constexpr ::anvil::Data<Root> root{1, \"root\"};"));
        CHECK(contains(h.cpp, "struct tick_slot : ::anvil::Slot {"));
        CHECK(contains(h.cpp, "inline constexpr Types::tick_slot tick_slot{{2}};"));
        CHECK(contains(h.cpp, "struct root_data : ::anvil::Data<Root> {"));
        CHECK(contains(h.cpp, "inline constexpr Types::root_data root_data{{4}};"));
        const GeneratedHeaders c_only = generate_headers(*file.file, "symbols.toml", true, false);
        CHECK((!c_only.c.empty() && c_only.cpp.empty()));

        // A rip_relative value of an export is resolved at load, not known to gen.
        const auto exported = parse_symbols_text(
            symbol("e", "export = \"E\"\nbytes = \"48 8B 05 F1 1F 00 00\"\nvalues.p = { at = 3, rip_relative = 7, type = \"T\" }\n"));
        const GeneratedHeaders e = generate_headers(*exported.file, "symbols.toml", true, true);
        CHECK(contains(e.c, "SYMVAL_E_P: an rva resolved when the game loads"));
        CHECK(contains(e.cpp, "// p: an rva resolved when the game loads"));
        CHECK(contains(e.cpp, "inline constexpr ::anvil::Data<T> p{0, \"p\"};"));

        // Comments end where they began: a note ending in a backslash, an export name with */ or a newline.
        const auto odd = parse_symbols_text(
            symbol("n", "rva = 0x1010\nbytes = \"48 8B 05 F1 1F 00 00\"\nmemory = \"code\"\nnote =\"see \\\\\"\n"
                        "values.p = { at = 3, rip_relative = 7, type = \"T\" }\n") +
            "\n[symbol.x]\nexport = \"a*/b\\nc\"\nsignature = \"void ()\"\n");
        CHECK(odd.file.has_value());
        if (!odd.file) std::printf("  parse: %s\n", odd.error.c_str());
        if (odd.file) {
            const GeneratedHeaders o = generate_headers(*odd.file, "symbols.toml", true, true);
            CHECK(o.error.empty());
            CHECK(contains(o.cpp, "// see \\.\n"));
            CHECK((!contains(o.c, "a*/b") && contains(o.c, "export a* /b c")));
            CHECK(contains(o.cpp, "// function, export a*/b c\n"));
        }
    });

    co_yield "gen refuses names the headers cannot hold";
    anvil_test::guarded([] {
        auto error = [](const std::string& text, bool c, bool cpp) {
            const auto file = parse_symbols_text(text);
            if (!file.file) return "parse: " + file.error;
            const GeneratedHeaders h = generate_headers(*file.file, "symbols.toml", c, cpp);
            return h.error + "@" + std::to_string(h.line);
        };
        CHECK(contains(error(symbol("delete", "rva = 0x10\nbytes = \"48\"\nmemory = \"code\"\n"), true, true),
                       "'delete' is a C++ keyword; rename it@3"));
        CHECK(error(symbol("delete", "rva = 0x10\nbytes = \"48\"\nmemory = \"code\"\n"), true, false) == "@0");  // C only
        CHECK(contains(error(symbol("s", "rva = 0x10\nbytes = \"48\"\nmemory = \"code\"\nvalues.id = { at = 0, size = 1 }\n"),
                             false, true),
                       "would hide the symbol's 'id' member"));
        CHECK(contains(error(symbol("s", "rva = 0x10\nbytes = \"48\"\nmemory = \"code\"\nvalues.symbol_name = { at = 0, size = 1 }\n"),
                             false, true),
                       "would hide the symbol's 'symbol_name' member"));
        // A symbol named as a member, and a value named as its symbol: neither compiles in C++.
        for (const char* name : {"id", "value", "symbol_name"}) {
            CHECK(contains(error(symbol(name, "rva = 0x10\nbytes = \"48\"\nmemory = \"code\"\n"), false, true),
                           "would hide the symbol's '" + std::string(name) + "' member"));
        }
        CHECK(contains(error(symbol("count", "rva = 0x10\nbytes = \"48\"\nmemory = \"code\"\nvalues.count = { at = 0, size = 1 }\n"),
                             false, true),
                       "a value cannot have its symbol's name"));
        CHECK(error(symbol("count", "rva = 0x10\nbytes = \"48\"\nmemory = \"code\"\nvalues.count = { at = 0, size = 1 }\n"),
                    true, false) == "@0");  // C only
        CHECK(contains(error(symbol("s", "rva = 0x10\nbytes = \"48 8B 05 F1 1F 00 00\"\nmemory = \"code\"\n"
                                         "values.s = { at = 3, rip_relative = 7, type = \"T\" }\n"),
                             false, true),
                       "sym::s is already symbol s"));
        CHECK(contains(error("build = \"b\"\n[symbol.a_b]\nrva = 0x10\nbytes = \"48\"\nmemory = \"code\"\n"
                             "values.c = { at = 0, size = 1 }\n[symbol.a]\nrva = 0x10\nbytes = \"48\"\nmemory = \"code\"\n"
                             "values.b_c = { at = 0, size = 1 }\n",
                             true, false),
                       "gives SYMVAL_A_B_C, which another value already gives@7"));
    });

    co_yield "gen rust: ids, function types, values and warnings";
    anvil_test::guarded([] {
        const auto file = parse_symbols_text(kGoodSymbols);
        const GeneratedHeaders h = generate_headers(*file.file, "symbols.toml", false, false, true);
        CHECK((h.error.empty() && h.c.empty() && h.cpp.empty() && h.warnings.empty()));
        CHECK(contains(h.rust, "pub const SPEED_OBJECT: u32 = 0;"));
        CHECK(contains(h.rust, "pub const SHORT_SITE: u32 = 6;"));
        CHECK(contains(h.rust, "/// function, rva 0x1000: returns the */ speed object\n"));
        CHECK(contains(h.rust, "pub type SpeedObjectFn = unsafe extern \"C\" fn(session: *mut c_void) -> *mut c_void;"));
        CHECK(contains(h.rust, "pub type ExportedFn = unsafe extern \"C\" fn(a: c_int, b: *const c_char) -> c_int;"));
        CHECK(contains(h.rust, "pub const ROOT_AND_DATE_ROOT: u64 = 0x3008;"));
        CHECK(contains(h.rust, "pub const ROOT_AND_DATE_DATE_OFFSET: u64 = 0x1DD0;"));
        CHECK(!contains(h.rust, "TickSlot"));  // only functions get a type

        // What gen reads: pointers (const placement), integers, floating point, bool, void, "...".
        auto fn_of = [](const std::string& signature, std::vector<GenWarning>* warnings = nullptr) {
            const auto parsed =
                parse_symbols_text("build = \"b\"\n[symbol.f]\nexport = \"F\"\nsignature = \"" + signature + "\"\n");
            if (!parsed.file) return "parse: " + parsed.error;
            const GeneratedHeaders g = generate_headers(*parsed.file, "symbols.toml", false, false, true);
            if (warnings != nullptr) *warnings = g.warnings;
            const auto at = g.rust.find("pub type FFn = ");
            if (at == std::string::npos) return "none: " + g.error;
            const auto end = g.rust.find(";\n", at);
            return g.rust.substr(at + 15, end - at - 15);
        };
        const std::string pre = "unsafe extern \"C\" fn(";
        CHECK(fn_of("void ()") == pre + ")");
        CHECK(fn_of("bool (void)") == pre + ") -> bool");
        CHECK(fn_of("unsigned long long (unsigned x, long y)") == pre + "x: c_uint, y: c_long) -> c_ulonglong");
        CHECK(fn_of("float (double d, short s, signed char c)") == pre + "d: f64, s: c_short, c: c_schar) -> f32");
        CHECK(fn_of("uint32_t (size_t n, int64_t m)") == pre + "n: usize, m: i64) -> u32");
        CHECK(fn_of("char* (const char* a, char* const b, const char* const* c, void** d)") ==
              pre + "a: *const c_char, b: *mut c_char, c: *const *const c_char, d: *mut *mut c_void) -> *mut c_char");
        CHECK(fn_of("int (int, const char*)") == pre + "arg0: c_int, arg1: *const c_char) -> c_int");
        CHECK(fn_of("int (int type, int fn)") == pre + "type_: c_int, fn_: c_int) -> c_int");
        CHECK(fn_of("int (const char* format, ...)") == pre + "format: *const c_char, ...) -> c_int");
        CHECK(fn_of("struct Root* (const Root* r)") == pre + "r: *const c_void) -> *mut c_void");

        // Anything else by value is *mut c_void and a warning, at the symbol's line; behind a pointer it is quiet.
        std::vector<GenWarning> warnings;
        CHECK(fn_of("Root (Root r, void (*cb)(int), int t[4])", &warnings) ==
              pre + "r: *mut c_void, arg1: *mut c_void, arg2: *mut c_void) -> *mut c_void");
        CHECK((warnings.size() == 4 && warnings[0].line == 2 && contains(warnings[0].message, "symbol f: parameter 1 (Root r)")));
        CHECK(contains(warnings[0].message, "does not know the type 'Root' passed by value"));
        CHECK((contains(warnings[1].message, "parameter 2") && contains(warnings[1].message, "does not translate this syntax")));
        CHECK(contains(warnings[3].message, "symbol f: result (Root)"));
        fn_of("Root* (Root* r)", &warnings);
        CHECK(warnings.empty());

        // Names the module cannot hold twice.
        const auto clash = parse_symbols_text(
            "build = \"b\"\n[symbol.a_b]\nrva = 0x10\nbytes = \"48\"\nmemory = \"code\"\nvalues.c = { at = 0, size = 1 }\n"
            "[symbol.a]\nrva = 0x20\nbytes = \"48\"\nmemory = \"code\"\nvalues.b_c = { at = 0, size = 1 }\n");
        const GeneratedHeaders c = generate_headers(*clash.file, "symbols.toml", false, false, true);
        CHECK((contains(c.error, "the Rust name A_B_C is already symbol a_b: value c") && c.line == 7));
        CHECK((c.rust.empty() && c.warnings.empty()));
    });

    co_yield "gen rust-sdk: the --lang rust file with every symbol typed by its kind, a function by its type";
    anvil_test::guarded([] {
        const auto file = parse_symbols_text(kGoodSymbols);
        const GeneratedHeaders plain = generate_headers(*file.file, "symbols.toml", false, false, true);
        const GeneratedHeaders h = generate_headers(*file.file, "symbols.toml", false, false, false, true);
        CHECK((h.error.empty() && h.c.empty() && h.cpp.empty() && h.warnings.empty()));
        CHECK((!contains(plain.rust, "anvil::FnSymbol") && !contains(plain.rust, "pub mod typed")));
        // Everything of --lang rust, in the same words.
        CHECK(contains(h.rust, "pub const SPEED_OBJECT: u32 = 0;"));
        CHECK(contains(h.rust, "pub type SpeedObjectFn = unsafe extern \"C\" fn(session: *mut c_void) -> *mut c_void;"));
        CHECK(contains(h.rust, "pub const ROOT_AND_DATE_ROOT: u64 = 0x3008;"));
        CHECK(contains(h.rust, "sym::typed needs the anvil-sdk crate"));
        CHECK(contains(h.rust, "pub mod typed {\n"));
        CHECK(contains(h.rust, "    pub const SPEED_OBJECT: ::anvil::FnSymbol<super::SpeedObjectFn> =\n"
                               "        unsafe { ::anvil::FnSymbol::new(super::SPEED_OBJECT) };\n"));
        CHECK(contains(h.rust, "    pub const EXPORTED: ::anvil::FnSymbol<super::ExportedFn> ="));
        // The other kinds: a mid hook takes a site, a pointer swap a slot, a byte patch anything but a slot.
        CHECK(!contains(h.rust, "FnSymbol<super::TickSlotFn>"));
        CHECK(contains(h.rust, "    pub const TICK_SLOT: ::anvil::SlotSymbol = ::anvil::SlotSymbol::new(super::TICK_SLOT);\n"));
        CHECK(contains(h.rust, "    pub const ROOT_AND_DATE: ::anvil::SiteSymbol = ::anvil::SiteSymbol::new(super::ROOT_AND_DATE);\n"));
        CHECK(contains(h.rust, "    pub const ROOT_DATA: ::anvil::DataSymbol = ::anvil::DataSymbol::new(super::ROOT_DATA);\n"));

        // An untyped function where the Rust type is not exactly the signature.
        auto typed_of = [](const std::string& signature) {
            const auto parsed =
                parse_symbols_text("build = \"b\"\n[symbol.f]\nexport = \"F\"\nsignature = \"" + signature + "\"\n");
            if (!parsed.file) return "parse: " + parsed.error;
            const GeneratedHeaders g = generate_headers(*parsed.file, "symbols.toml", false, false, false, true);
            const auto at = g.rust.find("pub mod typed {\n");
            if (at == std::string::npos) return "none: " + g.error;
            return g.rust.substr(at + 16, g.rust.find("\n}", at) - at - 16);
        };
        CHECK(contains(typed_of("int (int a)"), "pub const F: ::anvil::FnSymbol<super::FFn> ="));
        const std::string raw = "\n    /// `super::F` as a [`::anvil::RawFnSymbol`].\n"
                                "    pub const F: ::anvil::RawFnSymbol = ::anvil::RawFnSymbol::new(super::F);";
        CHECK(typed_of("int (const char* format, ...)") ==
              "    // F: no anvil::FnSymbol, a variadic function cannot be a Rust detour; hook it with the unsafe host.hook." +
                  raw);
        CHECK(typed_of("Root (int a)") ==
              "    // F: no anvil::FnSymbol, a type in it is a guess (the warning at FFn); hook it with the unsafe host.hook." +
                  raw);
        CHECK(contains(typed_of("void (int a, int b, int c, int d, int e, int f, int g, int h, int i, int j, int k, int l)"),
                       "pub const F: ::anvil::FnSymbol<super::FFn>"));
        CHECK(contains(typed_of("void (int a, int b, int c, int d, int e, int f, int g, int h, int i, int j, int k, int l, int m)"),
                       "F: no anvil::FnSymbol, more parameters than anvil::FnPtr covers (12)"));
        const auto site = parse_symbols_text("build = \"b\"\n[symbol.d]\nrva = 0x10\nbytes = \"48\"\nmemory = \"code\"\n");
        CHECK((site.file && contains(generate_headers(*site.file, "symbols.toml", false, false, false, true).rust,
                                    "pub mod typed {\n    /// `super::D` as a [`::anvil::SiteSymbol`].\n")));
        const auto none = parse_symbols_text("build = \"b\"\n");
        CHECK((none.file && contains(generate_headers(*none.file, "symbols.toml", false, false, false, true).rust,
                                    "pub mod typed {\n    // symbols.toml declares no symbol.\n}\n")));
    });

    co_yield "check without symbols, and the files it needs";
    anvil_test::guarded([&] {
        const auto report = fx.check(fx.plugin("plain", ""), false);
        CHECK((report.exit_code == kExitOk && report.problems.empty() && report.plugin == "plain"));
        CHECK(contains(format_report(report, Format::Text), "plain: no symbols.toml (runs on every game build): OK"));
        CHECK(fx.check(fx.root / "missing", false).exit_code == kExitCannotCheck);

        const fs::path bad = fx.plugin("bad", "");
        write(bad / "plugin.toml", plugin_toml("bad", "phase2 = 1\n"));
        const auto bad_report = fx.check(bad, false);
        CHECK((bad_report.exit_code == kExitProblems && has_problem(bad_report, 8, "unknown key 'phase2'")));
        CHECK((bad_report.problems.size() == 1 && bad_report.problems[0].file.ends_with("bad/plugin.toml")));

        const fs::path no_file = fx.plugin("no-file", "");
        write(no_file / "plugin.toml", plugin_toml("no-file", "symbols = \"symbols.toml\"\n"));
        CHECK(has_problem(fx.check(no_file, false), 8, "symbols file 'symbols.toml' not found"));

        const auto broken = fx.check(fx.plugin("broken", symbol("s", "rva = 0x10\nmemory = \"code\"\nbytes = \"4\"\n")), false);
        CHECK((broken.exit_code == kExitProblems && has_problem(broken, 6, "bytes must be pairs")));
        CHECK(broken.problems[0].file.ends_with("broken/symbols.toml"));
    });

    co_yield "check warns about syntax only TOML 1.1 has (#821)";
    anvil_test::guarded([&] {
        const auto use = [](std::string_view text) {
            const auto found = first_toml_1_1(text);
            return found ? std::to_string(found->line) + ": " + found->what : std::string();
        };
        // TOML 1.0, with what looks like the others.
        for (const char* ok : {
                 "a = { b = 1, c = [\n  1,\n  2, # two,\n] }\n", "a = [\n  { b = 1 },\n  { b = 2 },\n]\n",
                 "# 07:32 { ,}\na = \"07:32 { ,}\"\nb = 'C:\\x\\e'\nc = \"a\\\\x\"\n",
                 "a = \"\"\"\n{ 07:32\n\"two\" \\\n  more\"\"\"\"\"\nb = \"\"\nc = \"\"\"\"\"\"\nd = { e = \"\"\"\n\"\"\" }\n",
                 "a = 07:32:00\nb = 1979-05-27T07:32:00.5-07:00\nc = 1979-05-27 00:32:00Z\n", "[a.\"b,\"]\n[[c]]\nd = {}\n", ""}) {
            CHECK(use(ok) == "");
        }
        CHECK(use("a = 1\nb = { c = 1,\n d = 2 }\n") == "2: a line break in an inline table");
        CHECK(use("b = { # c\n d = 2 }\n") == "1: a line break in an inline table");
        CHECK(use("a = [\n { c = 1, },\n]\n") == "2: a comma after an inline table's last value");
        CHECK(use("a = \"\"\"\n\n\"\"\"\nb = \"\\e[0m\"\n") == "4: the escape \\e");
        CHECK(use("a = \"\"\"\n\\x41\"\"\"\n") == "2: the escape \\x");
        CHECK(use("a = 07:32\n") == "1: a time without seconds");
        CHECK(use("a = 1979-05-27T07:32-07:00\n") == "1: a time without seconds");
        // The check: a warning at the line, and the plugin still passes.
        const fs::path dir = fx.plugin("newer", "");
        write(dir / "plugin.toml", plugin_toml("newer", "[[dependencies]]\nid = \"anvil-overlay\"\noptional = true\n"));
        CHECK(fx.check(dir, false).warnings.empty());
        write(dir / "plugin.toml", plugin_toml("newer", "dependencies = [{ id = \"anvil-overlay\", optional = true, }]\n"));
        const auto warned = fx.check(dir, false);
        CHECK((warned.exit_code == kExitOk && warned.warnings.size() == 1 && warned.warnings[0].line != 0));
        CHECK((!warned.warnings.empty() && contains(warned.warnings[0].message, "inline table's last value is TOML 1.1")));
    });

    co_yield "check lists modules and warns about an anvil range older than modules (ADR 0011)";
    anvil_test::guarded([&] {
        const fs::path dir = fx.plugin("modular", "");
        const std::string modules =
            "\n[[modules]]\nid = \"look\"\nname = \"Look\"\naffects_gameplay = false\n"
            "\n[[modules]]\nid = \"act\"\nname = \"Act\"\naffects_gameplay = true\nallow_ironman = \"opt-in\"\n"
            "default = false\n";
        write(dir / "plugin.toml", plugin_toml("modular", "anvil = \">=1.22.0\"\n" + modules));
        // Module names are texts to translate: the warning of a plugin without translations is not this test's.
        const auto own = [](const CheckReport& r) {
            std::vector<Problem> out;
            for (const auto& w : r.warnings) {
                if (!contains(w.file, "translations")) out.push_back(w);
            }
            return out;
        };
        const auto ok = fx.check(dir, false);
        CHECK((ok.exit_code == kExitOk && own(ok).empty()));
        const std::string text = format_report(ok, Format::Text);
        CHECK(contains(text, "module modular.look: Look (does not affect gameplay, on by default)\n"));
        CHECK(contains(text, "module modular.act: Act (affects gameplay, ironman opt-in, off by default)\n"));
        CHECK(contains(text, "modular: no symbols.toml (runs on every game build); 2 module(s): OK"));
        CHECK(!contains(format_report(ok, Format::Github), "module modular.look"));
        const std::string json = report_json(ok);
        CHECK(contains(json, "{\"id\": \"look\", \"name\": \"Look\", \"affects_gameplay\": false, "
                             "\"allow_ironman\": false, \"allow_multiplayer\": false, \"default\": true}"));
        CHECK(contains(json, "\"allow_ironman\": \"opt-in\", \"allow_multiplayer\": false, \"default\": false}"));

        for (const std::string range : {"anvil = \">=1.20.0\"\n", "anvil = \"^1.0\"\n", ""}) {
            write(dir / "plugin.toml", plugin_toml("modular", range + modules));
            const auto old = fx.check(dir, false);
            CHECK((old.exit_code == kExitOk && own(old).size() == 1));
            CHECK((!own(old).empty() && contains(own(old)[0].message, "declare anvil = \">=1.22.0\"")));
        }
        write(dir / "plugin.toml", plugin_toml("modular", "anvil = \">=2.0.0\"\n" + modules));
        CHECK(own(fx.check(dir, false)).empty());
        write(dir / "plugin.toml", plugin_toml("modular", "anvil = \">=1.0.0\"\n"));
        CHECK(fx.check(dir, false).warnings.empty());  // no modules, no warning
    });

    co_yield "check settings.toml: module, retired, the warnings of ADR 0013";
    anvil_test::guarded([&] {
        const fs::path dir = fx.plugin("lode", "");
        const std::string head =
            "settings = \"settings.toml\"\nanvil = \">=1.23.0\"\n"
            "\n[[modules]]\nid = \"flows\"\nname = \"Flows\"\ngroup = \"Trade\"\naffects_gameplay = true\n"
            "allow_multiplayer = \"opt-in\"\n";
        write(dir / "plugin.toml", plugin_toml("lode", head));
        const std::string ok_settings =
            "[setting.flip_ratio]\ntype = \"float\"\ndefault = 1.5\nlabel = \"Flip\"\nmodule = \"flows\"\n"
            "affects_gameplay = true\n"
            "[setting.drill_key]\ntype = \"key\"\ndefault = \"F9\"\nlabel = \"Key\"\nmodule = \"flows\"\nadvanced = true\n"
            "[retired.flows_mode]\nmodule = \"flows\"\noff = [\"off\"]\n";
        write(dir / "settings.toml", ok_settings);
        // The warnings of settings.toml and plugin.toml (the module's group asks for translations too).
        const auto own = [](const CheckReport& r) {
            std::vector<Problem> out;
            for (const auto& w : r.warnings) {
                if (!contains(w.file, "translations")) out.push_back(w);
            }
            return out;
        };
        const auto ok = fx.check(dir, false);
        print_problems(ok);
        CHECK((ok.exit_code == kExitOk && own(ok).empty() && ok.settings == 2));

        // An undeclared module: an error at its line, and the loader's reason.
        write(dir / "settings.toml", "[setting.a]\ntype = \"bool\"\ndefault = true\nlabel = \"A\"\nmodule = \"flow\"\n"
                                     "affects_gameplay = false\n");
        const auto bad = fx.check(dir, false);
        CHECK((bad.exit_code == kExitProblems &&
              has_problem(bad, 5, "setting a: module 'flow' is not declared in plugin.toml [[modules]]")));
        CHECK(bad.skip_reason == "settings.toml: setting a: module 'flow' is not declared in plugin.toml [[modules]]");

        // A setting named as a module, and one without affects_gameplay in a module that offers multiplayer.
        write(dir / "settings.toml", "[setting.flows]\ntype = \"bool\"\ndefault = true\nlabel = \"Flows\"\n"
                                     "affects_gameplay = false\n"
                                     "[setting.cooldown]\ntype = \"int\"\ndefault = 24\nlabel = \"C\"\nmodule = \"flows\"\n");
        const auto warned = own(fx.check(dir, false));
        CHECK(warned.size() == 2);
        if (warned.size() == 2) {
            CHECK((warned[0].line == 1 && contains(warned[0].message, "has the name of module flows")));
            CHECK((warned[1].line == 6 && contains(warned[1].message, "setting cooldown of module flows, which offers multiplayer")));
        }

        // Two retired settings of one module, one with an on list: a warning at the later one;
        // two with only off lists, or each of its own module, none.
        write(dir / "plugin.toml", plugin_toml("lode", head + "\n[[modules]]\nid = \"log\"\nname = \"Log\"\naffects_gameplay = false\n"));
        write(dir / "settings.toml", "[retired.flows_mode]\nmodule = \"flows\"\noff = [\"off\"]\n\n"
                                     "[retired.flows_switch]\nmodule = \"flows\"\non = [true]\noff = [false]\n\n"
                                     "[retired.log_mode]\nmodule = \"log\"\non = [\"on\"]\n");
        const auto twice = own(fx.check(dir, false));
        CHECK(twice.size() == 1);
        if (twice.size() == 1) {
            CHECK((twice[0].line == 5 && twice[0].message ==
                  "retired flows_mode and flows_switch both name module flows and one of them has an on list: when a "
                  "player's values of the two disagree (one in off, the other in on), off wins, whatever their order "
                  "in the file: check that this is what the old settings meant"));
        }
        write(dir / "settings.toml", "[retired.flows_mode]\nmodule = \"flows\"\noff = [\"off\"]\n\n"
                                     "[retired.flows_old]\nmodule = \"flows\"\noff = [false]\n");
        CHECK(own(fx.check(dir, false)).empty());
        write(dir / "plugin.toml", plugin_toml("lode", head));

        // The keys need Anvil 1.23.0.
        write(dir / "plugin.toml", plugin_toml("lode", "settings = \"settings.toml\"\nanvil = \">=1.22.0\"\n"
                                                       "\n[[modules]]\nid = \"flows\"\nname = \"Flows\"\naffects_gameplay = false\n"));
        write(dir / "settings.toml", ok_settings);
        const auto old = own(fx.check(dir, false));
        CHECK(old.size() == 1);
        CHECK((!old.empty() && contains(old[0].message, "'retired' (ADR 0013) needs Anvil 1.23.0") &&
              contains(old[0].message, "declare anvil = \">=1.23.0\"")));
    });

    co_yield "check settings.toml: the schema at its line, and the loader's reason";
    anvil_test::guarded([&] {
        const fs::path dir = fx.plugin("with-settings", "");
        write(dir / "plugin.toml", plugin_toml("with-settings", "settings = \"settings.toml\"\n"));
        write(dir / "settings.toml", "[setting.enabled]\ntype = \"bool\"\ndefault = true\nlabel = \"Enabled\"\n");
        const auto ok = fx.check(dir, false);
        CHECK((ok.exit_code == kExitOk && ok.has_settings && ok.settings == 1 && ok.skip_reason.empty()));
        CHECK(contains(format_report(ok, Format::Text),
                       "with-settings: no symbols.toml (runs on every game build); 1 setting(s): OK"));
        CHECK(contains(report_json(ok), "\"settings\": 1,"));
        write(dir / "settings.toml", "\xEF\xBB\xBF[setting.enabled]\ntype = \"bool\"\ndefault = 1\nlabel = \"Enabled\"\n");
        const auto bad = fx.check(dir, false);
        CHECK((bad.exit_code == kExitProblems && has_problem(bad, 3, "setting enabled: default must be true or false")));
        CHECK((bad.problems.size() == 1 && bad.problems[0].file.ends_with("with-settings/settings.toml")));
        CHECK(bad.skip_reason == "settings.toml: setting enabled: default must be true or false");
    });

    // #80: a name gen refuses passed check, and the build failed later.
    co_yield "check reports the names gen refuses, at their line";
    anvil_test::guarded([&] {
        const auto value = fx.check(fx.plugin("value-id", symbol("script", "rva = 0x10\nbytes = \"48 8B 05 00\"\nmemory = \"code\"\n"
                                                                            "values.id = { at = 3, size = 1 }\n")),
                                    false);
        CHECK((value.exit_code == kExitProblems &&
              has_problem(value, 3, "symbol script: value id: the name would hide the symbol's 'id' member; rename it")));
        CHECK(value.skip_reason.empty());  // the loader does not care
        const auto keyword = fx.check(fx.plugin("keyword", symbol("delete", "rva = 0x10\nbytes = \"48\"\nmemory = \"code\"\n")), false);
        CHECK(has_problem(keyword, 3, "symbol delete: 'delete' is a C++ keyword; rename it"));
        const auto rust = fx.check(
            fx.plugin("rust-clash", "build = \"test-build\"\n[symbol.a_b]\nrva = 0x10\nbytes = \"48\"\nmemory = \"code\"\n"
                                    "[symbol.a]\nrva = 0x20\nbytes = \"48\"\nmemory = \"code\"\n"
                                    "values.b = { at = 0, size = 1 }\n"),
            false);  // SYM_A_B and SYMVAL_A_B in C; A_B twice in Rust
        CHECK(has_problem(rust, 6, "symbol a: value b: the Rust name A_B is already symbol a_b"));
        CHECK(rust.problems[0].file.ends_with("rust-clash/symbols.toml"));

        const fs::path dir = fx.plugin("option-get", "");
        write(dir / "plugin.toml", plugin_toml("option-get", "settings = \"settings.toml\"\n"));
        write(dir / "settings.toml", "[setting.m]\ntype = \"enum\"\nvalues = [{ name = \"a\" }, { name = \"get\" }]\n"
                                     "default = \"a\"\nlabel = \"M\"\n");
        const auto option = fx.check(dir, false);
        CHECK((option.exit_code == kExitProblems && option.problems.size() == 1 &&
              has_problem(option, 1, "setting m: option get: the name would hide the setting's 'get' member")));
        CHECK((option.problems[0].file.ends_with("option-get/settings.toml") && option.skip_reason.empty()));
    });

    co_yield "gen writes settings headers and refuses names they cannot hold";
    anvil_test::guarded([] {
        auto error = [](const std::string& text, bool c, bool cpp) {
            const auto file = parse_settings_text(text);
            if (!file.file) return "parse: " + file.error;
            const GeneratedHeaders h = generate_settings_headers(*file.file, "settings.toml", c, cpp);
            return h.error + "@" + std::to_string(h.line);
        };
        auto with_options = [](const std::string& name, const std::string& options) {
            return "[setting." + name + "]\ntype = \"enum\"\nvalues = [" + options + "]\ndefault = \"a\"\nlabel = \"X\"\n";
        };
        const std::string keyword = with_options("m", "{ name = \"a\" }, { name = \"delete\" }");
        CHECK(contains(error(keyword, false, true), "setting m: option delete: 'delete' is a C++ keyword; rename it@1"));
        CHECK(error(keyword, true, false) == "@0");  // C only
        CHECK(contains(error(with_options("m", "{ name = \"a\" }, { name = \"get\" }"), false, true),
                       "would hide the setting's 'get' member"));
        // A setting named as a member, and an option named as its setting.
        for (const char* name : {"get", "restart", "minimum", "setting_name"}) {
            CHECK(contains(error(with_options(name, "{ name = \"a\" }"), false, true),
                           "would hide the setting's '" + std::string(name) + "' member"));
        }
        CHECK(contains(error(with_options("mode", "{ name = \"a\" }, { name = \"mode\" }"), false, true),
                       "an option cannot have its setting's name"));
        CHECK(contains(error(with_options("m", "{ name = \"a\" }") + with_options("m_value", "{ name = \"a\" }"), false, true),
                       "the options of setting m: cfg::Types::m_value is already setting m_value"));
        CHECK(contains(error(with_options("m", "{ name = \"a\" }, { name = \"b\" }") + with_options("m_b", "{ name = \"a\" }"),
                             true, false),
                       "setting m: option b gives CFG_M_B, which setting m_b already gives@1"));
        CHECK(contains(error("[setting.new]\ntype = \"bool\"\ndefault = true\nlabel = \"X\"\n", true, true),
                       "'new' is a C++ keyword"));
        const auto none = generate_settings_headers(SettingsFile{}, "settings.toml", true, true);
        CHECK((none.error.empty() && contains(none.c, "declares no settings") && contains(none.cpp, "namespace cfg {")));
    });

    co_yield "gen rust: settings ids, enum options and key flags";
    anvil_test::guarded([] {
        const auto file = parse_settings_text(
            "[setting.budget]\ntype = \"int\"\ndefault = 5\nmin = 1\nmax = 9\nlabel = \"Budget\"\n"
            "[setting.mode]\ntype = \"enum\"\nvalues = [{ name = \"fast\", label = \"Fast one\" }, { name = \"slow\" }]\n"
            "default = \"slow\"\nlabel = \"Mode\"\nrestart = false\n"
            "[setting.toggle]\ntype = \"key\"\ndefault = \"\"\nlabel = \"Toggle\"\n");
        CHECK(file.file.has_value());
        const GeneratedHeaders h = generate_settings_headers(*file.file, "settings.toml", false, false, true);
        CHECK((h.error.empty() && h.c.empty() && h.cpp.empty()));
        CHECK(contains(h.rust, "pub const BUDGET: u32 = 0;"));
        CHECK(contains(h.rust, "pub const MODE: u32 = 1;"));
        CHECK(contains(h.rust, "pub const TOGGLE: u32 = 2;"));
        CHECK(contains(h.rust, "/// Fast one\npub const MODE_FAST: i64 = 0;"));
        CHECK(contains(h.rust, "pub const MODE_SLOW: i64 = 1;"));
        CHECK(contains(h.rust, "pub const KEY_CTRL: i64 = 0x200;"));
        CHECK((!contains(h.rust, "pub mod typed") && !contains(h.rust, "anvil::Setting")));
        // --lang rust-sdk: the same, and cfg::typed with each setting's value type.
        const GeneratedHeaders sdk = generate_settings_headers(*file.file, "settings.toml", false, false, false, true);
        CHECK((sdk.error.empty() && sdk.c.empty() && sdk.cpp.empty() && contains(sdk.rust, "pub const MODE_SLOW: i64 = 1;")));
        CHECK(contains(sdk.rust, "cfg::typed needs the anvil-sdk crate"));
        CHECK(contains(sdk.rust, "pub mod typed {\n"));
        CHECK(contains(sdk.rust, "    pub const BUDGET: ::anvil::Setting<i64> = ::anvil::Setting::new(super::BUDGET);\n"));
        CHECK(contains(sdk.rust, "    pub const MODE: ::anvil::Setting<i64> = ::anvil::Setting::new(super::MODE);\n"));
        CHECK(contains(sdk.rust, "    pub const TOGGLE: ::anvil::Setting<::anvil::Key> = ::anvil::Setting::new(super::TOGGLE);\n"));
        const auto kinds = parse_settings_text("[setting.a]\ntype = \"bool\"\ndefault = true\nlabel = \"A\"\n"
                                               "[setting.f]\ntype = \"float\"\ndefault = 0.5\nlabel = \"F\"\n"
                                               "[setting.s]\ntype = \"string\"\ndefault = \"x\"\nlabel = \"S\"\n");
        CHECK(kinds.file.has_value());
        if (kinds.file) {
            const std::string typed = generate_settings_headers(*kinds.file, "settings.toml", false, false, false, true).rust;
            CHECK((contains(typed, "pub const A: ::anvil::Setting<bool> =") && contains(typed, "pub const F: ::anvil::Setting<f64> =") &&
                  contains(typed, "pub const S: ::anvil::Setting<String> =")));
        }
        CHECK(!contains(generate_settings_headers(*parse_settings_text("[setting.a]\ntype = \"bool\"\ndefault = true\nlabel = \"A\"\n").file,
                                                  "settings.toml", false, false, true)
                            .rust,
                        "KEY_"));
        // Names the module cannot hold twice.
        const auto clash = parse_settings_text(
            "[setting.m]\ntype = \"enum\"\nvalues = [{ name = \"b\" }, { name = \"c\" }]\ndefault = \"b\"\nlabel = \"M\"\n"
            "[setting.m_b]\ntype = \"bool\"\ndefault = true\nlabel = \"X\"\n");
        const GeneratedHeaders c = generate_settings_headers(*clash.file, "settings.toml", false, false, true);
        CHECK((contains(c.error, "setting m: option b gives M_B, which setting m_b already gives") && c.line == 1));
        const auto none = generate_settings_headers(SettingsFile{}, "settings.toml", false, false, true);
        CHECK((none.error.empty() && contains(none.rust, "declares no settings")));
    });

    co_yield "check --exe verifies, writes symbols.lock, and check without it reads the lock";
    anvil_test::guarded([&] {
        const fs::path dir = fx.plugin("good", kGoodSymbols);
        const auto missing = fx.check(dir, false);
        CHECK((missing.exit_code == kExitProblems && has_problem(missing, 0, "symbols.lock is missing")));

        const auto first = fx.check(dir, true);
        print_problems(first);
        CHECK((first.exit_code == kExitOk && first.lock == "written" && first.exe_build == "test-build"));
        CHECK((first.exe_sha256 == fx.exe_sha256 && first.symbols == 7 && first.build == "test-build"));
        const std::string lock = read(dir / kLockFile);
        CHECK((contains(lock, "result = \"ok\"") && contains(lock, "build = \"test-build\"")));
        CHECK(contains(lock, "exe_sha256 = \"" + fx.exe_sha256 + "\""));
        CHECK(contains(lock, "tool = \"anvil " ANVIL_VERSION "\""));
        CHECK(fx.check(dir, true).lock == "unchanged");

        const auto offline = fx.check(dir, false);
        CHECK((offline.exit_code == kExitOk && offline.lock == "matches"));

        // CRLF and a BOM (another checkout of the same file) keep the digest.
        std::string crlf = "\xEF\xBB\xBF";
        for (char c : std::string(kGoodSymbols)) crlf += c == '\n' ? std::string("\r\n") : std::string(1, c);
        write(dir / "symbols.toml", crlf);
        CHECK(fx.check(dir, false).exit_code == kExitOk);

        write(dir / "symbols.toml", std::string(kGoodSymbols) + "# changed\n");
        const auto stale = fx.check(dir, false);
        CHECK((stale.exit_code == kExitProblems && has_problem(stale, 5, "stale: symbols.toml changed")));
        CHECK(stale.problems[0].file.ends_with("good/symbols.lock"));

        write(dir / kLockFile, "format = 1\nresult = \"ok\"\n");
        CHECK(has_problem(fx.check(dir, false), 0, "missing or invalid 'tool'"));
        write(dir / kLockFile, lock + "extra = 1\n");
        CHECK(has_problem(fx.check(dir, false), 9, "unknown key 'extra'"));
    });

    co_yield "check --exe reports the build and every failing symbol at its line";
    anvil_test::guarded([&] {
        const fs::path other = fx.plugin("other-build", "build = \"other-build\"\n" + std::string(kGoodSymbols).substr(21));
        const auto mismatch = fx.check(other, true);
        CHECK((mismatch.exit_code == kExitProblems && has_problem(mismatch, 1, "symbols.toml is for other-build, eu4.exe is test-build")));
        CHECK(mismatch.problems.size() == 1);
        // A build the file does not declare is reported and writes no lock (anvil#545, CLI3).
        CHECK((mismatch.lock.empty() && !fs::exists(other / kLockFile)));
        CHECK(has_problem(fx.check(other, false), 0, "symbols.lock is missing"));

        const fs::path unknown_exe = fx.root / "game" / "other.exe";
        TestImage image = boundary_image();
        image.put(0x10F0, {0xCC});
        const auto bytes = image.file();
        write(unknown_exe, std::string(bytes.begin(), bytes.end()));
        const fs::path unknown_dir = fx.plugin("unknown", kGoodSymbols);
        const auto unknown = fx.check(unknown_dir, true, unknown_exe);
        CHECK(has_problem(unknown, 1, "is not a game build this Anvil knows"));
        CHECK((unknown.lock.empty() && !fs::exists(unknown_dir / kLockFile)));

        // The lock of a clean check stays when the exe is of another build or one Anvil does not know.
        CHECK(fx.check(unknown_dir, true).lock == "written");
        const std::string lock = read(unknown_dir / kLockFile);
        CHECK(fx.check(unknown_dir, true, unknown_exe).exit_code == kExitProblems);
        CHECK(read(unknown_dir / kLockFile) == lock);
        CheckOptions other_build;
        other_build.plugin_dir = unknown_dir;
        other_build.exe = unknown_exe;
        other_build.build_of = [](std::string_view) -> const char* { return "other-build"; };
        const auto undeclared = check_plugin(other_build);
        CHECK((has_problem(undeclared, 1, "symbols.toml is for test-build, other.exe is other-build") && undeclared.lock.empty()));
        CHECK(read(unknown_dir / kLockFile) == lock);
        const auto offline = fx.check(unknown_dir, false);
        CHECK((offline.exit_code == kExitOk && offline.lock == "matches"));

        const auto failing = fx.check(fx.plugin("failing", std::string(kGoodSymbols) +
                                                                "\n[symbol.wrong]\nrva = 0x1000\nbytes = \"48 8B 81\"\nmemory = \"code\"\n"
                                                                "\n[symbol.not_read]\nrva = 0x2000\nmemory = \"write\"\npoints_to = 0x1000\n"),
                                      true);
        CHECK(failing.problems.size() == 2);
        CHECK(has_problem(failing, 43, "symbol wrong (rva 0x1000): byte +0x2 (rva 0x1002) expected 0x81, found 0x82"));
        CHECK(has_problem(failing, 48, "declared write memory, section .rdata is read"));
        CHECK((failing.lock == "written" && contains(read(fx.root / "failing" / kLockFile), "result = \"problems\"")));
        CHECK(has_problem(fx.check(fx.root / "failing", false), 8, "the last anvil check --exe (eu4.exe test-build) found problems"));

        CHECK(fx.check(fx.plugin("no-exe", kGoodSymbols), true, fx.root / "nothing.exe").exit_code == kExitCannotCheck);
        write(fx.root / "game" / "text.exe", "MZ not a PE");
        const auto not_pe = fx.check(fx.plugin("not-pe", kGoodSymbols), true, fx.root / "game" / "text.exe");
        CHECK((not_pe.exit_code == kExitCannotCheck && !fs::exists(fx.root / "not-pe" / kLockFile)));
    });

    co_yield "check --exe with several builds keeps one check per build in symbols.lock";
    anvil_test::guarded([&] {
        const fs::path second_exe = fx.root / "game" / "second.exe";
        TestImage image = boundary_image();
        image.put(0x1000, {0x48, 0x8B, 0x82, 0xF8, 0x03, 0x00, 0x00, 0xC3});  // the field 0x20 lower
        const auto image_bytes = image.file();
        write(second_exe, std::string(image_bytes.begin(), image_bytes.end()));
        const std::string first_sha = fx.exe_sha256, second_sha = sha256_file(second_exe);
        auto check = [&](const fs::path& dir, const fs::path& exe) {
            CheckOptions options;
            options.plugin_dir = dir;
            options.exe = exe;
            options.build_of = [=](std::string_view sha) -> const char* {
                return sha == first_sha ? "test-build" : sha == second_sha ? "second-build" : nullptr;
            };
            return check_plugin(options);
        };
        const std::string text = "builds = [\"test-build\", \"second-build\"]\n"
                                 "\n"
                                 "[symbol.speed_object]\n"
                                 "rva = 0x1000\n"
                                 "memory = \"code\"\n"
                                 "signature = \"void* (void* session)\"\n"
                                 "values.speed = { at = 3, size = 4 }\n"
                                 "build.\"test-build\" = { bytes = \"48 8B 82 18 04 00 00 C3\" }\n"
                                 "build.\"second-build\" = { bytes = \"48 8B 82 F8 03 00 00 C3\" }\n";
        const fs::path dir = fx.plugin("several", text);

        const auto first = check(dir, fx.exe);
        print_problems(first);
        CHECK((first.exit_code == kExitOk && first.lock == "written" && first.build == "test-build"));
        CHECK(first.builds == std::vector<std::string>({"test-build", "second-build"}));
        CHECK(contains(format_report(first, Format::Text), "1 symbol(s) for test-build, second-build"));
        CHECK(contains(report_json(first), "\"builds\": [\"test-build\", \"second-build\"]"));
        std::string lock = read(dir / kLockFile);
        CHECK((contains(lock, "format = 2\n") && contains(lock, "[[check]]\nbuild = \"test-build\"\nexe_sha256 = \"" + first_sha)));
        CHECK(!contains(lock, "second-build"));
        const auto incomplete = fx.check(dir, false);
        CHECK((incomplete.exit_code == kExitProblems && has_problem(incomplete, 0, "no check of build second-build")));

        const auto second = check(dir, second_exe);
        print_problems(second);
        CHECK((second.exit_code == kExitOk && second.lock == "written" && second.build == "second-build"));
        lock = read(dir / kLockFile);
        CHECK((contains(lock, "build = \"test-build\"") && lock.find("test-build\"\nexe") < lock.find("second-build\"\nexe")));
        CHECK((check(dir, second_exe).lock == "unchanged" && check(dir, fx.exe).lock == "unchanged"));
        const auto offline = fx.check(dir, false);
        CHECK((offline.exit_code == kExitOk && offline.lock == "matches"));
        const LockResult parsed = parse_lock(lock);
        CHECK((parsed.lock && parsed.lock->format == 2 && parsed.lock->checks.size() == 2 && parsed.lock->checks[1].ok));

        // A build the file does not declare is reported and leaves the lock alone.
        const fs::path unknown_exe = fx.root / "game" / "third.exe";
        image.put(0x10F0, {0xCC});
        const auto unknown_bytes = image.file();
        write(unknown_exe, std::string(unknown_bytes.begin(), unknown_bytes.end()));
        const auto unknown = check(dir, unknown_exe);
        CHECK((has_problem(unknown, 1, "symbols.toml declares test-build, second-build") && unknown.lock.empty()));
        CHECK(read(dir / kLockFile) == lock);

        // A failing symbol is reported at its build's table; a changed file drops the other build's check.
        write(dir / "symbols.toml", text.substr(0, text.rfind("F8 03")) + "F9 03 00 00 C3\" }\n");
        const auto failing = check(dir, second_exe);
        CHECK(has_problem(failing, 9, "in build second-build: symbol speed_object (rva 0x1000): byte +0x3"));
        lock = read(dir / kLockFile);
        CHECK((contains(lock, "result = \"problems\"") && !contains(lock, "test-build\"\nexe")));
        CHECK(has_problem(fx.check(dir, false), 10, "the last anvil check --exe (eu4.exe second-build) found problems"));

        write(dir / kLockFile, "format = 2\ntool = \"t\"\nsymbols_sha256 = \"x\"\n\n[[check]]\nbuild = \"b\"\nexe_sha256 = \"y\"\n"
                               "result = \"ok\"\nextra = 1\n");
        CHECK(has_problem(fx.check(dir, false), 9, "unknown key 'check.extra'"));
        write(dir / kLockFile, "format = 3\n");
        CHECK(has_problem(fx.check(dir, false), 1, "format 3 is not supported"));
    });

    co_yield "check --exe: a symbol absent on the exe's build is listed, not verified";
    anvil_test::guarded([&] {
        const fs::path second_exe = fx.root / "game" / "second-absent.exe";
        TestImage image = boundary_image();
        image.put(0x10F8, {0xCC});
        const auto image_bytes = image.file();
        write(second_exe, std::string(image_bytes.begin(), image_bytes.end()));
        const std::string first_sha = fx.exe_sha256, second_sha = sha256_file(second_exe);
        auto check = [&](const fs::path& dir, const fs::path& exe) {
            CheckOptions options;
            options.plugin_dir = dir;
            options.exe = exe;
            options.build_of = [=](std::string_view sha) -> const char* {
                return sha == first_sha ? "test-build" : sha == second_sha ? "second-build" : nullptr;
            };
            return check_plugin(options);
        };
        // lobby's bytes are in neither exe: only `absent` exempts it, and only on second-build.
        const fs::path dir = fx.plugin("absent", "builds = [\"test-build\", \"second-build\"]\n"
                                                 "[symbol.speed_object]\nrva = 0x1000\nmemory = \"code\"\n"
                                                 "bytes = \"48 8B 82 18 04 00 00 C3\"\n"
                                                 "[symbol.lobby]\nrva = 0x1000\nmemory = \"code\"\nbytes = \"FF FF FF FF FF\"\n"
                                                 "absent = [\"second-build\"]\n");
        const auto second = check(dir, second_exe);
        print_problems(second);
        CHECK((second.exit_code == kExitOk && second.absent == std::vector<std::string>{"lobby"}));
        CHECK(contains(format_report(second, Format::Text), "checked against second-absent.exe (second-build); absent on second-build: lobby; symbols.lock written"));
        CHECK(contains(report_json(second), "\"absent\": [\"lobby\"]"));
        const auto first = check(dir, fx.exe);
        CHECK((first.exit_code == kExitProblems && first.absent.empty() &&
              has_problem(first, 6, "in build test-build: symbol lobby (rva 0x1000): byte +0x0")));
        CHECK(contains(report_json(first), "\"absent\": []"));
    });

    co_yield "check --exe --dump-bytes writes the bytes of each symbol that verified, outside the plugin folder";
    anvil_test::guarded([&] {
        const uint8_t speed[] = {0x48, 0x8B, 0x82, 0x00, 0x04, 0x00, 0x00, 0xC3};  // +3 is `any`, zero in the digest
        const std::string text = "build = \"test-build\"\n"
                                 "[symbol.speed_object]\nrva = 0x1000\nsha256 = \"" + sha256_bytes(speed, sizeof speed) +
                                 "\"\nsize = 8\nany = [3]\nmemory = \"code\"\n"
                                 "[symbol.exported]\nexport = \"Exported_fn\"\nbytes = \"53 55 48 83 EC 20\"\n"
                                 "[symbol.tick_slot]\nrva = 0x2000\nmemory = \"read\"\npoints_to = 0x1000\n"
                                 "[symbol.wrong]\nrva = 0x1060\nbytes = \"FF FF FF FF FF\"\nmemory = \"code\"\n";
        const fs::path dir = fx.plugin("dump", text);
        std::string other_sha;  // an exe of another build Anvil knows, once set
        const auto dump = [&](const fs::path& file, const fs::path& exe) {
            CheckOptions options;
            options.plugin_dir = dir;
            options.exe = exe;
            options.dump_bytes = file;
            const std::string sha = fx.exe_sha256, other = other_sha;
            options.build_of = [sha, other](std::string_view actual) -> const char* {
                return actual == sha ? "test-build" : !other.empty() && actual == other ? "other-build" : nullptr;
            };
            return check_plugin(options);
        };
        const fs::path file = fx.root / "bytes" / "dump.toml";
        fs::create_directories(file.parent_path());
        const auto report = dump(file, fx.exe);
        print_problems(report);
        // The failing symbol is reported and left out; the slot has no bytes to write.
        CHECK((report.exit_code == kExitProblems && report.problems.size() == 1 && report.dumped == 2));
        const std::string written = read(file);
        CHECK(contains(written, "# The bytes of eu4.exe at the symbols of dump that verified"));
        CHECK(contains(written, "Do not commit it, publish it or ship it with a\n# plugin."));
        CHECK(contains(written, "# eu4.exe SHA-256 " + fx.exe_sha256 + ".\n"));
        CHECK(contains(written, "build = \"test-build\"\n"));
        CHECK(contains(written, "[symbol.speed_object]\nrva = 0x1000\nbytes = \"48 8B 82 ?? 04 00 00 C3\"\nmemory = \"code\"\n"));
        CHECK(contains(written, "[symbol.exported]\n# export Exported_fn\nrva = 0x1040\nbytes = \"53 55 48 83 EC 20\"\nmemory = \"code\"\n"));
        CHECK((!contains(written, "tick_slot") && !contains(written, "wrong")));
        CHECK(contains(format_report(report, Format::Text), "; bytes of 2 symbol(s) written to "));
        CHECK(contains(report_json(report), "\"dump_bytes\": {\"file\": "));
        // Pasted back as symbols.toml, the dump verifies on the same build.
        const auto back = fx.check(fx.plugin("dump-back", written), true);
        print_problems(back);
        CHECK((back.exit_code == kExitOk && back.symbols == 2));

        // Never inside the plugin folder, however the path is written.
        std::wstring upper = (dir / "sub" / ".." / "bytes.toml").wstring();
        for (wchar_t& ch : upper) ch = static_cast<wchar_t>(towupper(ch));
        for (const fs::path& inside : {dir / "bytes.toml", fs::path(upper)}) {
            const auto refused = dump(inside, fx.exe);
            CHECK((refused.exit_code == kExitCannotCheck && contains(refused.cannot_check, "is inside the plugin folder")));
            CHECK(!fs::exists(dir / "bytes.toml"));
        }
        // A file in a Git work tree is written with a warning.
        const fs::path repo = fx.root / "repo";
        fs::create_directories(repo / ".git");
        const auto in_git = dump(repo / "notes" / "dump.toml", fx.exe);
        CHECK((in_git.dumped == 2 && fs::exists(repo / "notes" / "dump.toml")));
        CHECK(std::any_of(in_git.warnings.begin(), in_git.warnings.end(),
                          [](const Problem& w) { return contains(w.message, "lies in the Git work tree"); }));
        // An exe of a build the file does not declare: nothing is written.
        const fs::path other_exe = fx.root / "game" / "dump-other.exe";
        TestImage image = boundary_image();
        image.put(0x10F4, {0xCC});
        const auto other_bytes = image.file();
        write(other_exe, std::string(other_bytes.begin(), other_bytes.end()));
        other_sha = sha256_file(other_exe);
        const fs::path skipped_file = fx.root / "bytes" / "skipped.toml";
        const auto skipped = dump(skipped_file, other_exe);
        CHECK((!fs::exists(skipped_file) && contains(skipped.dump_skipped, "does not declare the build")));
        CHECK(contains(format_report(skipped, Format::Text), "nothing written to --dump-bytes"));
        // An exe whose build Anvil does not know: that is the reason given.
        other_sha.clear();
        const auto unknown = dump(skipped_file, other_exe);
        CHECK((!fs::exists(skipped_file) &&
              contains(unknown.dump_skipped, "Anvil does not know the build of dump-other.exe")));

        // An earlier dump is replaced; the exe or any other file is not.
        const auto again = dump(file, fx.exe);
        CHECK((again.exit_code == kExitProblems && again.dumped == 2));
        const fs::path notes = fx.root / "bytes" / "notes.toml";
        write(notes, "my notes\n");
        for (const fs::path& kept : {fx.exe, notes}) {
            const auto refused = dump(kept, fx.exe);
            CHECK((refused.exit_code == kExitCannotCheck &&
                  contains(refused.cannot_check, "is not a file that check --dump-bytes wrote")));
        }
        CHECK((sha256_file(fx.exe) == fx.exe_sha256 && read(notes) == "my notes\n"));
        // A folder whose name starts with the plugin folder's is outside it.
        const fs::path sibling = fs::path(dir.wstring() + L"2") / "bytes.toml";
        const auto beside = dump(sibling, fx.exe);
        CHECK((beside.dumped == 2 && fs::exists(sibling)));
        // A link in the plugin folder is refused even when it points outside: the write would replace the link.
        const fs::path link = dir / "link.toml";
        std::error_code link_error;
        fs::create_symlink(file, link, link_error);
        if (link_error) {
            std::printf("  (no symbolic link here: %s; the link case is not run)\n", link_error.message().c_str());
        } else {
            const auto refused = dump(link, fx.exe);
            CHECK((refused.exit_code == kExitCannotCheck && contains(refused.cannot_check, "is inside the plugin folder")));
            CHECK((fs::is_symlink(link) && !fs::exists(dir / "link.toml.anvil-new")));
        }
        // A file that cannot be written (its folder is a file): exit 2 and no dump file.
        const auto failed = dump(file / "dump.toml", fx.exe);
        CHECK((failed.exit_code == kExitCannotCheck && contains(failed.cannot_check, "--dump-bytes: cannot write") &&
              failed.dump_file.empty()));
        // A plugin without symbols.toml: the text report says that nothing was written.
        CheckOptions plain;
        plain.plugin_dir = fx.plugin("dump-plain", "");
        plain.exe = fx.exe;
        plain.dump_bytes = fx.root / "bytes" / "plain.toml";
        const auto no_symbols = check_plugin(plain);
        CHECK((no_symbols.exit_code == kExitOk && !fs::exists(plain.dump_bytes)));
        CHECK(contains(format_report(no_symbols, Format::Text),
                       "nothing written to --dump-bytes: the plugin has no symbols.toml"));
    });

    co_yield "check --fill writes the digest form from bytes, and from eu4.exe for rva and size";
    anvil_test::guarded([&] {
        std::string error;
        const auto reader = FileImageReader::load(fx.exe, error);
        CHECK(reader.has_value());
        if (!reader) return;
        const FillGame game{&*reader, "test-build", "eu4.exe"};
        const auto digest = [](std::vector<uint8_t> bytes) { return sha256_bytes(bytes.data(), bytes.size()); };
        const std::string speed = digest({0x48, 0x8B, 0x00, 0x18, 0x04, 0x00, 0x00, 0xC3});  // +2 is `any`
        const std::string root = digest({0x48, 0x8B, 0x05, 0xF1, 0x1F, 0x00, 0x00, 0x8B, 0x98, 0xD0, 0x1D, 0x00, 0x00});

        // Every bytes becomes sha256, size and any; each value gets `is`; the rest stays.
        const FillResult good = fill_symbols(kGoodSymbols, "symbols.toml", &game);
        CHECK((good.changed && good.problems.empty()));
        CHECK(contains(good.text, "[symbol.speed_object]\nrva = 0x1000\nsha256 = \"" + speed + "\"\nsize = 8\nany = [2]\n"
                                  "memory = \"code\"\n"));
        CHECK(contains(good.text, "rva = 0x1010\nsha256 = \"" + root + "\"\nsize = 13\nmemory = \"code\"\n"
                                  "values.root        = { at = 3, rip_relative = 7, type = \"Root\", is = 0x3008 }\n"
                                  "values.date_offset = { at = 9, size = 4, is = 0x1DD0 }\n"));
        CHECK(contains(good.text, "export = \"Exported_fn\"\nsha256 = \"" + digest({0x53, 0x55, 0x48, 0x83, 0xEC, 0x20}) +
                                  "\"\nsize = 6\nsignature"));
        CHECK(contains(good.text, "values.frame = { at = 5, size = 1, is = 0x20 }"));
        CHECK((contains(good.text, "note = \"returns the */ speed object\"\n") && !contains(good.text, "bytes")));
        CHECK((good.notes.size() == 8 && good.notes[0].line == 5 && contains(good.notes[0].message, "symbol speed_object: bytes written as sha256, size and any")));
        // Without the game the bytes give the same file.
        CHECK(fill_symbols(kGoodSymbols, "symbols.toml", nullptr).text == good.text);
        // The written file verifies, and a second fill finds nothing to do.
        const fs::path dir = fx.plugin("fill-good", kGoodSymbols);
        CheckOptions options;
        options.plugin_dir = dir;
        options.exe = fx.exe;
        options.fill = true;
        const std::string sha = fx.exe_sha256;
        options.build_of = [sha](std::string_view actual) -> const char* { return actual == sha ? "test-build" : nullptr; };
        const CheckReport filled = check_plugin(options);
        print_problems(filled);
        CHECK((filled.exit_code == kExitOk && filled.lock == "written" && read(dir / "symbols.toml") == good.text));
        CHECK(std::any_of(filled.notes.begin(), filled.notes.end(), [](const Problem& n) { return contains(n.message, "bytes written as sha256"); }));
        const CheckReport again = check_plugin(options);
        CHECK((again.exit_code == kExitOk && read(dir / "symbols.toml") == good.text));
        CHECK(std::any_of(again.notes.begin(), again.notes.end(), [](const Problem& n) { return n.message == "--fill: nothing to fill"; }));

        // rva and size only: the sha256 of eu4.exe's bytes, before size; a value's `is` from them too. CRLF stays.
        const std::string sized = "build = \"test-build\"\r\n\r\n[symbol.s]  # site\r\nrva = 0x1010\r\nsize = 13  # mov, mov\r\n"
                                  "memory = \"code\"\r\nvalues.date_offset = { at = 9, size = 4 }\r\n";
        const FillResult from_game = fill_symbols(sized, "symbols.toml", &game);
        CHECK((from_game.problems.empty() && from_game.text == "build = \"test-build\"\r\n\r\n[symbol.s]  # site\r\nrva = 0x1010\r\n"
                                                              "sha256 = \"" + root + "\"\r\nsize = 13  # mov, mov\r\nmemory = \"code\"\r\n"
                                                              "values.date_offset = { at = 9, size = 4, is = 0x1DD0 }\r\n"));
        CHECK((from_game.notes.size() == 2 && from_game.notes[0].line == 5 &&
              from_game.notes[0].message == "symbol s: sha256 of 13 bytes at rva 0x1010 read from eu4.exe"));
        CHECK(parse_symbols_text(from_game.text).file.has_value());
        // Without the game it stays, with a note.
        const FillResult no_game = fill_symbols(sized, "symbols.toml", nullptr);
        CHECK((!no_game.changed && no_game.notes.size() == 1 && contains(no_game.notes[0].message, "size without sha256 stays")));

        // Bytes that differ from eu4.exe: nothing is written.
        const std::string wrong = std::string(kGoodSymbols) + "\n[symbol.wrong]\nrva = 0x1060\nbytes = \"E3 11\"\nmemory = \"code\"\n";
        const FillResult refused = fill_symbols(wrong, "symbols.toml", &game);
        CHECK((!refused.changed && refused.text == wrong && refused.notes.empty() && refused.problems.size() == 1 &&
              refused.problems[0].line == 45 &&
              refused.problems[0].message == "symbol wrong: bytes differ from eu4.exe at rva 0x1060 +0x1, so they stay as they are; fix the bytes or the rva"));
        const fs::path wrong_dir = fx.plugin("fill-wrong", wrong);
        options.plugin_dir = wrong_dir;
        const CheckReport wrong_report = check_plugin(options);
        CHECK((wrong_report.exit_code == kExitProblems && read(wrong_dir / "symbols.toml") == wrong));

        // Several builds: inline, header and dotted build tables, a multi-line bytes, an `is` only when every build gives it.
        const std::string builds =
            "builds = [\"test-build\", \"other-build\"]\n"
            "[symbol.a]\nmemory = \"code\"\nvalues.target = { at = 3, rip_relative = 7 }\nvalues.low = { at = 3, size = 1 }\n"
            "build.\"test-build\" = { rva = 0x1010, bytes = \"48 8B 05 F1 1F 00 00\" }\n"
            "build.\"other-build\" = { rva = 0x1020, bytes = \"48 8B 05 E1 1F 00 00\" }  # the same target\n"
            "[symbol.b]\nmemory = \"code\"\n"
            "[symbol.b.build.\"test-build\"]\nrva = 0x1000\nbytes = \"\"\"\n48 8B ?? 18\n04 00 00 C3\"\"\"  # two lines\n"
            "[symbol.b.build.\"other-build\"]\nrva = 0x1100\nsha256 = \"" + std::string(64, 'A') + "\"\nsize = 8\n"
            "[symbol.c]\nmemory = \"code\"\nsize = 6\nbuild.\"test-build\".rva = 0x1040\n"
            "build.\"other-build\".rva = 0x1040\nbuild.\"other-build\".sha256 = \"" + std::string(64, 'B') + "\"\n"
            "[symbol.d]\nmemory = \"code\"\nbuild.\"test-build\".bytes = \"53 55\"\nbuild.\"test-build\".rva = 0x1040\n"
            "absent = [\"other-build\"]\n";
        const FillResult several = fill_symbols(builds, "symbols.toml", &game);
        CHECK(several.problems.empty());
        CHECK(contains(several.text, "values.target = { at = 3, rip_relative = 7, is = 0x3008 }\nvalues.low = { at = 3, size = 1 }\n"));
        CHECK(contains(several.text, "build.\"test-build\" = { rva = 0x1010, sha256 = \"" +
                                         digest({0x48, 0x8B, 0x05, 0xF1, 0x1F, 0x00, 0x00}) + "\", size = 7 }\n"));
        CHECK(contains(several.text, "build.\"other-build\" = { rva = 0x1020, sha256 = \"" +
                                         digest({0x48, 0x8B, 0x05, 0xE1, 0x1F, 0x00, 0x00}) + "\", size = 7 }  # the same target\n"));
        CHECK(contains(several.text, "[symbol.b.build.\"test-build\"]\nrva = 0x1000\nsha256 = \"" + speed + "\"  # two lines\nsize = 8\nany = [2]\n["));
        CHECK(contains(several.text, "build.\"test-build\".rva = 0x1040\nbuild.\"test-build\".sha256 = \"" +
                                         digest({0x53, 0x55, 0x48, 0x83, 0xEC, 0x20}) + "\"\n"));
        CHECK(contains(several.text, "build.\"test-build\".sha256 = \"" + digest({0x53, 0x55}) + "\"\nbuild.\"test-build\".size = 2\n"));
        const auto parsed = parse_symbols_text(several.text);
        CHECK(parsed.file.has_value());
        if (!parsed.file) std::printf("  %s (line %u)\n%s\n", parsed.error.c_str(), parsed.line, several.text.c_str());
        // A size for every build cannot take one build's sha256.
        const std::string shared = "builds = [\"test-build\", \"other-build\"]\n[symbol.s]\nrva = 0x1000\nsize = 8\nmemory = \"code\"\n";
        const FillResult no_place = fill_symbols(shared, "symbols.toml", &game);
        CHECK((!no_place.changed && no_place.problems.size() == 1 && no_place.problems[0].line == 4 &&
              contains(no_place.problems[0].message, "symbol s (build test-build): size is given for every build")));
        // An exe of a build the file does not declare is not read.
        const FillGame other{&*reader, "other-build", "eu4.exe"};
        const FillResult undeclared = fill_symbols(sized, "symbols.toml", &other);
        CHECK((!undeclared.changed && contains(undeclared.notes[0].message, "declares no build other-build")));
        // A file that does not parse is left to the check.
        CHECK(!fill_symbols("build = [", "symbols.toml", &game).changed);
    });

    co_yield "check --exe: a fixed byte of an address the loader relocates is a problem; the dump writes ??";
    anvil_test::guarded([&] {
        // Two pointers in .rdata that the relocation table names: in memory
        // they hold the load address, which differs from the file at every start.
        TestImage image = boundary_image();
        image.put_value<uint64_t>(0x2008, TestImage::kPreferredBase + 0x1040);
        image.relocate({0x2000, 0x2008});
        const fs::path exe = fx.root / "reloc" / "eu4.exe";
        const auto bytes = image.file();
        write(exe, std::string(bytes.begin(), bytes.end()));
        const std::string sha = sha256_file(exe);
        const auto check = [&](const std::string& text, const fs::path& dump) {
            CheckOptions options;
            options.plugin_dir = fx.plugin("reloc-plugin", text);
            options.exe = exe;
            options.dump_bytes = dump;
            options.build_of = [sha](std::string_view actual) -> const char* { return actual == sha ? "test-build" : nullptr; };
            return check_plugin(options);
        };
        // +0 to +7 are `??`; +8 is the first fixed byte of the second pointer.
        // The dump, for a copy to write symbols from, has ?? at every relocated byte.
        const fs::path dump = fx.root / "bytes" / "reloc.toml";
        fs::create_directories(dump.parent_path());
        const auto fixed = check(symbol("table", "rva = 0x2000\nbytes = \"?? ?? ?? ?? ?? ?? ?? ?? 40 10 00 40 01 00 00 00 00 00\"\n"
                                                 "memory = \"read\"\n"),
                                 dump);
        CHECK((fixed.exit_code == kExitProblems && fixed.problems.size() == 1 &&
              has_problem(fixed, 3, "symbol table (rva 0x2000): byte +0x8 is part of an address the game's loader "
                                    "relocates (rva 0x2008") &&
              has_problem(fixed, 3, "write ?? for those bytes, or list them in any")));
        CHECK((fixed.dumped == 1 &&
              contains(read(dump), "[symbol.table]\nrva = 0x2000\nbytes = \"?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? 00 00\"\n")));
        // A digest is of the bytes in the file: the same problem.
        const uint8_t pointer[] = {0x00, 0x10, 0x00, 0x40, 0x01, 0x00, 0x00, 0x00};
        const auto digest = check(symbol("slot", "rva = 0x2000\nsha256 = \"" + sha256_bytes(pointer, sizeof pointer) +
                                                     "\"\nsize = 8\nmemory = \"read\"\n"), {});
        CHECK((digest.exit_code == kExitProblems && has_problem(digest, 3, "byte +0x0 is part of an address")));
        // Relocated bytes written as ?? (or in `any`) and fixed bytes beside them are fine.
        const auto masked = check(symbol("table", "rva = 0x2008\nbytes = \"?? ?? ?? ?? ?? ?? ?? ?? 00 00\"\nmemory = \"read\"\n"), {});
        print_problems(masked);
        CHECK(masked.exit_code == kExitOk);
    });

    co_yield "load-test: what it cannot test, plugins that do not load, the formats";
    anvil_test::guarded([&] {
        const auto test = [](const fs::path& dir, const std::string& build = {}) {
            LoadTestOptions options;
            options.plugin_dir = dir;
            options.build = build;
            return load_test(options);
        };
        const LoadTestReport missing = test(fx.root / "no-such-plugin");
        CHECK((missing.exit_code == kExitCannotCheck && contains(missing.cannot_test, "no plugin.toml in ")));
        CHECK(contains(format_load_test(missing, Format::Text), "anvil load-test: cannot test: no plugin.toml in "));
        CHECK(contains(format_load_test(missing, Format::Json), "\"result\": \"cannot-test\""));
        // The entry DLL is missing: the start skips the plugin at discovery.
        const fs::path no_dll = fx.plugin("lt-no-dll", "");
        const LoadTestReport skipped = test(no_dll);
        CHECK((skipped.exit_code == kExitProblems && skipped.plugins.size() == 1 && skipped.plugins[0].outcome == "skipped" &&
              !skipped.plugins[0].reason.empty() && skipped.image == "a synthetic image for eu4-1.37.5-steam-win64"));
        CHECK(contains(format_load_test(skipped, Format::Text), "lt-no-dll: skipped - "));
        CHECK(contains(format_load_test(skipped, Format::Text), "0 of 1 plugin(s) loaded: problems"));
        CHECK(contains(format_load_test(skipped, Format::Json), "\"outcome\": \"skipped\""));
        CHECK(contains(format_load_test(skipped, Format::Github), "::error title=anvil load-test::lt-no-dll: skipped - "));
        // A file that is no DLL: the plugin fails to load.
        const fs::path bad = fx.plugin("lt-bad", "");
        write(bad / "lt-bad.dll", "not a DLL");
        const LoadTestReport failed = test(bad);
        CHECK((failed.exit_code == kExitProblems && failed.plugins.size() == 1 && failed.plugins[0].outcome == "failed"));
        // Starts of one process, also within one tick of the clock: each in a folder of its own.
        const auto folder_of = [](const LoadTestReport& r) {
            for (const std::string& note : r.notes) {
                if (note.starts_with("the start's folder: ")) return note;
            }
            return std::string();
        };
        CHECK((!folder_of(skipped).empty() && folder_of(skipped) != folder_of(failed)));
        CHECK(test(no_dll, "eu4-0.0.0-steam-win64").cannot_test == "--build: Anvil does not know the build eu4-0.0.0-steam-win64");
        // The copy's symbols.toml for a synthetic image: every symbol in its
        // place, an export in the export table, an absent symbol still absent,
        // and the addresses without a constant in one cell per value name.
        const std::string zeros(64, '0');
        const LoadTestReport laid_out = test(fx.plugin(
            "lt-layout", "builds = [\"test-build\", \"other-build\"]\n"
                         "\n[symbol.first]\nrva = 0x1000\nsha256 = \"" + zeros + "\"\nsize = 8\nmemory = \"code\"\n"
                         "values.root = { at = 3, rip_relative = 7 }\n"
                         "\n[symbol.exported]\nexport = \"Exported_fn\"\nbytes = \"53 55\"\nmemory = \"code\"\n"
                         "\n[symbol.gone]\nabsent = [\"test-build\"]\nrva = 0x1100\nbytes = \"90 90\"\nmemory = \"code\"\n"
                         "\n[symbol.second]\nrva = 0x1010\nsha256 = \"" + zeros + "\"\nsize = 7\nmemory = \"code\"\n"
                         "values.root = { at = 3, rip_relative = 7 }\n"));
        CHECK((laid_out.exit_code == kExitProblems && laid_out.image == "a synthetic image for test-build" &&
              !laid_out.notes.empty() && contains(laid_out.notes.back(), "the start's folder: ")));
        const std::string folder = laid_out.notes.back().substr(std::string("the start's folder: ").size());
        const std::string copy =
            read(fs::path(std::u8string(folder.begin(), folder.end())) / "anvil" / "plugins" / "lt-layout" / "symbols.toml");
        CHECK(contains(copy, "builds = [\"test-build\", \"anvil-load-test-other\"]\n"));
        CHECK(contains(copy, "[symbol.exported]\nexport = \"Exported_fn\"\nsha256 = \""));
        CHECK(contains(copy, "[symbol.gone]\nabsent = [\"test-build\"]\nrva = 0x1100\n"));
        const auto parsed = parse_symbols_text(copy);
        CHECK((parsed.file && parsed.file->symbols.size() == 4 && parsed.file->symbols[0].name == "first" &&
              parsed.file->symbols[1].name == "exported" && parsed.file->symbols[2].name == "gone" &&
              parsed.file->symbols[3].name == "second" && parsed.file->symbols[0].sha256 != zeros));
        CHECK(contains(laid_out.notes.front(), "lt-layout symbol gone is absent in test-build"));
        // What a synthetic image cannot lay out.
        const LoadTestReport shared = test(fx.plugin("lt-page", symbol("a", "rva = 0x1000\nbytes = \"90\"\nmemory = \"code\"\n") +
                                                                "\n[symbol.b]\nrva = 0x1010\nmemory = \"read\"\ntype = \"int\"\n"));
        CHECK((shared.exit_code == kExitCannotCheck && contains(shared.cannot_test, "(read) shares a page with lt-page symbol a (code)")));
    });

    co_yield "gen with several builds: a value is a constant only when every build has it";
    anvil_test::guarded([] {
        const auto file = parse_symbols_text("builds = [\"a\", \"b\"]\n[symbol.s]\nmemory = \"code\"\n"
                                             "values.same = { at = 0, size = 1 }\nvalues.differs = { at = 3, size = 4 }\n"
                                             "values.target = { at = 3, rip_relative = 7 }\n"
                                             "build.\"a\" = { rva = 0x1000, bytes = \"48 8B 05 10 00 00 00\" }\n"
                                             "build.\"b\" = { rva = 0x1010, bytes = \"48 8B 05 00 00 00 00\" }\n");
        CHECK(file.file.has_value());
        const GeneratedHeaders h = generate_headers(*file.file, "symbols.toml", true, true, true);
        CHECK(h.error.empty());
        CHECK(contains(h.c, "(builds a, b). Do not edit."));
        CHECK(contains(h.c, "/* site, rva 0x1000 in a, 0x1010 in b */"));
        CHECK(contains(h.c, "#define SYMVAL_S_SAME UINT64_C(0x48)"));
        CHECK(contains(h.c, "/* SYMVAL_S_DIFFERS: differs between the game builds"));
        // 0x1000 + 7 + 0x10 and 0x1010 + 7 + 0: the same RVA in both.
        CHECK(contains(h.c, "#define SYMVAL_S_TARGET UINT64_C(0x1017)"));
        CHECK(contains(h.cpp, "static constexpr ::std::uint64_t same = 0x48;"));
        CHECK((contains(h.cpp, "// differs: differs between the game builds") && !contains(h.cpp, "differs = ")));
        CHECK(contains(h.rust, "// S_DIFFERS: differs between the game builds"));
    });

    co_yield "gen: an absent symbol says where it is missing; values come from the builds it is in";
    anvil_test::guarded([] {
        const auto file = parse_symbols_text("builds = [\"a\", \"b\", \"c\"]\n[symbol.lobby]\nmemory = \"code\"\n"
                                             "signature = \"void (void* lobby)\"\nbytes = \"48 8B\"\n"
                                             "values.op = { at = 0, size = 1 }\nabsent = [\"b\"]\n"
                                             "build.\"a\" = { rva = 0x1000 }\nbuild.\"c\" = { rva = 0x1010 }\n");
        CHECK(file.file.has_value());
        if (!file.file) return;
        const GeneratedHeaders h = generate_headers(*file.file, "symbols.toml", true, true, true);
        CHECK(h.error.empty());
        CHECK(contains(h.c, "/* function, rva 0x1000 in a, 0x1010 in c; absent in b: check that it is present before using it */"));
        CHECK(contains(h.c, "#define SYMVAL_LOBBY_OP UINT64_C(0x48)"));
        CHECK(contains(h.cpp, "// function, rva 0x1000 in a, 0x1010 in c; absent in b"));
        CHECK(contains(h.cpp, "static constexpr ::std::uint64_t op = 0x48;"));
    });

    co_yield "instruction boundaries: whole instructions, no JRCXZ/JECXZ/LOOP* in the stolen bytes";
    anvil_test::guarded([&] {
        auto check_one = [&](const std::string& body) {
            return fx.check(fx.plugin("boundaries", symbol("s", body)), true);
        };
        auto problem = [&](const std::string& body, const std::string& part) {
            const auto report = check_one(body);
            return report.exit_code == kExitProblems && has_problem(report, 3, part);
        };
        CHECK(problem("rva = 0x1060\nbytes = \"E3 10 48 89 C8 C3\"\nmemory = \"code\"\n",
                      "jrcxz at +0x0 (rva 0x1060) lies in the first 5 bytes"));
        CHECK(problem("rva = 0x1068\nbytes = \"48 89 C8 E2 FB C3\"\nmemory = \"code\"\n", "loop at +0x3 (rva 0x106B)"));
        CHECK(problem("rva = 0x1090\nbytes = \"67 E3 10 90 90 90\"\nmemory = \"code\"\n", "jecxz at +0x0"));
        CHECK(problem("rva = 0x1000\nbytes = \"48 8B 82 18 04 00\"\nmemory = \"code\"\nsignature = \"void ()\"\n",
                      "the 7-byte instruction at +0x0 (rva 0x1000) ends past the declared 6 bytes; declare whole "
                      "instructions (7 bytes)"));
        CHECK(problem("rva = 0x1080\nbytes = \"06 06 06 06 06\"\nmemory = \"code\"\n",
                      "no valid x86-64 instruction at +0x0 (rva 0x1080)"));
        // Not subject to the rule: fewer than 5 bytes (byte patches), data in code.
        CHECK(check_one("rva = 0x1060\nbytes = \"E3 10 48 89\"\nmemory = \"code\"\n").exit_code == kExitOk);
        CHECK(check_one("rva = 0x1080\nbytes = \"06 06 06 06 06\"\nmemory = \"code\"\ntype = \"Table\"\n").exit_code == kExitOk);
        // A LOOP after the stolen bytes is fine; "??" bytes decode as the image's.
        CHECK(check_one("rva = 0x1070\nbytes = \"48 83 EC 28 90 E2 F0 C3\"\nmemory = \"code\"\n").exit_code == kExitOk);
        CHECK(check_one("rva = 0x1000\nbytes = \"48 8B ?? ?? ?? ?? ?? C3\"\nmemory = \"code\"\n").exit_code == kExitOk);
        // A short branch that is not the last stolen instruction (anvil#535); as the last one it is fine.
        CHECK(problem("rva = 0x10A0\nbytes = \"74 01 90 90 90 90 C3\"\nmemory = \"code\"\n",
                      "the short branch at +0x0 (rva 0x10A0) is not the last of the instructions in the first 5 bytes"));
        CHECK(check_one("rva = 0x10B0\nbytes = \"90 90 90 74 01 90 C3\"\nmemory = \"code\"\n").exit_code == kExitOk);
        // The loader's other rule for the stolen bytes, which this check did not have: a short
        // branch back into them (a loop head).
        CHECK(problem("rva = 0x10C0\nbytes = \"FF C9 90 75 FB C3\"\nmemory = \"code\"\n",
                      "the short branch at +0x3 (rva 0x10C3) goes to +0x0, inside the instructions in the first 5 bytes"));
        // The stolen bytes need a fixed byte, even when a later one is fixed (anvil#536).
        CHECK(problem("rva = 0x1000\nbytes = \"?? ?? ?? ?? ?? ?? ?? C3\"\nmemory = \"code\"\n",
                      "the 7 bytes a hook overwrites are all \"??\"; at least one of them must be a fixed byte"));
        // A block's resume target must be code.
        const auto resume = fx.check(fx.plugin("resume", symbol("block", "rva = 0x1000\nbytes = \"48 8B 82 18 04 00 00\"\n"
                                                                          "memory = \"code\"\nresume = \"slot\"\n"
                                                                          "[symbol.slot]\nrva = 0x2000\nmemory = \"read\"\n"
                                                                          "points_to = 0x1000\n")),
                                     true);
        CHECK(has_problem(resume, 3, "resume names slot, which is not in code (section .rdata)"));
    });

    co_yield "output formats";
    anvil_test::guarded([] {
        CheckReport report;
        report.exit_code = kExitProblems;
        report.plugin = "p";
        report.has_symbols = true;
        report.build = "b";
        report.symbols = 2;
        report.problems = {{"dir,1/symbols.toml", 7, "bad \"x\" 100%\nnext"}, {"dir/plugin.toml", 0, "whole file"}};
        const std::string github = format_report(report, Format::Github);
        CHECK(contains(github, "::error file=dir%2C1/symbols.toml,line=7,title=anvil check::bad \"x\" 100%25%0Anext\n"));
        CHECK(contains(github, "::error file=dir/plugin.toml,title=anvil check::whole file\n"));
        const std::string text = format_report(report, Format::Text);
        CHECK(contains(text, "dir,1/symbols.toml:7: error: bad \"x\" 100%\nnext\n"));
        CHECK(contains(text, "dir/plugin.toml: error: whole file\n"));
        CHECK(contains(text, "p: 2 symbol(s) for b: 2 problem(s)\n"));
        const std::string json = format_report(report, Format::Json);
        CHECK(contains(json, "\"result\": \"problems\""));
        CHECK(contains(json, "{\"file\": \"dir,1/symbols.toml\", \"line\": 7, \"message\": \"bad \\\"x\\\" 100%\\nnext\"}"));
        CHECK((contains(json, "\"plugin\": \"p\"") && contains(json, "\"exit_code\": 1")));

        CheckReport cannot;
        cannot.exit_code = kExitCannotCheck;
        cannot.cannot_check = "no plugin.toml in x";
        CHECK(contains(format_report(cannot, Format::Json), "\"result\": \"cannot-check\""));
        CHECK(contains(format_report(cannot, Format::Json), "\"plugin\": null"));
        CHECK(format_report(cannot, Format::Github) == "::error title=anvil check::no plugin.toml in x\n");
        CHECK((parse_format("github") == Format::Github && !parse_format("xml")));
    });

    co_yield "check: a built folder's DLL carries the fingerprint of its symbols.toml (design §5.2)";
    anvil_test::guarded([&] {
        const fs::path built = plugins / "hello-c";
        if (plugins.empty() || !fs::exists(built / "hello_c.dll")) {
            std::printf("  no built hello-c in the plugins folder; skipped\n");
            return;
        }
        const fs::path copy = fx.root / "dll-check" / "hello-c";
        std::error_code ec;
        fs::remove_all(copy.parent_path(), ec);
        fs::create_directories(copy);
        for (const char* name : {"plugin.toml", "symbols.toml", "hello_c.dll"}) fs::copy_file(built / name, copy / name);
        // As built: no problem with the DLL (the missing symbols.lock is one of its own).
        const Run fits = run_anvil(anvil, "check " + quoted(copy));
        CHECK((!contains(fits.out, "hello_c.dll") && contains(fits.out, "symbols.lock")));
        // symbols.toml with its two symbols swapped: the DLL's ids point at the other one.
        const std::string text = read(copy / "symbols.toml");
        const size_t speed = text.find("[symbol.speed_object]");
        const size_t idle = text.find("[symbol.idle_exit]");
        CHECK((speed != std::string::npos && idle != std::string::npos && speed < idle));
        write(copy / "symbols.toml", text.substr(0, speed) + text.substr(idle) + "\n" + text.substr(speed, idle - speed));
        const Run stale = run_anvil(anvil, "check " + quoted(copy) + " --format github");
        CHECK(stale.exit_code == 1);
        CHECK(contains(stale.out, "hello_c.dll,title=anvil check::Anvil refuses the DLL: its DLL was built from "
                                  "another symbols.toml (the DLL's list: 2 symbol(s), anvil-symbols-1:2:"));
        // A DLL without the export (an SDK before 1.29): a note, as it loads.
        wchar_t kernel32[MAX_PATH] = {};
        GetSystemDirectoryW(kernel32, MAX_PATH);
        fs::copy_file(fs::path(kernel32) / L"kernel32.dll", copy / "hello_c.dll", fs::copy_options::overwrite_existing);
        const Run old = run_anvil(anvil, "check " + quoted(copy));
        CHECK(contains(old.out, "the DLL has no symbols fingerprint (built with an Anvil SDK before 1.29"));
        CHECK(!contains(old.out, "Anvil refuses the DLL"));
    });

    co_yield "anvil.exe exit codes and arguments";
    anvil_test::guarded([&] {
        CHECK(run_anvil(anvil, "--version").exit_code == 0);
        CHECK(contains(run_anvil(anvil, "--help").out, "check <plugin-dir> [--exe <eu4.exe> [--dump-bytes <file>]] [--format text|json|github]"));
        CHECK(run_anvil(anvil, "").exit_code == 2);
        CHECK(run_anvil(anvil, "frobnicate").exit_code == 2);

        const fs::path plain = fx.plugin("exe-plain", "");
        const Run ok = run_anvil(anvil, "check " + quoted(plain) + " --format=json");
        CHECK((ok.exit_code == 0 && contains(ok.out, "\"result\": \"ok\"")));
        const fs::path good = fx.plugin("exe-good", kGoodSymbols);
        const Run no_lock = run_anvil(anvil, "check " + quoted(good) + " --format github");
        CHECK((no_lock.exit_code == 1 && contains(no_lock.out, "::error file=") && contains(no_lock.out, "symbols.lock is missing")));
        // anvil.exe knows only real game builds: the synthetic exe is unknown, but every symbol verifies.
        const Run unknown = run_anvil(anvil, "check " + quoted(good) + " --exe " + quoted(fx.exe));
        CHECK((unknown.exit_code == 1 && contains(unknown.out, "is not a game build this Anvil knows")));
        CHECK(contains(unknown.out, "1 problem(s)"));
        CHECK(run_anvil(anvil, "check " + quoted(fx.root / "missing")).exit_code == 2);
        CHECK(run_anvil(anvil, "check " + quoted(good) + " --format xml").exit_code == 2);
        CHECK(run_anvil(anvil, "check " + quoted(good) + " --exe").exit_code == 2);
        CHECK(run_anvil(anvil, "check " + quoted(good) + " --game " + quoted(fx.root)).exit_code == 2);
        // --fill: not with --game; with an exe anvil.exe does not know, only bytes are rewritten.
        CHECK(run_anvil(anvil, "check --game " + quoted(fx.root) + " --fill").exit_code == 2);
        const fs::path to_fill = fx.plugin("cli-fill", kGoodSymbols);
        const Run fill = run_anvil(anvil, "check " + quoted(to_fill) + " --fill --exe " + quoted(fx.exe));
        CHECK((fill.exit_code == 1 && contains(fill.out, "note: --fill: Anvil does not know the build of eu4.exe") &&
              contains(fill.out, "symbols.toml:5: note: symbol speed_object: bytes written as sha256, size and any")));
        CHECK(read(to_fill / "symbols.toml") == fill_symbols(kGoodSymbols, "symbols.toml", nullptr).text);
        // --dump-bytes goes with --exe, not with --game, and never into the plugin folder.
        CHECK(run_anvil(anvil, "check " + quoted(good) + " --dump-bytes " + quoted(fx.root / "d.toml")).exit_code == 2);
        CHECK(run_anvil(anvil, "check --game " + quoted(fx.root) + " --dump-bytes " + quoted(fx.root / "d.toml")).exit_code == 2);
        CHECK(run_anvil(anvil, "check " + quoted(good) + " --exe " + quoted(fx.exe) + " --dump-bytes").exit_code == 2);
        const Run inside = run_anvil(anvil, "check " + quoted(good) + " --exe " + quoted(fx.exe) + " --dump-bytes=" + quoted(good / "d.toml") + " --format json");
        CHECK((inside.exit_code == 2 && contains(inside.out, "is inside the plugin folder") && !fs::exists(good / "d.toml")));
        const Run dumped = run_anvil(anvil, "check " + quoted(good) + " --exe " + quoted(fx.exe) + " --dump-bytes " + quoted(fx.root / "d.toml"));
        // anvil.exe does not know the synthetic exe's build, so it says why it writes nothing.
        CHECK((dumped.exit_code == 1 && contains(dumped.out, "nothing written to --dump-bytes") && !fs::exists(fx.root / "d.toml")));
        CHECK(run_anvil(anvil, "check").exit_code == 2);

        const fs::path out = fx.root / "gen-out";
        const Run gen = run_anvil(anvil, "gen " + quoted(good / "symbols.toml") + " " + quoted(out));
        CHECK((gen.exit_code == 0 && fs::exists(out / "symbols.gen.h") && fs::exists(out / "symbols.gen.hpp")));
        CHECK(contains(gen.out, "symbols.gen.h: written"));
        CHECK(contains(run_anvil(anvil, "gen " + quoted(good / "symbols.toml") + " " + quoted(out)).out, "symbols.gen.hpp: unchanged"));
        const fs::path c_only = fx.root / "gen-c";
        CHECK(run_anvil(anvil, "gen --lang c " + quoted(good / "symbols.toml") + " " + quoted(c_only)).exit_code == 0);
        CHECK((fs::exists(c_only / "symbols.gen.h") && !fs::exists(c_only / "symbols.gen.hpp")));
        const fs::path rust_only = fx.root / "gen-rust";
        const Run rust = run_anvil(anvil, "gen --lang rust " + quoted(good / "symbols.toml") + " " + quoted(rust_only));
        CHECK((rust.exit_code == 0 && contains(rust.out, "symbols.gen.rs: written")));
        CHECK((fs::exists(rust_only / "symbols.gen.rs") && !fs::exists(rust_only / "symbols.gen.h") &&
              !fs::exists(rust_only / "symbols.gen.hpp")));
        CHECK(!fs::exists(out / "symbols.gen.rs"));  // without --lang: C and C++ only
        CHECK(contains(run_anvil(anvil, "gen --lang rust " + quoted(good / "symbols.toml") + " " + quoted(rust_only)).out,
                       "symbols.gen.rs: unchanged"));
        // --lang rust-sdk: the same file name, now with sym::typed.
        const Run sdk = run_anvil(anvil, "gen --lang rust-sdk " + quoted(good / "symbols.toml") + " " + quoted(rust_only));
        CHECK((sdk.exit_code == 0 && contains(sdk.out, "symbols.gen.rs: written")));
        CHECK((contains(read(rust_only / "symbols.gen.rs"), "pub mod typed {") && !fs::exists(rust_only / "symbols.gen.h")));
        CHECK(run_anvil(anvil, "gen --lang go " + quoted(good / "symbols.toml") + " " + quoted(out)).exit_code == 2);
        // --lang more than once: each adds its language.
        const fs::path c_cpp = fx.root / "gen-both";
        CHECK(run_anvil(anvil, "gen --lang c --lang cpp " + quoted(good / "symbols.toml") + " " + quoted(c_cpp)).exit_code == 0);
        CHECK((fs::exists(c_cpp / "symbols.gen.h") && fs::exists(c_cpp / "symbols.gen.hpp") && !fs::exists(c_cpp / "symbols.gen.rs")));
        const fs::path c_rust = fx.root / "gen-c-rust";
        CHECK(run_anvil(anvil, "gen --lang rust --lang=c " + quoted(good / "symbols.toml") + " " + quoted(c_rust)).exit_code == 0);
        CHECK((fs::exists(c_rust / "symbols.gen.h") && fs::exists(c_rust / "symbols.gen.rs") && !fs::exists(c_rust / "symbols.gen.hpp")));
        write(fx.root / "warn" / "symbols.toml",
              "build = \"b\"\n[symbol.f]\nexport = \"F\"\nsignature = \"Root ()\"\n");
        const Run warned =
            run_anvil(anvil, "gen --lang rust " + quoted(fx.root / "warn" / "symbols.toml") + " " + quoted(fx.root / "warn"));
        CHECK((warned.exit_code == 0 && contains(warned.out, "symbols.toml:2: warning: symbol f: result (Root)")));
        CHECK(run_anvil(anvil, "gen " + quoted(fx.root / "none.toml") + " " + quoted(out)).exit_code == 2);
        CHECK(run_anvil(anvil, "gen " + quoted(good / "symbols.toml")).exit_code == 2);
        write(fx.root / "kw" / "symbols.toml", symbol("new", "rva = 0x10\nbytes = \"48\"\nmemory = \"code\"\n"));
        const Run keyword = run_anvil(anvil, "gen " + quoted(fx.root / "kw" / "symbols.toml") + " " + quoted(fx.root / "kw"));
        CHECK((keyword.exit_code == 1 && contains(keyword.out, "symbols.toml:3: error: symbol new: 'new' is a C++ keyword")));
        write(fx.root / "bad" / "symbols.toml", "build = \"b\"\nbogus = 1\n");
        const Run bad = run_anvil(anvil, "gen " + quoted(fx.root / "bad" / "symbols.toml") + " " + quoted(fx.root / "bad"));
        CHECK((bad.exit_code == 1 && contains(bad.out, "symbols.toml:2: error: unknown key 'bogus'")));

        // settings.toml, by name or by its [setting.<name>] tables, with symbols.toml in one call.
        const std::string options = "[setting.mode]\ntype = \"enum\"\nvalues = [{ name = \"off\" }]\ndefault = \"off\"\n"
                                    "label = \"Mode\"\n";
        write(fx.root / "set" / "settings.toml", options);
        write(fx.root / "set" / "options.toml", "# options\n" + options);
        const fs::path set_out = fx.root / "gen-set";
        const Run both = run_anvil(anvil, "gen " + quoted(good / "symbols.toml") + " " + quoted(fx.root / "set" / "settings.toml") +
                                              " " + quoted(set_out));
        CHECK((both.exit_code == 0 && contains(both.out, "settings.gen.hpp: written") && fs::exists(set_out / "symbols.gen.h")));
        CHECK(contains(read(set_out / "settings.gen.h"), "CFG_MODE_OFF = 0,"));
        const fs::path rust_set = fx.root / "gen-set-rust";
        CHECK(run_anvil(anvil, "gen --lang rust " + quoted(good / "symbols.toml") + " " + quoted(fx.root / "set" / "settings.toml") +
                                   " " + quoted(rust_set))
                  .exit_code == 0);
        CHECK((contains(read(rust_set / "settings.gen.rs"), "pub const MODE_OFF: i64 = 0;") &&
              fs::exists(rust_set / "symbols.gen.rs") && !fs::exists(rust_set / "settings.gen.h")));
        CHECK(!contains(read(rust_set / "settings.gen.rs"), "pub mod typed"));
        const Run sdk_set = run_anvil(anvil, "gen --lang rust-sdk " + quoted(good / "symbols.toml") + " " +
                                                 quoted(fx.root / "set" / "settings.toml") + " " + quoted(rust_set));
        CHECK((sdk_set.exit_code == 0 && contains(sdk_set.out, "settings.gen.rs: written")));
        CHECK(contains(read(rust_set / "settings.gen.rs"), "pub const MODE: ::anvil::Setting<i64> = ::anvil::Setting::new(super::MODE);"));
        const fs::path by_content = fx.root / "gen-options";
        CHECK(run_anvil(anvil, "gen --lang cpp " + quoted(fx.root / "set" / "options.toml") + " " + quoted(by_content)).exit_code == 0);
        CHECK((fs::exists(by_content / "settings.gen.hpp") && !fs::exists(by_content / "settings.gen.h")));
        CHECK(run_anvil(anvil, "gen " + quoted(fx.root / "set" / "settings.toml") + " " + quoted(fx.root / "set" / "options.toml") +
                                   " " + quoted(set_out))
                  .exit_code == 2);
        write(fx.root / "set-bad" / "settings.toml", "[setting.x]\ntype = \"int\"\ndefault = 1\nlabel = \"X\"\nmin = 2\n");
        const Run set_bad = run_anvil(anvil, "gen " + quoted(fx.root / "set-bad" / "settings.toml") + " " + quoted(fx.root / "set-bad"));
        CHECK((set_bad.exit_code == 1 && contains(set_bad.out, "settings.toml:3: error: setting x: default: 1 is below the minimum 2")));
        CHECK(!fs::exists(fx.root / "set-bad" / "settings.gen.h"));
    });
    co_return 0;
}

ANVIL_SEQUENCE(main_steps, main_sequence(anvil_test::argc(), anvil_test::argv()),
    "symbols.toml errors carry their line",
    "plugin.toml errors carry their line",
    "gen writes the symbols fingerprint of names, kinds and constants (design §5.2)",
    "gen --split writes a header per symbol that another symbol does not change (design §16)",
    "gen writes ids, function types, values and typed data",
    "gen refuses names the headers cannot hold",
    "gen rust: ids, function types, values and warnings",
    "gen rust-sdk: the --lang rust file with every symbol typed by its kind, a function by its type",
    "check without symbols, and the files it needs",
    "check warns about syntax only TOML 1.1 has (#821)",
    "check lists modules and warns about an anvil range older than modules (ADR 0011)",
    "check settings.toml: module, retired, the warnings of ADR 0013",
    "check settings.toml: the schema at its line, and the loader's reason",
    "check reports the names gen refuses, at their line",
    "gen writes settings headers and refuses names they cannot hold",
    "gen rust: settings ids, enum options and key flags",
    "check --exe verifies, writes symbols.lock, and check without it reads the lock",
    "check --exe reports the build and every failing symbol at its line",
    "check --exe with several builds keeps one check per build in symbols.lock",
    "check --exe: a symbol absent on the exe's build is listed, not verified",
    "check --exe --dump-bytes writes the bytes of each symbol that verified, outside the plugin folder",
    "check --fill writes the digest form from bytes, and from eu4.exe for rva and size",
    "check --exe: a fixed byte of an address the loader relocates is a problem; the dump writes ??",
    "load-test: what it cannot test, plugins that do not load, the formats",
    "gen with several builds: a value is a constant only when every build has it",
    "gen: an absent symbol says where it is missing; values come from the builds it is in",
    "instruction boundaries: whole instructions, no JRCXZ/JECXZ/LOOP* in the stolen bytes",
    "output formats",
    "check: a built folder's DLL carries the fingerprint of its symbols.toml (design §5.2)",
    "anvil.exe exit codes and arguments");
TEST_CASE("symbols.toml errors carry their line", "[test_cli]") { main_steps.step("symbols.toml errors carry their line"); }
TEST_CASE("plugin.toml errors carry their line", "[test_cli]") { main_steps.step("plugin.toml errors carry their line"); }
TEST_CASE("gen writes the symbols fingerprint of names, kinds and constants (design §5.2)", "[test_cli]") { main_steps.step("gen writes the symbols fingerprint of names, kinds and constants (design §5.2)"); }
TEST_CASE("gen --split writes a header per symbol that another symbol does not change (design §16)", "[test_cli]") { main_steps.step("gen --split writes a header per symbol that another symbol does not change (design §16)"); }
TEST_CASE("gen writes ids, function types, values and typed data", "[test_cli]") { main_steps.step("gen writes ids, function types, values and typed data"); }
TEST_CASE("gen refuses names the headers cannot hold", "[test_cli]") { main_steps.step("gen refuses names the headers cannot hold"); }
TEST_CASE("gen rust: ids, function types, values and warnings", "[test_cli]") { main_steps.step("gen rust: ids, function types, values and warnings"); }
TEST_CASE("gen rust-sdk: the --lang rust file with every symbol typed by its kind, a function by its type", "[test_cli]") { main_steps.step("gen rust-sdk: the --lang rust file with every symbol typed by its kind, a function by its type"); }
TEST_CASE("check without symbols, and the files it needs", "[test_cli]") { main_steps.step("check without symbols, and the files it needs"); }
TEST_CASE("check warns about syntax only TOML 1.1 has (#821)", "[test_cli]") { main_steps.step("check warns about syntax only TOML 1.1 has (#821)"); }
TEST_CASE("check lists modules and warns about an anvil range older than modules (ADR 0011)", "[test_cli]") { main_steps.step("check lists modules and warns about an anvil range older than modules (ADR 0011)"); }
TEST_CASE("check settings.toml: module, retired, the warnings of ADR 0013", "[test_cli]") { main_steps.step("check settings.toml: module, retired, the warnings of ADR 0013"); }
TEST_CASE("check settings.toml: the schema at its line, and the loader's reason", "[test_cli]") { main_steps.step("check settings.toml: the schema at its line, and the loader's reason"); }
TEST_CASE("check reports the names gen refuses, at their line", "[test_cli]") { main_steps.step("check reports the names gen refuses, at their line"); }
TEST_CASE("gen writes settings headers and refuses names they cannot hold", "[test_cli]") { main_steps.step("gen writes settings headers and refuses names they cannot hold"); }
TEST_CASE("gen rust: settings ids, enum options and key flags", "[test_cli]") { main_steps.step("gen rust: settings ids, enum options and key flags"); }
TEST_CASE("check --exe verifies, writes symbols.lock, and check without it reads the lock", "[test_cli]") { main_steps.step("check --exe verifies, writes symbols.lock, and check without it reads the lock"); }
TEST_CASE("check --exe reports the build and every failing symbol at its line", "[test_cli]") { main_steps.step("check --exe reports the build and every failing symbol at its line"); }
TEST_CASE("check --exe with several builds keeps one check per build in symbols.lock", "[test_cli]") { main_steps.step("check --exe with several builds keeps one check per build in symbols.lock"); }
TEST_CASE("check --exe: a symbol absent on the exe's build is listed, not verified", "[test_cli]") { main_steps.step("check --exe: a symbol absent on the exe's build is listed, not verified"); }
TEST_CASE("check --exe --dump-bytes writes the bytes of each symbol that verified, outside the plugin folder", "[test_cli]") { main_steps.step("check --exe --dump-bytes writes the bytes of each symbol that verified, outside the plugin folder"); }
TEST_CASE("check --fill writes the digest form from bytes, and from eu4.exe for rva and size", "[test_cli]") { main_steps.step("check --fill writes the digest form from bytes, and from eu4.exe for rva and size"); }
TEST_CASE("check --exe: a fixed byte of an address the loader relocates is a problem; the dump writes ??", "[test_cli]") { main_steps.step("check --exe: a fixed byte of an address the loader relocates is a problem; the dump writes ??"); }
TEST_CASE("load-test: what it cannot test, plugins that do not load, the formats", "[test_cli]") { main_steps.step("load-test: what it cannot test, plugins that do not load, the formats"); }
TEST_CASE("gen with several builds: a value is a constant only when every build has it", "[test_cli]") { main_steps.step("gen with several builds: a value is a constant only when every build has it"); }
TEST_CASE("gen: an absent symbol says where it is missing; values come from the builds it is in", "[test_cli]") { main_steps.step("gen: an absent symbol says where it is missing; values come from the builds it is in"); }
TEST_CASE("instruction boundaries: whole instructions, no JRCXZ/JECXZ/LOOP* in the stolen bytes", "[test_cli]") { main_steps.step("instruction boundaries: whole instructions, no JRCXZ/JECXZ/LOOP* in the stolen bytes"); }
TEST_CASE("output formats", "[test_cli]") { main_steps.step("output formats"); }
TEST_CASE("check: a built folder's DLL carries the fingerprint of its symbols.toml (design §5.2)", "[test_cli]") { main_steps.step("check: a built folder's DLL carries the fingerprint of its symbols.toml (design §5.2)"); }
TEST_CASE("anvil.exe exit codes and arguments", "[test_cli]") { main_steps.step("anvil.exe exit codes and arguments"); }

