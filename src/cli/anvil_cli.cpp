// anvil.exe: the command-line tool for plugin authors (design §16). It links
// anvil_core, so it applies the same manifest, symbols.toml and verification
// rules as the loader in version.dll; `load-test` links the loader itself
// (anvil_loader) and runs its start without the game.
//
// Exit codes: 0 OK, 1 problems found, 2 cannot check (also usage errors).
#include "cli/check.hpp"
#include "cli/game.hpp"
#include "cli/gen.hpp"
#include "cli/load_test.hpp"
#include "cli/port.hpp"
#include "core/files.hpp"

#include <cstdio>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <windows.h>

namespace {

using namespace anvil::cli;

void print_usage(std::FILE* out) {
    std::fputs("Usage: anvil <command> [options]\n"
               "       anvil --version\n"
               "\n"
               "Tools for Anvil plugin authors.\n"
               "\n"
               "Commands:\n"
               "  gen [--lang c|cpp|rust|rust-sdk] [--split] [--settings <settings.toml>] <symbols.toml|settings.toml>... <out-dir>\n"
               "      write symbols.gen.h (C) and symbols.gen.hpp (C++) from symbols.toml, and\n"
               "      settings.gen.h and settings.gen.hpp from settings.toml (--settings, a file named\n"
               "      *settings.toml or one with [setting.<name>] tables); both languages without --lang.\n"
               "      --lang rust writes symbols.gen.rs and settings.gen.rs only; --lang rust-sdk the same\n"
               "      with sym::typed and cfg::typed: the symbols with their kinds (a function with its type,\n"
               "      for Host::hook_symbol) and the settings with their types, for anvil-sdk.\n"
               "      --split writes the C++ symbols as sym/<name>.gen.hpp per symbol, symbols.gen.cpp (the ids,\n"
               "      compiled into the plugin) and symbols.gen.hpp (every sym/ file): a source that includes\n"
               "      only the symbols it uses is not recompiled when another symbol changes.\n"
               "      --lang given more than once writes each language named.\n"
               "      A file whose content would not change is not rewritten.\n"
               "  check <plugin-dir> [--exe <eu4.exe> [--dump-bytes <file>]] [--format text|json|github]\n"
               "       [--complete-translations] [--fill]\n"
               "      check plugin.toml, symbols.toml, settings.toml and translations/<code>.toml against\n"
               "      their schemas. With\n"
               "      --exe, also the game build, every symbol (bytes, memory, pointers, exports, values) and\n"
               "      instruction boundaries, and write symbols.lock; without it, check that\n"
               "      symbols.lock matches symbols.toml. A text without a translation is a warning;\n"
               "      with --complete-translations, an error.\n"
               "      --dump-bytes writes the bytes of eu4.exe at each symbol with a pattern that verified\n"
               "      to <file>, as `bytes` lines for your own copy (porting, writing a symbol); never inside\n"
               "      the plugin folder, and over an existing file only an earlier dump. The file holds the\n"
               "      game's code: keep it out of Git and out of releases.\n"
               "      --fill first writes symbols.toml in the digest form: every `bytes` becomes sha256,\n"
               "      size and any; with --exe, a symbol of its build that gives rva and size only gets the\n"
               "      sha256 of those bytes, and a value its `is` when every build gives the same. Comments\n"
               "      and layout stay; nothing is written when bytes differ from eu4.exe.\n"
               "  check --game <EU4 folder> [--format text|json|github] [--user-dir <folder>]\n"
               "       [--host-version <x.y.z>]\n"
               "      check every plugin in <folder>/anvil/plugins against <folder>/eu4.exe (nothing is\n"
               "      written), then resolve them as the game does at start-up: the load order, what is\n"
               "      skipped and why (anvil.toml, API, build, conflicts, dependencies), and warnings\n"
               "      for plugins whose code ranges overlap. Plugins in the mods that dlc_load.json in\n"
               "      EU4's user folder enables (--user-dir, or the folder the game uses) are listed as\n"
               "      approved, update pending, pending, in conflict, shadowed or invalid; the approved\n"
               "      ones take part in the resolution. Each plugin's anvil range is checked against the\n"
               "      Anvil installed in the folder (its version.dll), or this anvil check's own version\n"
               "      when the folder has none; --host-version checks it against another.\n"
               "  port <symbols.toml> --from <old eu4.exe> --to <new eu4.exe> --build <new id> [--out <file>]\n"
               "       [--from-build <id>] [--unknown-build] [--format text|json|github]\n"
               "      place every symbol in a new build of the game: reads each symbol's bytes from the old\n"
               "      eu4.exe, compares the code of both builds (relative addresses aside) and writes the new\n"
               "      build's tables to --out, keeping the rest of the file. Reads both eu4.exe files, never\n"
               "      guesses: what has no certain place stays by hand, with the reason. Then run anvil check.\n"
               "      --build must be the id this Anvil has for --to; for a build it does not know yet,\n"
               "      --unknown-build takes an id of the form eu4-<version>-<store>-win64.\n"
               "  load-test <plugin-dir> [--with <plugin-dir>]... [--exe <eu4.exe> | --build <id>]\n"
               "       [--all-modules] [--strict] [--format text|json|github]\n"
               "      load the plugin as the game's loader does, without the game: copy the folders into a\n"
               "      temporary anvil/plugins, plan the start, verify symbols.toml and run each plugin's\n"
               "      anvil_plugin_load with the real host table, then list what loaded, the changes each\n"
               "      plugin holds and the lines it logged. With --exe, against eu4.exe mapped and relocated\n"
               "      as Windows loads it (none of its code runs); without it, against a synthetic image\n"
               "      laid out from the plugins' symbols.toml, for --build or the first build the plugin\n"
               "      declares. --with adds a plugin it requires; --all-modules turns every module on;\n"
               "      --strict fails on a warning too. Exit 1 when a plugin does not load or logs an error.\n"
               "      The plugins' code runs in this process: test only plugins you would run in the game.\n"
               "\n"
               "Options:\n"
               "  -h, --help    show this help\n"
               "  --version     show the Anvil version\n"
               "\n"
               "Exit codes: 0 OK, 1 problems found, 2 cannot check.\n",
               out);
}

int usage_error(const std::string& message) {
    std::fprintf(stderr, "anvil: %s\n\n", message.c_str());
    print_usage(stderr);
    return kExitCannotCheck;
}

std::string utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

std::string shown(const std::filesystem::path& path) {
    const auto u8 = path.generic_u8string();
    return std::string(u8.begin(), u8.end());
}

// "--name value" or "--name=value"; advances `i` past what it used.
std::optional<std::wstring> option_value(const std::vector<std::wstring>& args, size_t& i, std::wstring_view name) {
    const std::wstring& arg = args[i];
    if (arg == name) {
        if (i + 1 >= args.size()) return std::nullopt;
        return args[++i];
    }
    if (arg.size() > name.size() && arg.starts_with(name) && arg[name.size()] == L'=') return arg.substr(name.size() + 1);
    return std::nullopt;
}

bool is_option(const std::wstring& arg, std::wstring_view name) {
    return arg == name || (arg.starts_with(name) && arg.size() > name.size() && arg[name.size()] == L'=');
}

// Writes `content` unless the file already holds it (keeps build systems from
// rebuilding plugins whose symbols did not change).
bool write_if_changed(const std::filesystem::path& path, const std::string& content, bool& written) {
    std::ifstream in(path, std::ios::binary);
    if (in) {
        std::ostringstream existing;
        existing << in.rdbuf();
        if (existing.str() == content) {
            written = false;
            return true;
        }
    }
    in.close();
    // Through a temporary file: a failed write leaves the old file as it was.
    std::string error;
    if (!anvil::write_file_atomic(path, content, error)) return false;
    written = true;
    return true;
}

// A settings.toml for gen: its name ends in "settings.toml", or its top level
// holds [setting.<name>] tables (symbols.toml has `build` and `symbol`).
bool is_settings_file(const std::filesystem::path& file) {
    std::wstring name = file.filename().wstring();
    for (wchar_t& ch : name) ch = static_cast<wchar_t>(towlower(ch));
    if (name.ends_with(L"settings.toml")) return true;
    std::ifstream in(file, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        const size_t start = line.find_first_not_of(" \t\xEF\xBB\xBF");
        if (start != std::string::npos && line.compare(start, 9, "[setting.") == 0) return true;
    }
    return false;
}

int run_gen(const std::vector<std::wstring>& args) {
    bool c = true, cpp = true, rust = false, rust_sdk = false;
    bool lang_given = false;  // the first --lang replaces the default C and C++; later ones add
    bool split = false;       // --split: the C++ symbols as one header per symbol
    std::vector<std::wstring> positional;
    std::vector<std::wstring> settings_files;  // --settings: whatever the name or content
    for (size_t i = 2; i < args.size(); ++i) {
        if (is_option(args[i], L"--lang")) {
            const auto lang = option_value(args, i, L"--lang");
            if (lang != L"c" && lang != L"cpp" && lang != L"rust" && lang != L"rust-sdk") {
                return usage_error("gen: --lang must be c, cpp, rust or rust-sdk");
            }
            if (!lang_given) c = cpp = false;
            lang_given = true;
            if (lang == L"c") c = true;
            else if (lang == L"cpp") cpp = true;
            else if (lang == L"rust") rust = true;
            else rust = rust_sdk = true;
        } else if (args[i] == L"--split") {
            split = true;
        } else if (is_option(args[i], L"--settings")) {
            const auto file = option_value(args, i, L"--settings");
            if (!file || file->empty()) return usage_error("gen: --settings needs the path of settings.toml");
            settings_files.push_back(*file);
        } else if (args[i].starts_with(L"--")) {
            return usage_error("gen: unknown option " + utf8(args[i]));
        } else {
            positional.push_back(args[i]);
        }
    }
    if (positional.empty() || positional.size() + settings_files.size() < 2) {
        return usage_error("gen needs <symbols.toml|settings.toml>... and <out-dir>");
    }
    const std::filesystem::path out_dir(positional.back());
    positional.pop_back();
    std::vector<std::pair<std::filesystem::path, bool>> inputs;  // the file, and whether it is a settings file
    for (const auto& file : positional) inputs.emplace_back(file, is_settings_file(file));
    for (const auto& file : settings_files) inputs.emplace_back(file, true);

    // Every input first, so that nothing is written when one of them fails.
    struct Output {
        std::string stem;  // "symbols" or "settings"
        GeneratedHeaders headers;
    };
    std::vector<Output> outputs;
    for (const auto& [source, settings] : inputs) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(source, ec)) {
            std::fprintf(stderr, "anvil gen: cannot read %s\n", shown(source).c_str());
            return kExitCannotCheck;
        }
        const auto name_u8 = source.filename().u8string();
        const std::string name(name_u8.begin(), name_u8.end());
        const char* prefix = settings ? "settings.toml: " : "symbols.toml: ";
        auto report = [&](std::string message, uint32_t line) {
            if (message.starts_with(prefix)) message.erase(0, std::strlen(prefix));
            std::printf("%s%s: error: %s\n", shown(source).c_str(), line != 0 ? (":" + std::to_string(line)).c_str() : "",
                        message.c_str());
            return kExitProblems;
        };
        Output out{settings ? "settings" : "symbols", {}};
        if (settings) {
            const anvil::SettingsFileResult parsed = anvil::load_settings(source);
            if (!parsed.file) return report(parsed.error, parsed.line);
            out.headers = generate_settings_headers(*parsed.file, name, c, cpp, rust, rust_sdk);
        } else {
            const anvil::SymbolFileResult parsed = anvil::load_symbols(source);
            if (!parsed.file) return report(parsed.error, parsed.line);
            out.headers = generate_headers(*parsed.file, name, c, cpp, rust, rust_sdk, split);
        }
        if (!out.headers.error.empty()) return report(out.headers.error, out.headers.line);
        for (const auto& warning : out.headers.warnings) {
            std::printf("%s%s: warning: %s\n", shown(source).c_str(),
                        warning.line != 0 ? (":" + std::to_string(warning.line)).c_str() : "", warning.message.c_str());
        }
        for (const auto& other : outputs) {
            if (other.stem == out.stem) return usage_error("gen: more than one " + out.stem + " file");
        }
        outputs.push_back(std::move(out));
    }
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);
    for (const auto& output : outputs) {
        for (const auto& [extension, content, wanted] : {std::tuple{".gen.h", &output.headers.c, c},
                                                         std::tuple{".gen.hpp", &output.headers.cpp, cpp},
                                                         std::tuple{".gen.rs", &output.headers.rust, rust}}) {
            // With --split, symbols.gen.hpp is one of cpp_files below.
            if (!wanted || (content == &output.headers.cpp && !output.headers.cpp_files.empty())) continue;
            const std::filesystem::path path = out_dir / (output.stem + extension);
            bool written = false;
            if (!write_if_changed(path, *content, written)) {
                std::fprintf(stderr, "anvil gen: cannot write %s\n", shown(path).c_str());
                return kExitCannotCheck;
            }
            std::printf("%s: %s\n", shown(path).c_str(), written ? "written" : "unchanged");
        }
        if (output.headers.cpp_files.empty()) continue;
        // --split: every file, each written only when its text changed (so the
        // build recompiles only the sources of the symbols that changed), and
        // the sym/ files of symbols that are gone removed.
        std::set<std::filesystem::path> kept;
        size_t written_count = 0;
        for (const auto& file : output.headers.cpp_files) {
            const std::filesystem::path path = out_dir / std::filesystem::path(std::u8string(
                reinterpret_cast<const char8_t*>(file.path.data()), file.path.size()));
            std::filesystem::create_directories(path.parent_path(), ec);
            bool written = false;
            if (!write_if_changed(path, file.text, written)) {
                std::fprintf(stderr, "anvil gen: cannot write %s\n", shown(path).c_str());
                return kExitCannotCheck;
            }
            if (written) ++written_count;
            kept.insert(path.lexically_normal());
            if (!file.path.starts_with("sym/")) {
                std::printf("%s: %s\n", shown(path).c_str(), written ? "written" : "unchanged");
            }
        }
        size_t removed = 0;
        for (const auto& entry : std::filesystem::directory_iterator(out_dir / "sym", ec)) {
            const auto name = entry.path().filename().wstring();
            if (!entry.is_regular_file() || !name.ends_with(L".gen.hpp") || kept.contains(entry.path().lexically_normal())) {
                continue;
            }
            std::error_code remove_error;
            if (std::filesystem::remove(entry.path(), remove_error)) ++removed;
        }
        std::printf("%s: %zu files, %zu written, %zu removed\n", shown(out_dir / "sym").c_str(),
                    output.headers.cpp_files.size() - 2, written_count, removed);
    }
    return kExitOk;
}

int run_check(const std::vector<std::wstring>& args) {
    CheckOptions options;
    Format format = Format::Text;
    std::optional<std::wstring> game;
    std::optional<std::wstring> user_dir;
    std::optional<anvil::Version> host_version;
    std::vector<std::wstring> positional;
    for (size_t i = 2; i < args.size(); ++i) {
        if (is_option(args[i], L"--game")) {
            game = option_value(args, i, L"--game");
            if (!game || game->empty()) return usage_error("check: --game needs the EU4 folder");
        } else if (is_option(args[i], L"--user-dir")) {
            user_dir = option_value(args, i, L"--user-dir");
            if (!user_dir || user_dir->empty()) return usage_error("check: --user-dir needs EU4's user folder");
        } else if (is_option(args[i], L"--host-version")) {
            const auto text = option_value(args, i, L"--host-version");
            host_version = text ? anvil::Version::parse(utf8(*text)) : std::nullopt;
            if (!host_version) return usage_error("check: --host-version needs an Anvil version (x.y.z)");
        } else if (is_option(args[i], L"--exe")) {
            const auto exe = option_value(args, i, L"--exe");
            if (!exe || exe->empty()) return usage_error("check: --exe needs the path of eu4.exe");
            options.exe = *exe;
        } else if (is_option(args[i], L"--format")) {
            const auto text = option_value(args, i, L"--format");
            const auto parsed = text ? parse_format(utf8(*text)) : std::nullopt;
            if (!parsed) return usage_error("check: --format must be text, json or github");
            format = *parsed;
        } else if (is_option(args[i], L"--dump-bytes")) {
            const auto file = option_value(args, i, L"--dump-bytes");
            if (!file || file->empty()) return usage_error("check: --dump-bytes needs a file");
            options.dump_bytes = *file;
        } else if (args[i] == L"--complete-translations") {
            options.complete_translations = true;
        } else if (args[i] == L"--fill") {
            options.fill = true;
        } else if (args[i].starts_with(L"--")) {
            return usage_error("check: unknown option " + utf8(args[i]));
        } else {
            positional.push_back(args[i]);
        }
    }
    if (user_dir && !game) return usage_error("check: --user-dir goes with --game");
    if (host_version && !game) return usage_error("check: --host-version goes with --game");
    if (game) {
        if (!positional.empty() || !options.exe.empty() || options.complete_translations || !options.dump_bytes.empty() ||
            options.fill) {
            return usage_error("check: --game takes the EU4 folder only (not a <plugin-dir>, --exe, --dump-bytes or --fill)");
        }
        GameOptions game_options;
        game_options.game_dir = *game;
        if (user_dir) game_options.user_dir = *user_dir;
        game_options.host_version = host_version;
        const GameReport report = check_game(game_options);
        const std::string text = format_game_report(report, format);
        std::fputs(text.c_str(), format == Format::Text && report.exit_code == kExitCannotCheck && report.plugins.empty()
                                     ? stderr
                                     : stdout);
        return report.exit_code;
    }
    if (positional.size() != 1) return usage_error("check needs one <plugin-dir>");
    if (!options.dump_bytes.empty() && options.exe.empty()) return usage_error("check: --dump-bytes needs --exe");
    options.plugin_dir = positional[0];

    const CheckReport report = check_plugin(options);
    const std::string text = format_report(report, format);
    // Text: "cannot check" goes to stderr like usage errors; json and github stay on stdout for tools.
    std::fputs(text.c_str(), format == Format::Text && report.exit_code == kExitCannotCheck ? stderr : stdout);
    return report.exit_code;
}

int run_port(const std::vector<std::wstring>& args) {
    PortOptions options;
    Format format = Format::Text;
    std::vector<std::wstring> positional;
    for (size_t i = 2; i < args.size(); ++i) {
        const auto path_option = [&](std::wstring_view name, std::filesystem::path& out) {
            const auto value = option_value(args, i, name);
            if (value) out = *value;
            return value.has_value() && !value->empty();
        };
        const auto text_option = [&](std::wstring_view name, std::string& out) {
            const auto value = option_value(args, i, name);
            if (value) out = utf8(*value);
            return value.has_value() && !value->empty();
        };
        if (is_option(args[i], L"--from-build")) {
            if (!text_option(L"--from-build", options.from_build)) return usage_error("port: --from-build needs a build id");
        } else if (is_option(args[i], L"--from")) {
            if (!path_option(L"--from", options.from)) return usage_error("port: --from needs the old eu4.exe");
        } else if (is_option(args[i], L"--to")) {
            if (!path_option(L"--to", options.to)) return usage_error("port: --to needs the new eu4.exe");
        } else if (is_option(args[i], L"--build")) {
            if (!text_option(L"--build", options.build)) return usage_error("port: --build needs the id of the new build");
        } else if (args[i] == L"--unknown-build") {
            options.unknown_build = true;
        } else if (is_option(args[i], L"--out")) {
            if (!path_option(L"--out", options.out)) return usage_error("port: --out needs a file");
        } else if (is_option(args[i], L"--format")) {
            const auto text = option_value(args, i, L"--format");
            const auto parsed = text ? parse_format(utf8(*text)) : std::nullopt;
            if (!parsed) return usage_error("port: --format must be text, json or github");
            format = *parsed;
        } else if (args[i].starts_with(L"--")) {
            return usage_error("port: unknown option " + utf8(args[i]));
        } else {
            positional.push_back(args[i]);
        }
    }
    if (positional.size() != 1) return usage_error("port needs one <symbols.toml>");
    if (options.from.empty() || options.to.empty() || options.build.empty()) {
        return usage_error("port needs --from, --to and --build");
    }
    options.symbols = positional[0];
    const PortReport report = run_port(options);
    std::fputs(format_port_report(report, options.symbols, format).c_str(), stdout);
    return report.exit_code;
}

int run_load_test(const std::vector<std::wstring>& args) {
    LoadTestOptions options;
    Format format = Format::Text;
    std::vector<std::wstring> positional;
    for (size_t i = 2; i < args.size(); ++i) {
        if (is_option(args[i], L"--with")) {
            const auto value = option_value(args, i, L"--with");
            if (!value || value->empty()) return usage_error("load-test: --with needs a plugin folder");
            options.with.emplace_back(*value);
        } else if (is_option(args[i], L"--exe")) {
            const auto value = option_value(args, i, L"--exe");
            if (!value || value->empty()) return usage_error("load-test: --exe needs the path of eu4.exe");
            options.exe = *value;
        } else if (is_option(args[i], L"--build")) {
            const auto value = option_value(args, i, L"--build");
            if (!value || value->empty()) return usage_error("load-test: --build needs a build id");
            options.build = utf8(*value);
        } else if (args[i] == L"--all-modules") {
            options.all_modules = true;
        } else if (args[i] == L"--strict") {
            options.strict = true;
        } else if (is_option(args[i], L"--format")) {
            const auto text = option_value(args, i, L"--format");
            const auto parsed = text ? parse_format(utf8(*text)) : std::nullopt;
            if (!parsed) return usage_error("load-test: --format must be text, json or github");
            format = *parsed;
        } else if (args[i].starts_with(L"--")) {
            return usage_error("load-test: unknown option " + utf8(args[i]));
        } else {
            positional.push_back(args[i]);
        }
    }
    if (positional.size() != 1) return usage_error("load-test needs one <plugin-dir>");
    if (!options.exe.empty() && !options.build.empty()) {
        return usage_error("load-test: --build is for the synthetic image; with --exe the build is eu4.exe's");
    }
    options.plugin_dir = positional[0];
    const LoadTestReport report = load_test(options);
    const std::string text = format_load_test(report, format);
    std::fputs(text.c_str(), format == Format::Text && report.exit_code == kExitCannotCheck ? stderr : stdout);
    return report.exit_code;
}

// UTF-8 output, so paths and messages survive the console and pipes. The code
// page belongs to the console, which outlives this process: restore it.
class Utf8Console {
public:
    Utf8Console() : previous_(GetConsoleOutputCP()) {
        if (previous_ != 0) SetConsoleOutputCP(CP_UTF8);
    }
    ~Utf8Console() {
        std::fflush(stdout);
        std::fflush(stderr);
        if (previous_ != 0) SetConsoleOutputCP(previous_);
    }
    Utf8Console(const Utf8Console&) = delete;
    Utf8Console& operator=(const Utf8Console&) = delete;

private:
    UINT previous_;
};

int run(const std::vector<std::wstring>& args) {
    if (args.size() < 2) {
        print_usage(stderr);
        return kExitCannotCheck;
    }
    const std::wstring& command = args[1];
    if (command == L"-h" || command == L"--help") {
        print_usage(stdout);
        return kExitOk;
    }
    if (command == L"--version") {
        std::printf("anvil %s\n", ANVIL_VERSION);
        return kExitOk;
    }
    if (command == L"gen") return run_gen(args);
    if (command == L"check") return run_check(args);
    if (command == L"port") return run_port(args);
    if (command == L"load-test") return run_load_test(args);
    std::fprintf(stderr, "anvil: unknown command '%s'\n\n", utf8(command).c_str());
    print_usage(stderr);
    return kExitCannotCheck;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    const Utf8Console console;
    return run(std::vector<std::wstring>(argv, argv + argc));
}
