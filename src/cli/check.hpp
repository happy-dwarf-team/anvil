#pragma once

#include "core/manifest.hpp"
#include "core/plugin_check.hpp"
#include "i18n/message.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace anvil::cli {

// Exit codes (design §16).
inline constexpr int kExitOk = 0;
inline constexpr int kExitProblems = 1;
inline constexpr int kExitCannotCheck = 2;

enum class Format { Text, Json, Github };

std::optional<Format> parse_format(std::string_view text);

// A problem in one of the plugin's files. `file` is the path as the author
// passed it (the plugin folder joined with the file name), `line` is 1-based
// or 0 for the whole file.
struct Problem {
    std::string file;
    uint32_t line = 0;
    std::string message;
};

struct CheckOptions {
    std::filesystem::path plugin_dir;
    std::filesystem::path exe;  // empty: no --exe, check symbols.lock instead
    // With an exe: write symbols.lock. check --game leaves the installed plugins alone.
    bool write_lock = true;
    // The build id of an eu4.exe by its SHA-256 (upper-case hex), or nullptr
    // when the build is unknown. Empty: the table compiled into Anvil.
    std::function<const char*(std::string_view sha256)> build_of;
    // translations/ (design §5.4): checked only for a plugin folder of its
    // own; check --game leaves them out, since the loader never skips a
    // plugin for them. `complete_translations`: a missing translation is an
    // error, not a warning (--complete-translations).
    bool translations = true;
    bool complete_translations = false;
    // --dump-bytes: with an exe, write the bytes at each symbol that verified
    // and states a pattern (`bytes` or `sha256`) to this file, for the author's
    // own copy (porting, a local `bytes` form). Refused inside the plugin folder
    // and over a file an earlier dump did not write; empty: nothing is written.
    std::filesystem::path dump_bytes;
    // --fill (ADR 0003): before the check, rewrite symbols.toml in the digest
    // form (fill_symbols): every `bytes` as sha256, size and any, and with an
    // exe of a build it declares, the sha256 of each placement that gives rva
    // and size only, and a value's `is`. Nothing is written when the fill has
    // a problem; each key written is a note.
    bool fill = false;
};

// A verified `memory = "code"` symbol with declared bytes: [rva, rva + size).
struct CodeRange {
    std::string symbol;
    uint32_t line = 0;  // of the symbol in symbols.toml
    uint32_t rva = 0;
    uint32_t size = 0;
    bool changed = true;  // false: `changes` in symbols.toml leaves the symbol out
};

struct CheckReport {
    int exit_code = kExitOk;
    std::string cannot_check;  // why, with kExitCannotCheck
    std::string plugin;        // the plugin id, once plugin.toml parsed
    std::optional<Manifest> manifest;
    // Why the loader skips the plugin on its own account (a broken plugin.toml or
    // symbols.toml, a build or symbol that does not match the exe), in the
    // loader's words; empty = it passes. Only problems the loader acts on count:
    // instruction boundaries are checked by anvil only.
    std::string skip_reason;
    i18n::Message skip_why;  // skip_reason by code, for the player's language (#158)
    std::vector<CodeRange> code_ranges;  // with an exe, in declaration order
    bool has_symbols = false;
    std::string build;         // the build checked: the exe's, if symbols.toml declares it, else its first
    std::vector<std::string> builds;  // symbols.toml `build` or `builds`
    std::vector<std::string> absent;  // with an exe: the symbols `absent` on the build checked
    size_t symbols = 0;
    bool has_settings = false;  // plugin.toml names a settings.toml that could be read
    size_t settings = 0;        // declared settings, once settings.toml parsed
    bool with_exe = false;
    std::string exe_name;      // the --exe file name
    std::string exe_sha256;
    std::string exe_build;     // empty: not a known build
    std::string lock;          // symbols.lock: "written", "unchanged", "matches" or empty
    // --dump-bytes: the file as the author named it, once written, and how
    // many symbols' bytes it holds; `dump_skipped` says why nothing was written.
    std::string dump_file;
    size_t dumped = 0;
    std::string dump_skipped;
    std::vector<Problem> problems;
    // What does not fail the check: a text of the plugin without a
    // translation (without --complete-translations).
    std::vector<Problem> warnings;
    // What the author should know and that is no problem at all: plugin.toml
    // names no https:// repository, so players read "No source code" (#643).
    // Only `anvil check <plugin-dir>` adds them.
    std::vector<Problem> notes;
    size_t translations = 0;  // files in translations/ that parsed
};

// `anvil check <plugin-dir> [--exe <eu4.exe>]` (design §16): the strict
// plugin.toml, symbols.toml and settings.toml schemas (the loader's parsers)
// and the names `anvil gen` refuses (generate_headers, generate_settings_headers,
// every language); with an exe the
// build, every symbol (verify_symbols) and instruction boundaries, then
// writes symbols.lock; without one, that symbols.lock matches symbols.toml.
CheckReport check_plugin(const CheckOptions& options);

// The text --dump-bytes writes: a header that says the file holds eu4.exe's
// code and stays out of Git, `build`, then one [symbol.<name>] table per
// symbol of `file` (its build selected) that verified and has bytes, with its
// rva and `bytes` as read through `reader`, "??" at its `any` offsets and at
// the bytes of addresses the game's loader relocates (they differ at every start).
// `count` is the number of symbols written.
std::string dump_bytes_text(const SymbolFile& file, const SymbolVerification& verification, const ImageReader& reader,
                            const std::string& plugin, const std::string& exe_sha256, size_t& count);

// The report of the core's check of a plugin folder (check_plugin_folder,
// ADR 0014) with the checks anvil check adds for authors: the names anvil gen
// refuses, instruction boundaries, symbols.lock (written with an exe when
// options.write_lock, else compared), module and range warnings and, when
// options.translations, translations/. `game` is what the check ran against;
// null without an exe. options.plugin_dir names the folder as the author
// passed it; options.exe is not read.
CheckReport check_report(const PluginCheck& check, const CheckOptions& options, const GameImage* game);

std::string format_report(const CheckReport& report, Format format);

// The note `anvil check <plugin-dir>` adds when plugin.toml declares no source
// (no `repository`, or one that is not https://); "" when it does.
std::string source_note(const Manifest& manifest);

// The report as a JSON object, each line prefixed with `pad` (not the first).
// With a `folder` it is one entry of anvil check --game: it names the folder
// and, if given, its `status`, and leaves out the tool. `extra` members
// (a key and its JSON value) come last.
using JsonMembers = std::vector<std::pair<std::string, std::string>>;
std::string report_json(const CheckReport& report, const std::string& pad = {}, const std::string& folder = {},
                        const std::string& status = {}, const JsonMembers& extra = {});

// One line per problem as `file:line: <level>: message` or a GitHub workflow command.
std::string problem_lines(const std::vector<Problem>& problems, Format format, const char* level);
// "<plugin>: 3 symbol(s) for <build>, ...: OK"
std::string report_summary(const CheckReport& report);

std::string tool_name();  // "anvil <version>"
std::string json_string(std::string_view text);
// GitHub workflow commands: data escapes %, CR and LF; properties also : and ,.
std::string github_escape(std::string_view text, bool property);

// One anvil check --exe of symbols.lock.
struct LockCheck {
    std::string exe_sha256;    // of the eu4.exe it was checked against
    std::string build;         // that eu4.exe's build id ("unknown" from an older Anvil)
    bool ok = false;           // result = "ok" | "problems"
    uint32_t result_line = 0;  // of `result`, when parsed
};

// symbols.lock (design §16), next to plugin.toml. Format 1, for a symbols.toml
// with `build`, holds one check at the top; format 2, for one with `builds`,
// one [[check]] per build checked, in the order of `builds`.
struct SymbolsLock {
    int format = 1;
    std::string tool;            // "anvil <version>" that wrote it
    std::string symbols_sha256;  // symbols_digest() of symbols.toml
    std::vector<LockCheck> checks;
};

inline constexpr const char* kLockFile = "symbols.lock";

// SHA-256 of symbols.toml with a UTF-8 BOM removed and CRLF read as LF, so a
// checkout with other line endings (git autocrlf) gives the same digest.
std::string symbols_digest(std::string_view text);
std::string lock_text(const SymbolsLock& lock);

struct LockResult {
    std::optional<SymbolsLock> lock;
    std::string error;
    uint32_t line = 0;
    uint32_t symbols_line = 0;  // of symbols_sha256
};
LockResult parse_lock(std::string_view text);

}  // namespace anvil::cli
