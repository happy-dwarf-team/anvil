#pragma once

#include "manifest.hpp"

#include "i18n/message.hpp"
#include <anvil/anvil_plugin.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace anvil {

// anvil/anvil.toml (design §11). Every key is optional; a missing file gives
// the defaults. A file that does not parse, or whose `enabled` or a list has
// the wrong type, is read as a whole as broken: `error` says why (and on which
// `line`) while the other fields keep their defaults, and no plugin loads at
// that start (K3, #537): its lists are unknown, so a plugin the player turned
// off must not load again. A key the file does not have and a `log_level`,
// `profile` or `trusted_list` it does not understand are read as the default
// and kept in `warnings`, with the nearest known name: the loader logs them
// (the overlay lists the start's warnings), the Manager shows them above its
// plugins, and `anvil check --game` reports them as warnings of the file.
struct AnvilSettings {
    bool enabled = true;
    std::vector<std::string> disabled_plugins;
    AnvilLogLevel log_level = ANVIL_LOG_INFO;
    bool profile = false;  // count calls per change, reported at exit (design §17)
    // Plugins the player allows in ironman / multiplayer sessions (design §13);
    // only plugins whose plugin.toml offers "opt-in" for that mode can use it.
    std::vector<std::string> allow_ironman;
    std::vector<std::string> allow_multiplayer;
    // Modules by "<plugin>.<module>" (ADR 0011): turned on although their
    // `default` is false, and turned off. At the next start.
    std::vector<std::string> enabled_modules;
    std::vector<std::string> disabled_modules;
    // Approve from the team's list (ADR 0016 point 23): read for the Manager,
    // the overlay and anvil check; the loader and the start plan never act on it.
    bool trusted_list = false;
    std::string error;
    uint32_t line = 0;
    // What was read as the default instead (empty with `error`).
    struct Warning {
        uint32_t line = 0;
        std::string text;  // e.g. "unknown key 'disabled_plugin' (did you mean 'disabled_plugins'?); ignored"
    };
    std::vector<Warning> warnings;
};

AnvilSettings read_anvil_settings(const std::filesystem::path& file);

// Whether module `key` ("<plugin>.<module>") is on at this start: listed in
// disabled_modules is off, listed in enabled_modules is on, otherwise its
// plugin.toml `default`. disabled_modules wins over enabled_modules.
bool module_enabled(const AnvilSettings& settings, const std::string& key, bool enabled_by_default);

// The plugin folders of anvil/plugins in the order the loader discovers them:
// every sub-folder except dot folders (.staged, ADR 0026 spec §7), sorted by
// path. A missing folder gives none.
std::vector<std::filesystem::path> plugin_folders(const std::filesystem::path& plugins_dir);

// Empty when the plugin's entry DLL is in its folder, otherwise why the
// loader skips the plugin.
i18n::Message missing_entry_reason(const Manifest& manifest);

}  // namespace anvil
