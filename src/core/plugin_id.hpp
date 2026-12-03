#pragma once

#include <string_view>

namespace anvil {

// A plugin id: 1 to 64 lower-case letters, digits and '-', not at either end,
// and not a device name of Windows (design §5).
bool is_valid_plugin_id(std::string_view id);

// The id no plugin may take: "anvil", whose data folder (anvil/data/anvil)
// holds Anvil's own files (approved copies, the start records, the Manager's
// files). It is still a valid id where an id only names something, such as an
// entry of trust.toml.
bool is_reserved_plugin_id(std::string_view id);

}  // namespace anvil
