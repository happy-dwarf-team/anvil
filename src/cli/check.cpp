#include "cli/check.hpp"

#include "cli/fill.hpp"
#include "cli/gen.hpp"
#include "cli/toml_1_0.hpp"
#include "core/files.hpp"
#include "core/game_build.hpp"
#include "core/instructions.hpp"
#include "core/manifest.hpp"
#include "core/pe_image.hpp"
#include "core/plugin_check.hpp"
#include "core/plugin_translation.hpp"
#include "core/settings.hpp"
#include "core/symbol_fingerprint.hpp"
#include "core/symbols.hpp"
#include "core/trusted_list.hpp"

#include <toml++/toml.hpp>

#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <fstream>
#include <set>
#include <sstream>
#include <tuple>

namespace anvil::cli {
namespace {

void set_skip(CheckReport& report, i18n::Message why) {
    report.skip_reason = i18n::english(why);
    report.skip_why = std::move(why);
}

// symbols.lock: format 1 for a symbols.toml with `build`, 2 for one with `builds`.
const std::set<std::string_view> kLockKeys = {"format", "tool", "symbols_sha256", "exe_sha256", "build", "result"};
const std::set<std::string_view> kLockKeys2 = {"format", "tool", "symbols_sha256", "check"};
const std::set<std::string_view> kLockCheckKeys = {"build", "exe_sha256", "result"};

std::string hex(uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof(text), "0x%llX", static_cast<unsigned long long>(value));
    return text;
}

bool read_file(const std::filesystem::path& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream buffer;
    buffer << in.rdbuf();
    out = buffer.str();
    return true;
}

std::string shown(const std::filesystem::path& path) {
    const auto u8 = path.lexically_normal().generic_u8string();
    return std::string(u8.begin(), u8.end());
}

// The path of a plugin file as the author passed the folder ("." gives "plugin.toml").
std::string shown_path(const std::filesystem::path& dir, const std::filesystem::path& name) { return shown(dir / name); }

std::filesystem::path utf8_path(const std::string& text) { return std::filesystem::path(std::u8string(text.begin(), text.end())); }

// A path as UTF-8 with forward slashes. generic_string() would convert to the
// ANSI code page and throw on a character it lacks (a Japanese name on a
// Western system), which would end the whole start-up.
std::string generic_utf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.generic_u8string();
    return std::string(u8.begin(), u8.end());
}

// Removes the prefix the parsers give their errors: the file is shown separately.
std::string without_prefix(std::string message, std::string_view prefix) {
    if (message.starts_with(prefix)) message.erase(0, prefix.size());
    return message;
}

const char* known_build(std::string_view sha256) {
    const KnownBuild* build = find_known_build_by_sha256(sha256);
    return build != nullptr ? build->id : nullptr;
}

// A problem of a symbol in the selected build: at its table for that build, if it has one.
uint32_t line_in_build(const Symbol& s) { return s.placement_line != 0 ? s.placement_line : s.line; }

// Without the game: symbols.lock must describe this symbols.toml and a clean
// check, of every build when it lists `builds`.
void check_lock(const CheckOptions& options, const SymbolFile& file, const std::string& symbols_text,
                const std::string& symbols_path, CheckReport& report) {
    const std::string lock_path = shown_path(options.plugin_dir, kLockFile);
    std::string text;
    if (!read_file(options.plugin_dir / kLockFile, text)) {
        report.problems.push_back({symbols_path, 0,
                                   std::string(kLockFile) + " is missing: run anvil check --exe <eu4.exe> and commit it"});
        return;
    }
    const LockResult parsed = parse_lock(text);
    if (!parsed.lock) {
        report.problems.push_back({lock_path, parsed.line, parsed.error});
        return;
    }
    if (parsed.lock->symbols_sha256 != symbols_digest(symbols_text)) {
        report.problems.push_back({lock_path, parsed.symbols_line,
                                   "stale: symbols.toml changed after the last anvil check --exe; run it again and commit " +
                                       std::string(kLockFile)});
        return;
    }
    for (const LockCheck& c : parsed.lock->checks) {
        if (c.ok) continue;
        report.problems.push_back({lock_path, c.result_line,
                                   "the last anvil check --exe (eu4.exe " + c.build +
                                       ") found problems; fix symbols.toml and run it again"});
        return;
    }
    bool complete = true;
    for (const auto& build : file.builds) {
        if (!file.builds_listed) break;
        const auto& checks = parsed.lock->checks;
        if (std::any_of(checks.begin(), checks.end(), [&](const LockCheck& c) { return c.build == build; })) continue;
        report.problems.push_back({lock_path, 0,
                                   "no check of build " + build + ": run anvil check --exe with its eu4.exe and commit " +
                                       std::string(kLockFile)});
        complete = false;
    }
    if (complete) report.lock = "matches";
}

// Which of the `size` bytes at `rva` belong to an address in `relocations`
// (PeImage::relocations: 8 bytes each).
std::vector<bool> relocated_offsets(const std::vector<uint32_t>& relocations, uint32_t rva, size_t size) {
    std::vector<bool> out(size, false);
    auto it = std::lower_bound(relocations.begin(), relocations.end(), rva >= 7 ? rva - 7 : 0u);
    for (; it != relocations.end() && *it < static_cast<uint64_t>(rva) + size; ++it) {
        for (uint64_t at = *it; at < static_cast<uint64_t>(*it) + 8; ++at) {
            if (at >= rva && at < static_cast<uint64_t>(rva) + size) out[static_cast<size_t>(at - rva)] = true;
        }
    }
    return out;
}

// The first byte of the symbol's pattern that is fixed and lies in a relocated address.
std::optional<uint32_t> relocated_byte(const Symbol& s, uint32_t rva, const std::vector<uint32_t>& relocations) {
    const std::vector<bool> relocated = relocated_offsets(relocations, rva, s.mask.size());
    for (size_t i = 0; i < relocated.size(); ++i) {
        if (relocated[i] && s.mask[i] != 0) return static_cast<uint32_t>(i);
    }
    return std::nullopt;
}

// What anvil check adds to the core's check of the symbols against an eu4.exe
// (check_plugin_folder): the code ranges, the absent symbols, fixed bytes the
// loader relocates and instruction boundaries for authors, then symbols.lock.
// `file` is the core's, with the exe's build selected when symbols.toml
// declares it, else its first.
void exe_checks(const CheckOptions& options, const SymbolFile& file, const PluginCheck& check, const GameImage& game,
                const std::string& symbols_path, CheckReport& report) {
    const SymbolVerification& verification = check.verification;
    const bool several = file.builds_listed;
    // A symbols.toml problem of the core's check: the build or a symbol.
    bool exe_ok = std::none_of(check.problems.begin(), check.problems.end(), [&](const PluginProblem& p) {
        return shown_path(options.plugin_dir, utf8_path(p.file)) == symbols_path;
    });
    std::set<uint32_t> failed;
    for (const size_t i : verification.failed) failed.insert(file.symbols[i].id);
    for (const auto& s : file.symbols) {
        if (failed.contains(s.id) || s.memory != MemoryKind::Code || s.bytes.empty()) continue;
        report.code_ranges.push_back(
            {s.name, line_in_build(s), verification.symbols[s.id].rva, static_cast<uint32_t>(s.bytes.size()), s.changed});
    }
    for (const auto& s : file.symbols) {
        if (s.absent) report.absent.push_back(s.name);
    }
    // The addresses the Windows loader rewrites when eu4.exe starts at another base (ASLR, every start).
    std::string reloc_error;
    const std::vector<uint32_t> relocations = game.image->relocations(reloc_error).value_or(std::vector<uint32_t>{});
    // Instruction boundaries (design §16) of the symbols that verified.
    for (const auto& s : file.symbols) {
        if (failed.contains(s.id) || s.absent) continue;
        const uint32_t rva = verification.symbols[s.id].rva;
        const std::string where =
            (several ? "in build " + file.build + ": " : std::string()) + "symbol " + s.name + " (rva " + hex(rva) + "): ";
        // The file holds these bytes as linked; the loader verifies them in
        // memory, relocated: a fixed byte of a relocated address never matches there.
        if (const auto at = relocated_byte(s, rva, relocations)) {
            report.problems.push_back(
                {symbols_path, line_in_build(s),
                 where + "byte +" + hex(*at) + " is part of an address the game's loader relocates (rva " +
                     hex(rva + *at) + ", eu4.exe starts at another base each time), so the loader finds other "
                     "bytes there than eu4.exe has on disk and refuses the plugin; write ?? for those bytes, or "
                     "list them in any"});
            exe_ok = false;
        }
        const Section* section = game.image->section_of(rva, 1);
        if (section == nullptr) continue;
        if (has_instruction_boundaries(s, section->kind)) {
            const std::string problem = check_instruction_boundaries(s, rva, *game.reader);
            if (!problem.empty()) {
                report.problems.push_back({symbols_path, line_in_build(s), where + problem});
                exe_ok = false;
            }
        }
        // A block replacement continues at `resume`: it must be code.
        if (!s.resume.empty()) {
            const Symbol* target = file.find(s.resume);
            if (failed.contains(target->id)) continue;
            const Section* resume = game.image->section_of(verification.symbols[target->id].rva, 1);
            if (resume != nullptr && resume->kind != MemoryKind::Code) {
                report.problems.push_back({symbols_path, line_in_build(s),
                                           where + "resume names " + s.resume + ", which is not in code (section " +
                                               resume->name + ")"});
                exe_ok = false;
            }
        }
    }

    if (!options.write_lock) return;
    // A check of a build symbols.toml does not declare, or of an exe this Anvil
    // does not know, belongs to no build: the lock is left alone, whatever its format.
    if (!check.build_declared) return;
    std::string symbols_text;
    if (!read_file(options.plugin_dir / utf8_path(report.manifest->symbols), symbols_text)) {
        report.exit_code = kExitCannotCheck;
        report.cannot_check = "cannot read " + symbols_path;
        return;
    }
    const std::filesystem::path lock_path = options.plugin_dir / kLockFile;
    std::string existing;
    const bool has_existing = read_file(lock_path, existing);
    SymbolsLock lock;
    lock.format = file.builds_listed ? 2 : 1;
    lock.tool = tool_name();
    lock.symbols_sha256 = symbols_digest(symbols_text);
    const LockCheck lock_check{report.exe_sha256, report.exe_build, exe_ok};
    if (lock.format == 1) {
        lock.checks.push_back(lock_check);
    } else {
        // The other builds' checks stay while symbols.toml is the same.
        std::optional<SymbolsLock> previous;
        if (has_existing) previous = parse_lock(existing).lock;
        for (const auto& build : file.builds) {
            if (build == lock_check.build) {
                lock.checks.push_back(lock_check);
                continue;
            }
            if (!previous || previous->format != 2 || previous->symbols_sha256 != lock.symbols_sha256) continue;
            for (const auto& c : previous->checks) {
                if (c.build == build) lock.checks.push_back(c);
            }
        }
    }
    const std::string text = lock_text(lock);
    if (has_existing && existing == text) {
        report.lock = "unchanged";
        return;
    }
    std::string write_error;
    if (!write_file_atomic(lock_path, text, write_error)) {  // a failed write keeps the old lock
        report.exit_code = kExitCannotCheck;
        report.cannot_check = "cannot write " + shown_path(options.plugin_dir, kLockFile);
        return;
    }
    report.lock = "written";
}

// The entry DLL of a built plugin folder (design §5.2): the loader refuses it
// when its symbols fingerprint is not that of symbols.toml (of an empty list
// without one). A folder without the DLL (the sources) is not checked, nor a
// file that is no 64-bit PE image (the loader's LoadLibrary reports that); a
// DLL without the fingerprint (an SDK before 1.29) gets a note, as it loads.
void dll_checks(const CheckOptions& options, const Manifest& m, const PluginCheck& check, CheckReport& report) {
    const std::filesystem::path relative = utf8_path(m.entry);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(options.plugin_dir / relative, ec)) return;
    if (!m.symbols.empty() && !check.symbols) return;  // symbols.toml has its problem already
    const std::string dll_path = shown_path(options.plugin_dir, relative);
    std::string error;
    const auto reader = FileImageReader::load(options.plugin_dir / relative, error);
    std::optional<PeImage> image;
    if (reader) image = PeImage::parse(*reader, error);
    if (!image) return;
    const FingerprintRead read = read_symbols_fingerprint(*image);
    if (!read.found) {
        if (!m.symbols.empty()) {
            report.notes.push_back({dll_path, 0,
                                    "the DLL has no symbols fingerprint (built with an Anvil SDK before 1.29, or "
                                    "without a generated header): Anvil cannot check that it was built from this "
                                    "symbols.toml; rebuild it with a current SDK"});
        }
        return;
    }
    if (!read.error.empty()) {
        report.problems.push_back({dll_path, 0, "cannot read the DLL's symbols fingerprint: " + read.error});
        return;
    }
    if (!read.text.starts_with("anvil-symbols-1:")) {
        report.warnings.push_back({dll_path, 0, "the DLL has a symbols fingerprint of a form this Anvil does not know"});
        return;
    }
    const std::string expected = check.symbols ? symbols_fingerprint(*check.symbols) : symbols_fingerprint(SymbolFile{});
    if (read.text != expected) {
        report.problems.push_back({dll_path, 0, "Anvil refuses the DLL: " + fingerprint_mismatch(read.text, expected)});
    }
}

// The first Anvil that reads [[modules]] (ADR 0011).
constexpr const char* kFirstWithModules = "1.22.0";
// The first Anvil that reads a setting's `module`, `advanced` and
// `affects_gameplay`, [retired.<name>] and a module's `group` (ADR 0013).
constexpr const char* kFirstWithModuleSettings = "1.23.0";

// Whether the plugin's `anvil` range admits a release before `first`, checked
// minor by minor.
bool admits_older(const Manifest& m, const char* first_text) {
    const Version first = *Version::parse(first_text);
    bool admits = !m.anvil;
    for (unsigned minor = 0; !admits && minor < first.minor; ++minor) {
        admits = m.anvil->matches(Version{first.major, minor, 0, {}}) ||
                 m.anvil->matches(Version{first.major, minor, 99, {}});
    }
    return admits;
}

std::string range_warning(const Manifest& m, const std::string& what, const char* first, const std::string& key) {
    return what + " needs Anvil " + first + ", but anvil = \"" + (m.anvil ? m.anvil->text() : std::string("*")) +
           "\" admits older releases, which skip the plugin with \"unknown key '" + key + "'\": declare anvil = \">=" +
           first + "\"";
}

// A plugin with modules whose `anvil` range also admits an older Anvil: that
// Anvil skips it with "unknown key 'modules'", so the player sees an error
// instead of "needs Anvil 1.22.0".
std::string modules_range_warning(const Manifest& m) {
    if (m.modules.empty() || !admits_older(m, kFirstWithModules)) return {};
    return range_warning(m, "[[modules]]", kFirstWithModules, "modules");
}

// The keys of ADR 0013, the first of them the plugin uses: in plugin.toml (a
// module's `group`) or in settings.toml; "" when it uses none.
std::string module_settings_key(const Manifest& m, const SettingsFile* settings) {
    for (const Module& mod : m.modules) {
        if (!mod.group.empty()) return "group";
    }
    if (settings == nullptr) return {};
    if (!settings->retired.empty()) return "retired";
    for (const Setting& s : settings->settings) {
        if (!s.module.empty()) return "module";
        if (s.advanced) return "advanced";
        if (s.affects_gameplay) return "affects_gameplay";
    }
    return {};
}

// The warnings of ADR 0013 on settings.toml: a setting named as a module (a
// second switch for it, point 5), two retired settings of one module of which
// one has an `on` list (their values can disagree, and then off wins, point
// 4), and a setting of an owner that offers multiplayer without
// affects_gameplay (point 14), which then counts for the game by its type
// alone.
void module_settings_warnings(const Manifest& m, const SettingsFile& file, const std::string& path,
                              std::vector<Problem>& warnings) {
    for (size_t i = 0; i < file.retired.size(); ++i) {
        const RetiredSetting& later = file.retired[i];
        for (size_t j = 0; j < i; ++j) {
            const RetiredSetting& first = file.retired[j];
            if (first.module != later.module || (first.on.empty() && later.on.empty())) continue;
            warnings.push_back({path, later.line, "retired " + first.name + " and " + later.name + " both name module " +
                                                      later.module + " and one of them has an on list: when a player's "
                                                      "values of the two disagree (one in off, the other in on), "
                                                      "off wins, whatever their order in the file: check that this "
                                                      "is what the old settings meant"});
            break;
        }
    }
    for (const Setting& s : file.settings) {
        for (const Module& mod : m.modules) {
            if (mod.id == s.name) {
                warnings.push_back({path, s.line, "setting " + s.name + " has the name of module " + mod.id +
                                                      ": a setting must not repeat the module's switch, which "
                                                      "turns it on and off; retire the setting into the module "
                                                      "([retired." + s.name + "])"});
            }
        }
        if (s.affects_gameplay || s.type == SettingType::Key) continue;
        const Module* owner = nullptr;
        for (const Module& mod : m.modules) {
            if (mod.id == s.module) owner = &mod;
        }
        const bool offers = owner != nullptr ? owner->affects_gameplay && owner->allow_multiplayer == Allow::OptIn
                                             : s.module.empty() && m.affects_gameplay && m.allow_multiplayer == Allow::OptIn;
        if (!offers) continue;
        warnings.push_back({path, s.line, "setting " + s.name + " of " +
                                              (owner != nullptr ? "module " + owner->id : std::string("the plugin")) +
                                              ", which offers multiplayer, counts in the multiplayer code and is locked "
                                              "in a multiplayer game: say affects_gameplay = true, or false for a "
                                              "setting that does not change the result (keys, logging, drawing)"});
    }
}

std::string allow_text(Allow allow, const char* mode) {
    return allow == Allow::OptIn ? std::string(", ") + mode + " opt-in" : std::string();
}

// One line per module of plugin.toml, for the text report.
std::string module_lines(const CheckReport& report) {
    if (!report.manifest) return {};
    std::string out;
    for (const Module& mod : report.manifest->modules) {
        out += "module " + module_key(*report.manifest, mod) + ": " + mod.name + " (" +
               (mod.affects_gameplay ? "affects gameplay" : "does not affect gameplay") +
               allow_text(mod.allow_ironman, "ironman") + allow_text(mod.allow_multiplayer, "multiplayer") +
               (mod.enabled_by_default ? ", on by default" : ", off by default") + ")\n";
    }
    return out;
}

std::wstring folded(const std::filesystem::path& path) {
    std::wstring text = path.lexically_normal().wstring();
    for (wchar_t& ch : text) ch = static_cast<wchar_t>(towlower(ch));
    while (text.size() > 3 && (text.back() == L'\\' || text.back() == L'/')) text.pop_back();
    return text;
}

// The full path, its folders resolved as far as they exist.
std::filesystem::path resolved(const std::filesystem::path& path) {
    std::error_code ec;
    std::filesystem::path absolute = std::filesystem::absolute(path, ec);
    if (ec) absolute = path;
    std::filesystem::path out = std::filesystem::weakly_canonical(absolute, ec);
    return ec ? absolute.lexically_normal() : out;
}

// A file's full path with its folders resolved but not the file itself: a write
// replaces a link in the file's place rather than following it.
std::filesystem::path resolved_file(const std::filesystem::path& path) {
    std::error_code ec;
    std::filesystem::path absolute = std::filesystem::absolute(path, ec);
    if (ec) absolute = path;
    return resolved(absolute.parent_path()) / absolute.filename();
}

// Whether `file` lies in `folder` or below it (Windows paths: case does not count).
bool lies_in(const std::filesystem::path& file, const std::filesystem::path& folder) {
    const std::wstring f = folded(resolved_file(file)), d = folded(resolved(folder));
    return f.size() > d.size() && f.compare(0, d.size(), d) == 0 && (f[d.size()] == L'\\' || f[d.size()] == L'/');
}

// The Git work tree `file` would lie in: the nearest folder above it with a
// `.git` (a folder, or a file in a worktree); empty when there is none.
std::filesystem::path git_work_tree(const std::filesystem::path& file) {
    std::error_code ec;
    for (std::filesystem::path dir = resolved(file).parent_path(); !dir.empty(); dir = dir.parent_path()) {
        if (std::filesystem::exists(dir / ".git", ec)) return dir;
        if (dir == dir.parent_path()) break;
    }
    return {};
}

// The first words of a file --dump-bytes writes.
constexpr std::string_view kDumpHeader = "# The bytes of eu4.exe at the symbols of ";

// Whether --dump-bytes may write `file`: it does not exist yet, or an earlier
// --dump-bytes wrote it.
bool dump_may_replace(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec) && !ec) return true;
    std::ifstream in(file, std::ios::binary);
    std::string head(kDumpHeader.size(), '\0');
    return in.read(head.data(), static_cast<std::streamsize>(head.size())) && head == kDumpHeader;
}

}  // namespace

std::string dump_bytes_text(const SymbolFile& file, const SymbolVerification& verification, const ImageReader& reader,
                            const std::string& plugin, const std::string& exe_sha256, size_t& count) {
    count = 0;
    std::set<uint32_t> failed(verification.failed.begin(), verification.failed.end());
    // An address the loader relocates is "??": in memory it differs at every start.
    std::string error;
    const std::optional<PeImage> image = PeImage::parse(reader, error);
    const std::vector<uint32_t> relocations =
        image ? image->relocations(error).value_or(std::vector<uint32_t>{}) : std::vector<uint32_t>{};
    std::string body;
    for (const Symbol& s : file.symbols) {
        if (s.absent || s.bytes.empty() || failed.contains(s.id) || s.id >= verification.symbols.size()) continue;
        const uint32_t rva = verification.symbols[s.id].rva;
        std::vector<uint8_t> bytes(s.bytes.size());
        if (!reader.read(rva, bytes.data(), bytes.size())) continue;
        const std::vector<bool> relocated = relocated_offsets(relocations, rva, bytes.size());
        std::string pattern;
        char pair[4];
        for (size_t i = 0; i < bytes.size(); ++i) {
            std::snprintf(pair, sizeof(pair), "%02X", bytes[i]);
            const bool any = (i < s.mask.size() && s.mask[i] == 0) || relocated[i];
            pattern += (i == 0 ? "" : " ") + std::string(any ? "??" : pair);
        }
        body += "\n[symbol." + s.name + "]\n";
        if (!s.export_name.empty()) body += "# export " + s.export_name + "\n";
        body += "rva = " + hex(rva) + "\nbytes = \"" + pattern + "\"\n";
        if (const auto memory = verification.symbols[s.id].memory) {
            body += std::string("memory = \"") + memory_kind_name(*memory) + "\"\n";
        }
        ++count;
    }
    return std::string(kDumpHeader) + plugin + " that verified, written by " + tool_name() +
           " check --dump-bytes.\n"
           "# eu4.exe SHA-256 " + exe_sha256 + ".\n"
           "# They are the game's own code: keep this file for yourself. Do not commit it, publish it or ship it with a\n"
           "# plugin. A `bytes` line may go into symbols.toml while you work; run anvil check --fill before you\n"
           "# commit, so the file states sha256 and size instead.\n"
           "build = " + json_string(file.build) + "\n" + body;
}

std::string tool_name() { return "anvil " ANVIL_VERSION; }

std::string json_string(std::string_view text) {
    std::string out = "\"";
    for (char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char escaped[8];
                std::snprintf(escaped, sizeof(escaped), "\\u%04X", static_cast<unsigned>(c));
                out += escaped;
            } else {
                out.push_back(c);
            }
        }
    }
    return out + "\"";
}

// GitHub workflow commands: data escapes %, CR and LF; properties also : and ,.
std::string github_escape(std::string_view text, bool property) {
    std::string out;
    for (char c : text) {
        if (c == '%') out += "%25";
        else if (c == '\r') out += "%0D";
        else if (c == '\n') out += "%0A";
        else if (property && c == ':') out += "%3A";
        else if (property && c == ',') out += "%2C";
        else out.push_back(c);
    }
    return out;
}

std::optional<Format> parse_format(std::string_view text) {
    if (text == "text") return Format::Text;
    if (text == "json") return Format::Json;
    if (text == "github") return Format::Github;
    return std::nullopt;
}

std::string symbols_digest(std::string_view text) {
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    std::string normalized;
    normalized.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') continue;
        normalized.push_back(text[i]);
    }
    return sha256_bytes(normalized.data(), normalized.size());
}

std::string lock_text(const SymbolsLock& lock) {
    std::string out = "# Written by anvil check --exe; anvil check without the game fails when it does not match\n"
                      "# symbols.toml. Commit it with symbols.toml.\n";
    out += "format = " + std::to_string(lock.format) + "\n";
    out += "tool = " + json_string(lock.tool) + "\n";
    out += "symbols_sha256 = " + json_string(lock.symbols_sha256) + "\n";
    for (const LockCheck& c : lock.checks) {
        if (lock.format != 1) out += "\n[[check]]\n";
        if (lock.format == 1) out += "exe_sha256 = " + json_string(c.exe_sha256) + "\n";
        out += "build = " + json_string(c.build) + "\n";
        if (lock.format != 1) out += "exe_sha256 = " + json_string(c.exe_sha256) + "\n";
        out += std::string("result = ") + (c.ok ? "\"ok\"" : "\"problems\"") + "\n";
    }
    return out;
}

LockResult parse_lock(std::string_view text) {
    LockResult result;
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    toml::table table;
    try {
        table = toml::parse(text);
    } catch (const toml::parse_error& e) {
        result.error = std::string(e.description());
        result.line = static_cast<uint32_t>(e.source().begin.line);
        return result;
    }
    auto fail = [&](const std::string& message, const toml::node* node) {
        result.error = message;
        result.line = node != nullptr ? static_cast<uint32_t>(node->source().begin.line) : 0;
        return result;
    };
    const auto format = table["format"].value_exact<int64_t>();
    const std::set<std::string_view>& keys = format == 2 ? kLockKeys2 : kLockKeys;
    for (const auto& [key, node] : table) {
        if (!keys.contains(key.str())) return fail("unknown key '" + std::string(key.str()) + "'", &node);
    }
    if (!format) return fail("missing 'format'", nullptr);
    if (*format != 1 && *format != 2) {
        return fail("format " + std::to_string(*format) + " is not supported by " + tool_name() + "; update anvil",
                    table.get("format"));
    }
    SymbolsLock lock;
    lock.format = static_cast<int>(*format);
    for (const auto& [key, out] : {std::pair{"tool", &lock.tool}, std::pair{"symbols_sha256", &lock.symbols_sha256}}) {
        const auto value = table[key].value_exact<std::string>();
        if (!value) return fail(std::string("missing or invalid '") + key + "'", table.get(key));
        *out = *value;
    }
    // A check: the top of a format 1 lock, or one [[check]] table of format 2.
    auto read_check = [&](const toml::table& t) -> bool {
        LockCheck c;
        for (const auto& [key, out] : {std::pair{"exe_sha256", &c.exe_sha256}, std::pair{"build", &c.build}}) {
            const auto value = t[key].value_exact<std::string>();
            if (!value) {
                fail(std::string("missing or invalid '") + key + "'", t.get(key) != nullptr ? t.get(key) : &t);
                return false;
            }
            *out = *value;
        }
        const auto outcome = t["result"].value_exact<std::string>();
        if (!outcome || (*outcome != "ok" && *outcome != "problems")) {
            fail("result must be \"ok\" or \"problems\"", t.get("result") != nullptr ? t.get("result") : &t);
            return false;
        }
        c.ok = *outcome == "ok";
        c.result_line = static_cast<uint32_t>(t.get("result")->source().begin.line);
        lock.checks.push_back(std::move(c));
        return true;
    };
    if (lock.format == 1) {
        if (!read_check(table)) return result;
    } else if (const auto* checks = table.get("check")) {
        const auto* list = checks->as_array();
        if (list == nullptr || !list->is_array_of_tables()) return fail("check must be [[check]] tables", checks);
        for (const auto& item : *list) {
            const auto& t = *item.as_table();
            for (const auto& [key, node] : t) {
                if (!kLockCheckKeys.contains(key.str())) return fail("unknown key 'check." + std::string(key.str()) + "'", &node);
            }
            if (!read_check(t)) return result;
        }
    }
    result.symbols_line = static_cast<uint32_t>(table.get("symbols_sha256")->source().begin.line);
    result.lock = std::move(lock);
    return result;
}

CheckReport check_report(const PluginCheck& check, const CheckOptions& options, const GameImage* game) {
    CheckReport report;
    report.with_exe = game != nullptr;
    if (game != nullptr) report.exe_name = game->exe_name;
    const std::string manifest_path = shown_path(options.plugin_dir, "plugin.toml");
    // The core's problems, at the paths as the author passed the folder.
    const auto take_problems = [&] {
        for (const PluginProblem& p : check.problems) {
            report.problems.push_back({shown_path(options.plugin_dir, utf8_path(p.file)), p.line, p.message});
        }
    };
    if (!check.skip.empty()) set_skip(report, check.skip);
    if (!check.manifest.manifest) {
        take_problems();
        report.exit_code = kExitProblems;
        return report;
    }
    report.manifest = check.manifest.manifest;
    const Manifest& m = *check.manifest.manifest;
    if (const std::string why = modules_range_warning(m); !why.empty()) report.warnings.push_back({manifest_path, 0, why});
    report.plugin = m.id;
    report.has_symbols = !m.symbols.empty();
    const auto cannot_read = [&](const std::string& path) {
        report.exit_code = kExitCannotCheck;
        report.cannot_check = "cannot read " + path;
        if (check.skip.code == "cannot_read") set_skip(report, i18n::Message("cannot_read", {path}));
        return report;
    };
    if (report.has_symbols) {
        const std::filesystem::path relative = utf8_path(m.symbols);
        const std::string symbols_path = shown_path(options.plugin_dir, relative);
        if (check.unreadable == generic_utf8(relative)) return cannot_read(symbols_path);
        if (check.symbols) {
            const SymbolFile& file = *check.symbols;
            report.build = file.build;
            report.builds = file.builds;
            report.symbols = file.symbols.size();
            // Names `anvil gen` refuses, in any language it writes, fail the build later.
            const GeneratedHeaders headers = generate_headers(file, generic_utf8(relative), true, true, true);
            if (!headers.error.empty()) {
                report.problems.push_back({symbols_path, headers.line, without_prefix(headers.error, "symbols.toml: ")});
            }
            if (game != nullptr) {
                report.exe_sha256 = game->exe_sha256;
                if (game->build_id != nullptr) report.exe_build = game->build_id;
                exe_checks(options, file, check, *game, symbols_path, report);
                if (report.exit_code == kExitCannotCheck) return report;
            } else {
                std::string text;
                if (!read_file(options.plugin_dir / relative, text)) return cannot_read(symbols_path);
                if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);  // saved by Notepad, as load_symbols allows
                check_lock(options, file, text, symbols_path, report);
            }
        }
    }
    dll_checks(options, m, check, report);
    // settings.toml: the loader skips a plugin whose declarations do not parse.
    if (!m.settings.empty()) {
        const std::filesystem::path relative = utf8_path(m.settings);
        const std::string settings_path = shown_path(options.plugin_dir, relative);
        if (check.unreadable == generic_utf8(relative)) return cannot_read(settings_path);
        report.has_settings = check.unreadable.empty();
        if (check.settings) {
            report.settings = check.settings->settings.size();
            const GeneratedHeaders headers =
                generate_settings_headers(*check.settings, generic_utf8(relative), true, true, true);
            if (!headers.error.empty()) {
                report.problems.push_back({settings_path, headers.line, without_prefix(headers.error, "settings.toml: ")});
            }
            module_settings_warnings(m, *check.settings, settings_path, report.warnings);
        }
    }
    take_problems();
    const SettingsFile* settings = check.settings ? &*check.settings : nullptr;
    if (const std::string key = module_settings_key(m, settings); !key.empty() && admits_older(m, kFirstWithModuleSettings)) {
        report.warnings.push_back(
            {manifest_path, 0, range_warning(m, "'" + key + "' (ADR 0013)", kFirstWithModuleSettings, key)});
    }
    for (const std::string& name : {std::string("plugin.toml"), m.symbols, m.settings}) {
        std::string text;
        if (name.empty() || !read_file(options.plugin_dir / utf8_path(name), text)) continue;
        if (const auto use = first_toml_1_1(text)) {
            report.warnings.push_back({shown_path(options.plugin_dir, utf8_path(name)), use->line,
                                       use->what + " is TOML 1.1: Anvil before 1.29.0 and the plugin catalog refuse the file"});
        }
    }
    // translations/ (design §5.4): once the texts they translate are known.
    if (options.translations && (m.settings.empty() || settings != nullptr)) {
        const std::vector<std::string> texts = plugin_texts(m, settings);
        for (const TranslationProblem& p :
             check_plugin_translations(options.plugin_dir, texts, options.complete_translations)) {
            Problem problem{shown_path(options.plugin_dir, utf8_path(p.file)), p.line, p.message};
            (p.error ? report.problems : report.warnings).push_back(std::move(problem));
        }
        std::error_code dir_ec;
        for (const auto& code : translation_codes()) {
            if (std::filesystem::is_regular_file(
                    options.plugin_dir / kTranslationsFolder / utf8_path(code + ".toml"), dir_ec) &&
                load_plugin_translation(options.plugin_dir, code).translation) {
                ++report.translations;
            }
        }
    }
    // In file order, so the output reads like a compiler's.
    const auto by_place = [](const Problem& a, const Problem& b) { return std::tie(a.file, a.line) < std::tie(b.file, b.line); };
    std::stable_sort(report.problems.begin(), report.problems.end(), by_place);
    std::stable_sort(report.warnings.begin(), report.warnings.end(), by_place);
    report.exit_code = report.problems.empty() ? kExitOk : kExitProblems;
    return report;
}

CheckReport check_plugin(const CheckOptions& options) {
    CheckReport report;
    report.with_exe = !options.exe.empty();
    if (report.with_exe) {
        const auto name = options.exe.filename().u8string();
        report.exe_name.assign(name.begin(), name.end());
    }
    const auto cannot = [&](const std::string& why) {
        report.exit_code = kExitCannotCheck;
        report.cannot_check = why;
        return report;
    };
    std::error_code ec;
    if (!std::filesystem::is_regular_file(options.plugin_dir / "plugin.toml", ec)) {
        return cannot("no plugin.toml in " + shown(options.plugin_dir));
    }
    if (report.with_exe && !std::filesystem::is_regular_file(options.exe, ec)) {
        return cannot("--exe: " + report.exe_name + " is not a file");
    }
    // The bytes are the game's code: never where the plugin's files are kept and shipped.
    if (!options.dump_bytes.empty() && lies_in(options.dump_bytes, options.plugin_dir)) {
        return cannot("--dump-bytes: " + shown(options.dump_bytes) +
                      " is inside the plugin folder, whose files go into Git and the plugin's zip; the file holds bytes "
                      "of eu4.exe, so write it outside the folder");
    }
    // Nor over the exe, a symbols.toml or anything else that is not an earlier dump.
    if (!options.dump_bytes.empty() && !dump_may_replace(options.dump_bytes)) {
        return cannot("--dump-bytes: " + shown(options.dump_bytes) +
                      " exists and is not a file that check --dump-bytes wrote, so it is not replaced; name a new "
                      "file");
    }
    // The exe is read only for a plugin with symbols.toml, which is what it checks.
    std::optional<FileImageReader> reader;
    GameImage game;
    const ManifestResult manifest = load_manifest(options.plugin_dir);
    const bool reads_exe = report.with_exe && manifest.manifest && !manifest.manifest->symbols.empty();
    if (reads_exe) {
        std::string error;
        reader = FileImageReader::load(options.exe, error);
        if (!reader) return cannot("cannot read " + report.exe_name + ": " + error);
        game.reader = &*reader;
        game.image = PeImage::parse(*reader, error);
        if (!game.image) return cannot(report.exe_name + ": " + error);
        game.exe_sha256 = sha256_file(options.exe);
        if (game.exe_sha256.empty()) return cannot("cannot hash " + report.exe_name);
        const auto& build_of = options.build_of ? options.build_of : known_build;
        game.build_id = build_of(game.exe_sha256);
        game.unknown_build = unknown_build_reason(options.exe.parent_path());
        game.exe_name = report.exe_name;
    }
    // --fill rewrites symbols.toml before the check reads it.
    std::vector<Problem> fill_notes, fill_problems;
    if (options.fill && manifest.manifest) {
        const std::filesystem::path relative = utf8_path(manifest.manifest->symbols);
        const std::string symbols_path = shown_path(options.plugin_dir, relative);
        std::string text;
        if (manifest.manifest->symbols.empty()) {
            fill_notes.push_back({shown_path(options.plugin_dir, "plugin.toml"), 0, "--fill: the plugin has no symbols.toml"});
        } else if (read_file(options.plugin_dir / relative, text)) {  // one it cannot read, the check reports
            const bool bom = text.starts_with("\xEF\xBB\xBF");
            if (bom) text.erase(0, 3);
            FillGame fill_game;
            if (reads_exe && game.build_id != nullptr) {
                fill_game = {game.reader, game.build_id, report.exe_name};
            } else if (reads_exe) {
                fill_notes.push_back({symbols_path, 0, "--fill: Anvil does not know the build of " + report.exe_name +
                                                           ", so no sha256 is read from it"});
            }
            FillResult filled = fill_symbols(text, symbols_path, fill_game.reader != nullptr ? &fill_game : nullptr);
            fill_problems = std::move(filled.problems);
            if (filled.changed && fill_problems.empty()) {
                std::string error;
                if (!write_file_atomic(options.plugin_dir / relative, (bom ? "\xEF\xBB\xBF" : "") + filled.text, error)) {
                    return cannot("--fill: cannot write " + symbols_path + ": " + error);
                }
            }
            fill_notes.insert(fill_notes.end(), filled.notes.begin(), filled.notes.end());
            if (!filled.changed && fill_problems.empty() && filled.notes.empty()) {
                fill_notes.push_back({symbols_path, 0, "--fill: nothing to fill"});
            }
        }
    }
    const PluginCheck check = check_plugin_folder(options.plugin_dir, game);
    CheckReport out = check_report(check, options, reads_exe ? &game : nullptr);
    out.with_exe = report.with_exe;
    out.exe_name = report.exe_name;
    if (out.manifest) {
        if (const std::string note = source_note(*out.manifest); !note.empty()) {
            out.notes.push_back({shown_path(options.plugin_dir, "plugin.toml"), 0, note});
        }
    }
    out.notes.insert(out.notes.end(), fill_notes.begin(), fill_notes.end());
    if (!fill_problems.empty()) {
        out.problems.insert(out.problems.end(), fill_problems.begin(), fill_problems.end());
        if (out.exit_code == kExitOk) out.exit_code = kExitProblems;
    }
    if (options.dump_bytes.empty() || out.exit_code == kExitCannotCheck) return out;
    if (!reads_exe || !check.symbols) {
        out.dump_skipped = "the plugin has no symbols.toml that parses";
    } else if (!game.build_id) {
        out.dump_skipped = "Anvil does not know the build of " + out.exe_name;
    } else if (!check.build_declared) {
        out.dump_skipped = "symbols.toml does not declare the build of " + out.exe_name;
    } else {
        const std::string text =
            dump_bytes_text(*check.symbols, check.verification, *game.reader, out.plugin, game.exe_sha256, out.dumped);
        std::string error;
        if (!write_file_atomic(options.dump_bytes, text, error)) {
            out.exit_code = kExitCannotCheck;
            out.cannot_check = "--dump-bytes: cannot write " + shown(options.dump_bytes) + ": " + error;
            return out;
        }
        out.dump_file = shown(options.dump_bytes);
        if (const std::filesystem::path tree = git_work_tree(options.dump_bytes); !tree.empty()) {
            out.warnings.push_back({out.dump_file, 0, "lies in the Git work tree " + shown(tree) +
                                                          ": it holds bytes of eu4.exe, so make sure Git ignores it, "
                                                          "or keep it outside the work tree"});
        }
    }
    return out;
}

std::string report_json(const CheckReport& report, const std::string& pad, const std::string& folder,
                        const std::string& status, const JsonMembers& extra) {
    const bool nested = !folder.empty();
    const std::string in = pad + "  ";  // members of the object
    const char* result = report.exit_code == kExitCannotCheck ? "cannot-check"
                         : report.problems.empty()              ? "ok"
                                                                : "problems";
    std::string out = "{\n";
    if (nested) {
        out += in + "\"folder\": " + json_string(folder) + ",\n";
        if (!status.empty()) out += in + "\"status\": " + json_string(status) + ",\n";
    } else {
        out += in + "\"tool\": " + json_string(tool_name()) + ",\n";
    }
    out += in + "\"result\": \"" + result + "\",\n";
    out += in + "\"exit_code\": " + std::to_string(report.exit_code) + ",\n";
    if (!report.cannot_check.empty()) out += in + "\"cannot_check\": " + json_string(report.cannot_check) + ",\n";
    out += in + "\"plugin\": " + (report.plugin.empty() ? std::string("null") : json_string(report.plugin)) + ",\n";
    if (report.has_symbols) {
        out += in + "\"build\": " + json_string(report.build) + ",\n";
        out += in + "\"builds\": [";
        for (size_t i = 0; i < report.builds.size(); ++i) out += (i == 0 ? "" : ", ") + json_string(report.builds[i]);
        out += "],\n";
        out += in + "\"symbols\": " + std::to_string(report.symbols) + ",\n";
        if (report.with_exe) {
            out += in + "\"absent\": [";
            for (size_t i = 0; i < report.absent.size(); ++i) out += (i == 0 ? "" : ", ") + json_string(report.absent[i]);
            out += "],\n";
        }
    }
    if (report.has_settings) out += in + "\"settings\": " + std::to_string(report.settings) + ",\n";
    if (report.manifest && !report.manifest->modules.empty()) {
        const auto allow = [](Allow a) { return a == Allow::OptIn ? std::string("\"opt-in\"") : std::string("false"); };
        out += in + "\"modules\": [";
        const auto& modules = report.manifest->modules;
        for (size_t i = 0; i < modules.size(); ++i) {
            const Module& mod = modules[i];
            out += std::string(i == 0 ? "\n" : ",\n") + in + "  {\"id\": " + json_string(mod.id) +
                   ", \"name\": " + json_string(mod.name) +
                   ", \"affects_gameplay\": " + (mod.affects_gameplay ? "true" : "false") +
                   ", \"allow_ironman\": " + allow(mod.allow_ironman) +
                   ", \"allow_multiplayer\": " + allow(mod.allow_multiplayer) +
                   ", \"default\": " + (mod.enabled_by_default ? "true" : "false") + "}";
        }
        out += "\n" + in + "],\n";
    }
    if (report.with_exe && !report.exe_sha256.empty()) {
        out += in + "\"exe\": {\"sha256\": " + json_string(report.exe_sha256) + ", \"build\": " +
               (report.exe_build.empty() ? std::string("null") : json_string(report.exe_build)) + "},\n";
    }
    if (!report.lock.empty()) out += in + "\"lock\": " + json_string(report.lock) + ",\n";
    if (!report.dump_file.empty()) {
        out += in + "\"dump_bytes\": {\"file\": " + json_string(report.dump_file) + ", \"symbols\": " +
               std::to_string(report.dumped) + "},\n";
    } else if (!report.dump_skipped.empty()) {
        out += in + "\"dump_bytes\": {\"file\": null, \"skipped\": " + json_string(report.dump_skipped) + "},\n";
    }
    out += in + "\"problems\": [";
    for (size_t i = 0; i < report.problems.size(); ++i) {
        const Problem& p = report.problems[i];
        out += std::string(i == 0 ? "\n" : ",\n") + in + "  {\"file\": " + json_string(p.file) +
               ", \"line\": " + std::to_string(p.line) + ", \"message\": " + json_string(p.message) + "}";
    }
    out += report.problems.empty() ? "]" : "\n" + in + "]";
    const auto problem_list = [&](const char* key, const std::vector<Problem>& list) {
        out += ",\n" + in + "\"" + key + "\": [";
        for (size_t i = 0; i < list.size(); ++i) {
            const Problem& p = list[i];
            out += std::string(i == 0 ? "\n" : ",\n") + in + "  {\"file\": " + json_string(p.file) +
                   ", \"line\": " + std::to_string(p.line) + ", \"message\": " + json_string(p.message) + "}";
        }
        out += list.empty() ? "]" : "\n" + in + "]";
    };
    if (!report.warnings.empty() || report.translations != 0) {
        out += ",\n" + in + "\"translations\": " + std::to_string(report.translations);
        problem_list("warnings", report.warnings);
    }
    if (!report.notes.empty()) problem_list("notes", report.notes);
    for (const auto& [key, value] : extra) out += ",\n" + in + json_string(key) + ": " + value;
    return out + "\n" + pad + "}";
}

std::string problem_lines(const std::vector<Problem>& problems, Format format, const char* level) {
    std::string out;
    for (const Problem& p : problems) {
        if (format == Format::Github) {
            out += std::string("::") + level + " file=" + github_escape(p.file, true);
            if (p.line != 0) out += ",line=" + std::to_string(p.line);
            out += ",title=anvil check::" + github_escape(p.message, false) + "\n";
        } else {
            out += p.file + (p.line != 0 ? ":" + std::to_string(p.line) : "") + ": " + level + ": " + p.message + "\n";
        }
    }
    return out;
}

std::string report_summary(const CheckReport& report) {
    std::string summary = report.plugin.empty() ? std::string("plugin") : report.plugin;
    if (!report.has_symbols && !report.plugin.empty()) {
        summary += ": no symbols.toml (runs on every game build)";
    } else if (report.has_symbols) {
        std::string builds;
        for (const auto& b : report.builds) builds += (builds.empty() ? "" : ", ") + b;
        summary += ": " + std::to_string(report.symbols) + " symbol(s) for " + (builds.empty() ? report.build : builds);
        if (report.with_exe) {
            summary += ", checked against " + report.exe_name + " (" +
                       (report.exe_build.empty() ? std::string("unknown build") : report.exe_build) + ")";
            if (!report.absent.empty()) {
                std::string names;
                for (const auto& n : report.absent) names += (names.empty() ? "" : ", ") + n;
                summary += "; absent on " + report.build + ": " + names;
            }
        }
        if (!report.lock.empty()) summary += "; " + std::string(kLockFile) + " " + report.lock;
    }
    if (!report.dump_file.empty()) {
        summary += "; bytes of " + std::to_string(report.dumped) + " symbol(s) written to " + report.dump_file +
                   " (keep it out of Git)";
    } else if (!report.dump_skipped.empty()) {
        summary += "; nothing written to --dump-bytes: " + report.dump_skipped;
    }
    if (report.has_settings) summary += "; " + std::to_string(report.settings) + " setting(s)";
    if (report.manifest && !report.manifest->modules.empty()) {
        summary += "; " + std::to_string(report.manifest->modules.size()) + " module(s)";
    }
    if (report.translations != 0) summary += "; " + std::to_string(report.translations) + " translation(s)";
    summary += report.problems.empty() ? ": OK" : ": " + std::to_string(report.problems.size()) + " problem(s)";
    if (!report.warnings.empty()) summary += ", " + std::to_string(report.warnings.size()) + " warning(s)";
    return summary;
}

std::string source_note(const Manifest& manifest) {
    if (trusted::declares_source(manifest.repository)) return {};
    const std::string why = manifest.repository.empty() ? "plugin.toml names no repository"
                                                        : "repository is not an https:// address";
    return why + ", so players see \"No source code\" when they approve or install the plugin; set repository to "
                 "the https:// address of its source (#643)";
}

std::string format_report(const CheckReport& report, Format format) {
    if (format == Format::Json) return report_json(report) + "\n";

    std::string out = problem_lines(report.problems, format, "error") + problem_lines(report.warnings, format, "warning") +
                      problem_lines(report.notes, format, format == Format::Github ? "notice" : "note");
    if (report.exit_code == kExitCannotCheck) {
        out += format == Format::Github ? "::error title=anvil check::" + github_escape(report.cannot_check, false) + "\n"
                                        : "error: cannot check: " + report.cannot_check + "\n";
        return out;
    }
    if (format == Format::Text) out += module_lines(report);
    return out + report_summary(report) + "\n";
}

}  // namespace anvil::cli
