// The one thing the TOML parser does not tell: whether a file is TOML 1.0.
// Anvil 1.29.0 and later read TOML 1.1 too; older ones, catalog/update.py and
// Python's tomllib refuse it.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace anvil::cli {

struct Toml11Use {
    uint32_t line = 0;  // 1-based
    std::string what;
};

// The first piece of syntax in `text` that only TOML 1.1 has; nullopt for
// TOML 1.0. `text` parses as TOML 1.1.
std::optional<Toml11Use> first_toml_1_1(std::string_view text);

}  // namespace anvil::cli
