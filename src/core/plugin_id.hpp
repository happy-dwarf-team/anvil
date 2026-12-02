#pragma once

#include <string_view>

namespace anvil {

// A plugin id: 1 to 64 lower-case letters, digits and '-', not at either end,
// and not a device name of Windows (design §5).
bool is_valid_plugin_id(std::string_view id);

}  // namespace anvil
