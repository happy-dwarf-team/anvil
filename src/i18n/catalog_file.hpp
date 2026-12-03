// The data files of Anvil's own translations (design §15):
// src/i18n/translations/<code>.toml, one per language, in the format of the
// plugin translations (design §5.4, ADR 0010) with a review status per entry.
// anvil_i18n_gen compiles each file into a table of the binaries at build
// time (catalog_gen.cpp), so the overlay and the Manager read no file to speak
// the player's language; anvil_i18n_tests reads the files to report what is
// missing, stale or still a draft.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::i18n {

enum class Review { Draft, Checked };

struct CatalogEntry {
    std::string english;     // the key: the English words the sources mark
    std::string translated;  // this language's words
    Review status = Review::Draft;
    uint32_t line = 0;
};

struct CatalogFile {
    Review status = Review::Draft;     // the file's `status`, the default of its entries
    std::vector<CatalogEntry> entries;  // sorted by the English, each key once
};

struct CatalogFileResult {
    std::optional<CatalogFile> file;
    std::string error;
    uint32_t line = 0;  // the line the error is about; 0 = the whole file
};

// Parses one file:
//
//     status = "draft"                                # or "checked": the default of the entries
//     [text]
//     "Cancel" = "Anuluj"                             # has the file's status
//     "Close" = { text = "Zamknij", status = "checked" }
//
// Unknown keys, a missing or unknown status, a value that is neither a string
// nor such a table, an empty text or translation and a NUL are errors.
CatalogFileResult parse_catalog_file(std::string_view text);
CatalogFileResult load_catalog_file(const std::filesystem::path& file);

// What a file lacks and keeps against the texts the sources mark (`keys`):
// `missing` shows in English, `stale` no source uses any more (its English
// words changed or the text went). Both sorted. Neither fails a build: a
// feature pull request changes the English only, and the translations follow.
struct CatalogCheck {
    std::vector<std::string> missing;
    std::vector<std::string> stale;
};
CatalogCheck check_catalog(const CatalogFile& file, const std::set<std::string>& keys);

// The C++ source of one language's table (`symbol` and `symbol`Size, the
// declarations of translate.cpp), as anvil_i18n_gen writes it.
std::string catalog_source(const CatalogFile& file, std::string_view symbol, std::string_view from);

}  // namespace anvil::i18n
