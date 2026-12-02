#pragma once

#include "pe_image.hpp"
#include "symbols.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil {

// The constant `anvil gen` compiles into a plugin for a value (SYMVAL_*,
// sym::<symbol>.<value>, <SYMBOL>_<VALUE>): `is` for a digest, the integer in
// the declared bytes, or for rip_relative the RVA they address, when every
// build the symbol is in gives the same one. nullopt when gen writes none (an
// export's rip_relative value, builds that differ, a digest without `is`);
// then `error` (when given) is set if the value addresses an RVA outside any
// image, which gen refuses.
std::optional<uint64_t> value_constant(const Symbol& symbol, const SymbolValue& value, std::string* error = nullptr);

// The symbols fingerprint binds a plugin's DLL to the symbols.toml it was
// built from (design §5.2). It covers what the generated headers compile into
// the plugin and verification vouches for: each symbol's name and kind in
// declaration order (its AnvilSymbol id is its position) and each value's
// name and constant. Addresses, bytes, digests, builds and `absent` are left
// out, so a port to another build that keeps every constant keeps the DLL.
// The text is "anvil-symbols-1:<count>:<SHA-256, upper-case hex>".
std::string symbols_fingerprint(const std::vector<const Symbol*>& symbols);
std::string symbols_fingerprint(const SymbolFile& file);

// The name of the DLL's export: a NUL-terminated string with the fingerprint
// of the list its generated headers came from.
inline constexpr const char* kSymbolsFingerprintExport = "anvil_symbols_fingerprint";
// The longest text read from the export, its NUL included.
inline constexpr size_t kSymbolsFingerprintMax = 128;

struct FingerprintRead {
    bool found = false;  // the image exports it
    std::string text;    // the fingerprint, when found and readable
    std::string error;   // why it cannot be read: a forwarded export, no NUL in reach, a damaged table
};

// Reads the export from a plugin DLL, mapped (the loader) or as a file (anvil
// check). No export: found false and no error (an SDK before 1.29, or code
// that never includes a generated header).
FingerprintRead read_symbols_fingerprint(const PeImage& dll);

// The symbol count a fingerprint states; nullopt for a text of another form.
std::optional<uint32_t> fingerprint_count(std::string_view text);

// Why a DLL is refused for its fingerprint (English, for anvil.log and anvil
// check): what the DLL and symbols.toml state, and what to do.
std::string fingerprint_mismatch(std::string_view dll, std::string_view expected);

}  // namespace anvil
