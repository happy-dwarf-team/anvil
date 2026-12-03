#pragma once

#include "cli/check.hpp"
#include "core/pe_image.hpp"

#include <string>
#include <vector>

namespace anvil::cli {

// The game an `anvil check --fill` reads: its image and the build Anvil knows it as.
struct FillGame {
    const ImageReader* reader = nullptr;
    std::string build;     // the build id of eu4.exe
    std::string exe_name;  // for messages
};

// What `anvil check --fill` does to symbols.toml before it is checked
// (ADR 0003, design §16).
struct FillResult {
    bool changed = false;
    std::string text;               // symbols.toml after the fill; the input when nothing changed
    std::vector<Problem> notes;     // each key written, at its line in the input
    std::vector<Problem> problems;  // nothing is written when there is one
};

// Writes symbols.toml in the digest form without anyone copying the game's
// bytes: every `bytes` becomes `sha256`, `size` and `any` (needs no game, as
// tools/symbols-to-digest.py did); with `game`, a placement of its build that
// gives `rva` and `size` but no pattern gets the `sha256` of those bytes of
// eu4.exe (`any` offsets read as 0), and a `bytes` of its build is compared
// with eu4.exe first. A value gets `is` when its bytes are known in every
// build the symbol is in and give the same number. Comments and layout stay.
// A file that does not parse is left alone: the check reports it.
FillResult fill_symbols(const std::string& text, const std::string& file, const FillGame* game);

}  // namespace anvil::cli
