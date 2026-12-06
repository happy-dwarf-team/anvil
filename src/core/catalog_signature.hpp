#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The signed catalog files (ADR 0021): catalog/trusted.json and
// catalog/plugins.json travel inside envelopes that the maintainer signs with
// an offline ECDSA P-256 key, and a reader accepts a fetched file only from an
// envelope that verifies against the keys built into it and whose sequence
// does not go back. The signatures are Windows' to verify (CNG, bcrypt.dll):
// Anvil carries no signature code of its own. Functions over bytes only:
// nothing here touches the network, and the payload's own validation stays
// with the list's reader (trusted_list.hpp) and the Manager's catalog. Part of
// anvil_trusted, which the Manager and anvil-overlay link; the loader, version.dll
// and anvil-game never refer to it.
namespace anvil::trusted {

// The envelope format this reader knows (point 1).
inline constexpr int64_t kEnvelopeSchema = 1;

// Anvil: catalog/anvil.json, the pinned Anvil release (ADR 0026, spec
// versioned-install-v1 §5), which anvil_update reads.
enum class CatalogFile { Trusted, Plugins, Anvil };
// "trusted.json", "plugins.json", "anvil.json": the plain file, and the envelope's `file`.
std::string_view plain_name(CatalogFile file);
// "trusted.signed.json", "plugins.signed.json", "anvil.signed.json".
std::string_view envelope_name(CatalogFile file);

enum class KeyRole { Primary, Recovery };

// One public key of catalog/keys.json (point 3).
struct PublicKey {
    std::string id;                       // the first 16 lower-case hex digits of the SHA-256 of `point`
    std::array<unsigned char, 65> point;  // the uncompressed point: 0x04, then X and Y, big-endian
    KeyRole role = KeyRole::Primary;
    std::string added;                    // YYYY-MM-DD
};

struct KeysResult {
    std::optional<std::vector<PublicKey>> keys;  // set when the file validates; may be empty
    std::string error;                           // why it does not
};
// catalog/keys.json: {"keys": [{"id", "p256", "role", "added"}, ...]}. Every
// member is required and of its form, `p256` is 130 lower-case hex digits of a
// point on the curve, each `id` is its point's, and ids are unique. Unknown
// members are passed by, as the list's readers pass them by.
KeysResult parse_keys(std::string_view json);

// The keys built into this build. Empty until the maintainer's keys are in
// catalog/keys.json.
const std::vector<PublicKey>& built_in_keys();
// Whether this build reads the envelopes: it knows a key, or its keys.json
// does not validate (then every envelope is refused, never the plain file
// read). Without keys the readers read the plain files, as 1.29 did, and say
// so in anvil.log ("Order").
bool signatures_required();
// The file a reader fetches: the envelope's name when signatures_required(),
// the plain file's otherwise.
std::string_view fetch_name(CatalogFile file);

// Where a reader fetches `file` (design §19): on raw.githubusercontent.com,
// /happy-dwarf-team/anvil/main/catalog/<fetch_name(file)>, and the whole URL
// for anvil.log.
inline constexpr const wchar_t* kCatalogFetchHost = L"raw.githubusercontent.com";
std::wstring catalog_fetch_path(CatalogFile file);
std::string catalog_fetch_url(CatalogFile file);

// The envelope of `file` built into this build, "" when it carries none (never
// for anvil.json), and its sequence (0 then). The built-in envelopes are not verified at run time:
// release.yml refuses a release whose envelopes do not verify (point 5).
std::string_view built_in_envelope(CatalogFile file);
int64_t built_in_sequence(CatalogFile file);

// The message a signature covers (point 1): it names the file and the sequence,
// so a signature cannot move to the other file or another number.
//   anvil-catalog-signature-v1\nfile <file>\nsequence <n>\nsha256 <hex>\n
std::string signed_message(std::string_view file, int64_t sequence, std::string_view payload);

// Base64 of RFC 4648 with its padding and without line breaks; nullopt for
// anything else.
std::optional<std::string> decode_base64(std::string_view text);
std::string encode_base64(std::string_view bytes);

// ECDSA P-256 with SHA-256 over `message`, by CNG: `signature` is 64 bytes, r
// then s. False for a point CNG refuses, a signature of another size and a
// signature that does not verify.
bool verify_p256(const std::array<unsigned char, 65>& point, std::string_view message, std::string_view signature);

// Why a fetched envelope replaces nothing (point 5), in the order checked.
enum class Refusal {
    None,
    NotAnEnvelope,     // not JSON, or a member missing or of the wrong form
    NewerSchema,       // `schema` above kEnvelopeSchema: a newer Anvil reads it
    WrongFile,         // `file` is not the file asked for
    NoValidSignature,  // no signature by a known key verifies over the payload
    OlderSequence,     // `sequence` below the floor
};
// "not an envelope", "a newer envelope format", "the wrong file",
// "no signature by a key this Anvil knows verifies", "an older sequence".
const char* refusal_text(Refusal refusal);

struct Opened {
    Refusal refusal = Refusal::None;
    std::string payload;   // the file's bytes; only without a refusal
    int64_t sequence = 0;  // read once the envelope parses
    std::string key;       // the id of the key whose signature verified
    std::string detail;    // with a refusal: what failed, for anvil.log
};
// Opens an envelope of `file` (point 4): it parses, with `schema` 1 and
// `file`; a signature by one of `keys` verifies over its payload (signatures
// by other keys, and ones that do not decode, are passed by); and its
// `sequence` is not below `floor`.
Opened open_envelope(std::string_view envelope, CatalogFile file, const std::vector<PublicKey>& keys, int64_t floor);

// anvil/data/anvil/catalog-seen.toml: per game folder, the highest sequence a
// reader accepted for each file (point 4). Written by the Manager and the
// overlay under ADR 0013's one-writer rule (the overlay through anvil.control
// while the game runs, the Manager otherwise), like the other files of design
// §14.2; the loader and an older Anvil never read it.
//   trusted = 17
//   plugins = 17
//   anvil = 3
struct Seen {
    int64_t trusted = 0;
    int64_t plugins = 0;
    int64_t anvil = 0;
    int64_t of(CatalogFile file) const {
        return file == CatalogFile::Trusted ? trusted : file == CatalogFile::Plugins ? plugins : anvil;
    }
};
std::filesystem::path catalog_seen_file(const std::filesystem::path& anvil_dir);  // anvil_dir: <game>/anvil
// A line that is not `trusted = N`, `plugins = N` or `anvil = N` is passed by: a damaged
// line lowers the floor to the build's and this run's, never below them.
Seen parse_catalog_seen(std::string_view text);
std::string format_catalog_seen(const Seen& seen);
// The file's sequences; zeros when it does not exist or cannot be read.
Seen read_catalog_seen(const std::filesystem::path& anvil_dir);
// Raises `file`'s sequence in the file to `sequence`, atomically; a lower one
// changes nothing. Only the writer of the moment calls it. False with `error`.
// In anvil_core (catalog_seen_write.cpp), which has the atomic write.
bool record_catalog_seen(const std::filesystem::path& anvil_dir, CatalogFile file, int64_t sequence,
                         std::string& error);

// The lowest sequence a fetched envelope of `file` may carry (point 4): the
// built-in envelope's, the highest accepted in this run of the program, and
// `seen` (this game folder's catalog-seen.toml).
int64_t sequence_floor(CatalogFile file, int64_t seen);
// Records that this run accepted `sequence` for `file`. Safe from several threads.
void note_accepted(CatalogFile file, int64_t sequence);

// What a reader makes of the body it fetched from fetch_name(file).
struct Checked {
    bool ok = false;
    std::string payload;      // the bytes to validate as the file, when ok
    int64_t sequence = 0;     // the envelope's; 0 when the body was the plain file
    Refusal refusal = Refusal::None;
    std::string log;          // a line for anvil.log: why it was refused, or that it was not checked
};
// The reader's rule over the fetched bytes (points 4 and 5, "Order"). Without
// signatures_required() the body is the plain file, taken as it is, and `log`
// says it was not checked. Otherwise it is opened against the built-in keys
// and sequence_floor(file, seen); a refusal leaves `ok` false and nothing is
// to be read from it, with no fallback to the plain file.
Checked check_fetched(std::string_view body, CatalogFile file, int64_t seen);
// The same with `keys` in place of the build's, required when `required`
// (tests, and the copies a test makes).
Checked check_fetched(std::string_view body, CatalogFile file, int64_t seen, const std::vector<PublicKey>& keys,
                      bool required);

}  // namespace anvil::trusted
