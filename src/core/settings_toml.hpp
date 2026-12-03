// The TOML reading that settings.cpp and player_state.cpp share. Internal to
// the core: it includes toml++, which no public header of the core does.
#pragma once

#include "settings.hpp"

#include <toml++/toml.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace anvil::detail {

struct Entry {
    std::string key;
    const toml::node* node;
    uint32_t line;  // of the key
};

// Table entries in the order they appear in the file (toml::table is sorted by key).
std::vector<Entry> in_file_order(const toml::table& table);

// A value of the setting from TOML, of its type and inside its limits;
// nullopt with `error` ("budget_mb must be an integer", "budget_mb: 9 is
// below the minimum 64"), as parse_player_settings words it.
std::optional<SettingValue> setting_from_toml(const Setting& setting, const toml::node& node, std::string& error);

}  // namespace anvil::detail
