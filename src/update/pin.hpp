#pragma once

// The pinned Anvil release, catalog/anvil.json (ADR 0026 point 11,
// docs/spec/versioned-install-v1.md §5): what it says, the checks that make it
// valid, and how it is fetched from main and verified (ADR 0021 envelope).
#include "core/catalog_signature.hpp"
#include "update/fetch.hpp"
#include "update/outcome.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil::update {

inline constexpr int64_t kPinSchema = 1;
// A package or AnvilManager.exe: 1 byte to 256 MB (spec §5).
inline constexpr uint64_t kMaxArtifactBytes = 256ull << 20;
// "What's new": per language at most 20 lines of 1 to 300 characters (spec §5).
inline constexpr size_t kMaxNotes = 20;
inline constexpr size_t kMaxNoteChars = 300;
// anvil.json or its envelope; anything larger is not one.
inline constexpr uint64_t kMaxPinBytes = 1ull << 20;

inline constexpr const char* kPackageAsset = "anvil-windows-x64.zip";
inline constexpr const char* kManagerAsset = "AnvilManager.exe";

// One file the pin names: the package or AnvilManager.exe.
struct Artifact {
    std::string url;           // https://dl.happydwarf.dev/anvil/<version>/<asset>
    std::string fallback_url;  // https://github.com/happy-dwarf-team/anvil/releases/download/<tag>/<asset>
    uint64_t size = 0;         // 1 to kMaxArtifactBytes
    std::string sha256;        // 64 lower-case hex
};

struct Pin {
    std::string version;  // SemVer, a valid version folder name
    std::string tag;      // "v" + version
    Artifact package;     // anvil-windows-x64.zip
    Artifact manager;     // AnvilManager.exe
    uint32_t min_loader_abi = 0;  // the package manifest's core_min_loader_abi
    // "What's new" by language code: "en" always, the others of
    // src/i18n/translations/ when the pin has them. Codes this Anvil does not
    // know are passed by, so a pin with a newer language stays readable.
    std::map<std::string, std::vector<std::string>> notes;
    std::string published;  // YYYY-MM-DD, "" when absent
};

// The language codes a pin's notes may have (spec §5).
bool known_notes_language(std::string_view code);

// The notes in `language`, or in "en" when the pin has none (or an empty list) in it.
const std::vector<std::string>& notes_for(const Pin& pin, std::string_view language);

// anvil.json's text. A valid pin; nullopt with `error` (naming the member) when
// it is not one: schema 1, `anvil` with version, tag, package, manager,
// min_loader_abi and notes, URLs exactly as spec §5 says, sizes, hashes,
// notes within their limits. `"anvil": null` pins nothing: nullopt with
// `error` empty and `*no_pin` set (when given). Unknown members are passed by.
std::optional<Pin> parse_pin(std::string_view json, std::string& error, bool* no_pin = nullptr);

// anvil.json's top-level `withdrawn` (ADR 0026 point 17): the stable SemVer versions it lists, in its order. An
// entry that is not one is passed by (catalog/update.py refuses it), and so is a file without the list.
std::vector<std::string> parse_withdrawn(std::string_view json);

// Whether `version` is in `withdrawn`.
bool is_withdrawn(const std::vector<std::string>& withdrawn, std::string_view version);

// "" when `url` is exactly where the pin may name `asset` of `version`/`tag`:
// https://dl.happydwarf.dev/anvil/<version>/<asset> (primary) or
// https://github.com/happy-dwarf-team/anvil/releases/download/<tag>/<asset>;
// else why not.
std::string check_artifact_url(std::string_view url, bool primary, std::string_view version, std::string_view tag,
                               std::string_view asset);

// The pin is a newer version than `installed` (SemVer order) and not
// `declined` (pass "" for a check the player started, spec §8). A lower pin (a withdrawn
// release) is never newer: updaters never downgrade.
bool pin_is_newer(const Pin& pin, std::string_view installed, std::string_view declined = {});

// How much a caller trusts the pin it reads (ADR 0026 point 13).
enum class PinTrust {
    // `auto`: only from an envelope whose signature by a key of this build
    // verifies; unavailable while the build knows no key.
    Signed,
    // `notify`'s Update now and the Manager: the pin from main as plugin pins
    // are read today (trusted::check_fetched): the envelope when the build
    // knows keys (verified, no fallback), the plain anvil.json otherwise.
    FromMain,
};

// error: Offline (no answer), PinInvalid (an HTTP error, or not a valid pin),
// PinUnsigned (the signature check refused it, or Signed without a key),
// Cancelled. ok() with no `pin` when the file pins nothing.
struct PinFetch : Outcome {
    std::optional<Pin> pin;
    bool verified = false;   // an envelope's signature verified
    int64_t sequence = 0;    // the envelope's; 0 for the plain file
    std::string url;         // what was fetched, for anvil.log
    std::string log;         // a line for anvil.log: the signature check's word
    // anvil.json's `withdrawn`, only from an envelope that verified (ADR 0026 point 17): a plain file withdraws
    // nothing.
    std::vector<std::string> withdrawn;
};

// Fetches the pin from raw.githubusercontent.com/happy-dwarf-team/anvil/main/catalog/
// through `fetch` and checks it under `trust` against this build's keys and
// `seen` (anvil = N of catalog-seen.toml, the sequence floor of ADR 0021
// point 4). The caller records an accepted sequence (trusted::note_accepted,
// record_catalog_seen) once it acts on the pin.
PinFetch fetch_pin(const Fetch& fetch, PinTrust trust, int64_t seen);
// The same with `keys` in place of the build's, `signatures_required` as
// trusted::signatures_required() would answer (tests).
PinFetch fetch_pin(const Fetch& fetch, PinTrust trust, int64_t seen, const std::vector<trusted::PublicKey>& keys,
                   bool signatures_required);

}  // namespace anvil::update
