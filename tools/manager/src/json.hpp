#pragma once

// The JSON value and reader live in anvil_core (src/core/json.hpp), which the
// team's list reader shares; the Manager keeps its own names for them.
#include "core/json.hpp"

namespace anvil::manager {

using anvil::Json;
using anvil::parse_json;
using anvil::write_json;

}  // namespace anvil::manager
