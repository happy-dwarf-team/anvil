#pragma once

#include "cli/check.hpp"

#include <anvil/anvil_plugin.h>

#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::cli {

// `anvil load-test <plugin-dir>` (design §16): one start of the game's loader
// without the game. The plugin folders go into a temporary anvil/plugins; the
// start plan decides what loads, as at a real start; each plugin's
// symbols.toml is verified against the image, and its anvil_plugin_load runs
// with the real host table, change registry and event bus. Nothing of the
// game runs: the image is mapped, never started.
struct LoadTestOptions {
    std::filesystem::path plugin_dir;
    // --with: more plugin folders at the same start (the plugins it requires).
    std::vector<std::filesystem::path> with;
    // --exe: eu4.exe mapped at a base of its own, relocated and with its
    // System32 imports bound, as Windows loads it; its build is the one Anvil
    // knows it as. Empty: a synthetic image laid out from the plugins'
    // symbols.toml (code symbols filled with NOPs, a 5-byte site with a
    // `call`, values, pointer slots and exports written), whose digests
    // replace those of the copies' symbols.toml.
    std::filesystem::path exe;
    // Synthetic: the build to lay out; empty: the first of the tested plugin's symbols.toml.
    std::string build;
    bool all_modules = false;  // --all-modules: every declared module on, whatever its default
    bool strict = false;       // --strict: a warning a plugin logs fails the test, as an error does
    // The build id of an eu4.exe by its SHA-256; empty: the table compiled into Anvil.
    std::function<const char*(std::string_view sha256)> build_of;
};

struct LoadTestPlugin {
    std::string id;
    std::string folder;   // as the author passed it
    std::string outcome;  // "loaded", "failed", "skipped", "disabled"
    std::string reason;   // why it did not load
    size_t symbols = 0;   // verified
    std::vector<std::string> modules;  // "<plugin>.<module>: on" or ": off"
    std::vector<std::string> changes;  // what it holds once loaded, as the change registry names them
};

struct LoadTestLine {
    std::string source;  // a plugin or module, or "anvil"
    AnvilLogLevel level = ANVIL_LOG_INFO;
    std::string message;
};

struct LoadTestReport {
    int exit_code = kExitOk;  // 1: a plugin did not load, or logged an error (a warning with --strict)
    std::string cannot_test;  // why, with kExitCannotCheck
    std::string image;        // what the plugins were loaded against
    std::vector<LoadTestPlugin> plugins;  // in load order, then the ones that did not load
    std::vector<LoadTestLine> log;
    std::vector<std::string> notes;
};

LoadTestReport load_test(const LoadTestOptions& options);
std::string format_load_test(const LoadTestReport& report, Format format);

}  // namespace anvil::cli
