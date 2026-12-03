#pragma once

#include "catalog_signature.hpp"

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The team's list, catalog/trusted.json (ADR 0016, design §14.2): its one
// reader. It validates a copy, applies the `schema` rule, keeps the copy built
// into this build and the freshest one fetched in this run of the program, and
// answers three questions by folder hash: the source level, a withdrawal and a
// block. It is the library anvil_trusted, with the built-in copy; the
// Manager, anvil-overlay (through anvil_ui_model) and `anvil check --game` use
// it; the loader, version.dll and anvil-game never do, and plugins get no API to it.
// Nothing here touches the network: the fetches are the Manager's and the
// overlay's (design §19), which hand the reply to Copies::offer_download.
namespace anvil::trusted {

// The format this reader knows. A list with a higher `schema` is refused and
// the copy in hand kept (ADR 0016 point 5).
inline constexpr int64_t kSchema = 1;
// The game whose entries this Anvil looks up; entries of other games validate
// and are passed by, so another game needs no schema change.
inline constexpr std::string_view kGame = "eu4";

enum class Basis { Reviewed, Baseline };
enum class WithdrawalKind { Security, Crash, Gameplay, Other };

const char* basis_name(Basis basis);           // "reviewed", "baseline"
const char* kind_name(WithdrawalKind kind);    // "security", "crash", "gameplay", "other"

struct Withdrawal {
    std::string date;  // UTC, "2026-12-05"
    WithdrawalKind kind = WithdrawalKind::Other;
    std::string reason;  // the team's English words, one line
};

struct ListedVersion {
    std::string version;
    std::string hash;    // the §14.1 folder hash, 64 lower-case hex digits
    std::string commit;  // 40 lower-case hex digits: <repository>/tree/<commit>
    std::string zip_url;
    std::string zip_sha256;
    std::string listed;  // UTC date
    Basis basis = Basis::Reviewed;
    std::optional<Withdrawal> withdrawn;
};

struct ListedPlugin {
    std::string game;
    std::string id;
    std::string repository;  // https://github.com/<owner>/<name>
    int64_t repository_id = 0;
    std::string workflow;
    std::string workshop;    // "" when the entry names none
    std::vector<ListedVersion> versions;
};

struct BlockedHash {
    std::string game;
    std::string id;  // the id the hashed plugin.toml declares, for display
    std::string hash;
    std::string workshop;  // "" when the entry names none
    std::string date;
    std::string reason;
};

// A listed version with its plugin.
struct Listing {
    const ListedPlugin* plugin = nullptr;
    const ListedVersion* version = nullptr;
};

// One copy of the list that validated: every entry, of every game.
struct List {
    std::vector<ListedPlugin> plugins;
    std::vector<BlockedHash> blocked;

    // This game's version with the folder hash `hash`, withdrawn ones
    // included; nullopt when the copy does not list it.
    std::optional<Listing> listed(std::string_view hash) const;
    // This game's withdrawal of `hash`, or its block; nullptr for none.
    const Withdrawal* withdrawn(std::string_view hash) const;
    const BlockedHash* blocked_hash(std::string_view hash) const;
};

struct ParseResult {
    std::optional<List> list;  // set when the copy validates
    std::string error;         // why it was refused
    // Refused for a `schema` above kSchema: a newer Anvil reads it. The copy
    // in hand still warns, but later withdrawals are not checked (§15).
    bool newer_schema = false;
    // Of offer_download (ADR 0021): why the signature check refused the reply
    // (None when it passed or did not run), the envelope's sequence (0 for a
    // plain file) and the check's line for anvil.log.
    Refusal signature = Refusal::None;
    int64_t sequence = 0;
    std::string signature_log;
};

// Validates a copy against schema 1 as the list's CI defines it
// (catalog/update.py, schema_problems): every required key present and of its
// form, unique plugins (game and id), versions (per plugin) and folder hashes
// (across the whole file). Unknown keys are ignored, as ADR 0016 point 5 asks
// of readers; sort order and retention are the CI's rules and are not checked.
ParseResult parse_list(std::string_view json);

// Where a plugin's bytes come from (ADR 0016 point 22, design §14.2).
enum class Level { None, Declared, Verified };
const char* level_name(Level level);  // "none", "declared", "verified"

struct Source {
    Level level = Level::None;
    // Verified: the list's repository and commit; Declared: plugin.toml's
    // `repository`, as the author named it and unchecked; None: empty.
    std::string repository;
    std::string commit;
    std::optional<Basis> basis;  // Verified only
    bool standard = false;       // comes with Anvil: the player reads "part of Anvil"
};

// A `repository` of plugin.toml that counts as a declared source: an https://
// address (any host). An http:// one, or none, is no source.
bool declares_source(std::string_view repository);

// The source level of a plugin folder: Verified when `folder_hash` is a
// version on `list` (withdrawn ones included), else Declared when
// `declared_repository` (plugin.toml's) is https://, else None. An empty
// hash (a folder that could not be hashed) is never on the list. `standard`
// marks a plugin that comes with Anvil; its level is computed all the same.
Source source_of(std::string_view folder_hash, std::string_view declared_repository, const List& list,
                 bool standard = false);

// What the list says of one folder hash: its source level and any withdrawal
// or block, as copies that outlive the List.
struct HashFacts {
    Source source;
    std::optional<Withdrawal> withdrawn;
    std::optional<BlockedHash> blocked;
};
HashFacts facts_of(std::string_view folder_hash, std::string_view declared_repository, const List& list,
                   bool standard = false);

// Whether `id` is one of Anvil's standard plugins, the ones its release puts in
// anvil/plugins (ANVIL_STANDARD_PLUGINS in CMakeLists.txt).
bool is_standard_plugin(std::string_view id);

// The copy built into this build: catalog/trusted.json as it was when the
// build was made. Until that file exists, the build carries an empty list and
// built_in_is_placeholder() says so.
std::string_view built_in_json();
bool built_in_is_placeholder();

// The copies one run of a program holds (ADR 0016 point 18): the built-in copy,
// replaced by a list fetched in this run while the program runs. Every copy
// that validates shows source levels and warns; only a list fetched in this
// run under the opt-in approves. Safe to use from several threads.
class Copies {
public:
    enum class Kind { BuiltIn, Fetched };
    // The consent a fetch rode on (design §19): the release check's shows and
    // warns, the opt-in's also approves.
    enum class Consent { ReleaseCheck, OptIn };

    // The built-in copy of this build; an empty list when it does not
    // validate (a test checks that it does). offer_download checks with the
    // build's signing keys.
    Copies();
    // `built_in` instead of this build's copy, and `keys` instead of the
    // build's signing keys: none reads the plain file (tests).
    explicit Copies(List built_in, std::vector<PublicKey> keys = {});

    // The freshest copy: the last list fetched in this run that validated, or
    // the built-in copy. Never null.
    std::shared_ptr<const List> freshest() const;
    Kind freshest_kind() const;
    // The last list fetched in this run under the opt-in that validated;
    // null when there is none, and then nothing is approved automatically.
    std::shared_ptr<const List> approving() const;

    // A list fetched in this run. One that does not validate or has a newer
    // `schema` replaces nothing: the result says why, and the copies in hand
    // stay. One that validates becomes the freshest copy (and, under the
    // opt-in, the approving one) until the program exits. `json` is the list's
    // bytes once the signature check passed them: a reply from the network
    // goes through offer_download; tests and the Manager's screenshot mode
    // hand plain copies here.
    ParseResult offer_fetched(std::string_view json, Consent consent);
    // The reply of a request for catalog_fetch_path(CatalogFile::Trusted):
    // check_fetched against this game folder's `seen` floor (ADR 0021 points
    // 4 and 5), then offer_fetched with the payload. A refused signature
    // replaces nothing and approves nothing; an accepted envelope's sequence
    // is noted for this run (note_accepted), and the caller records it in
    // catalog-seen.toml.
    ParseResult offer_download(std::string_view body, Consent consent, int64_t seen);
    // A fetch in this run was refused for a newer `schema`.
    bool newer_schema_seen() const;

private:
    mutable std::mutex mutex_;
    std::shared_ptr<const List> freshest_;
    std::shared_ptr<const List> approving_;
    std::optional<std::vector<PublicKey>> keys_;  // a test's; the build's when empty
    Kind kind_ = Kind::BuiltIn;
    bool newer_schema_ = false;
};

// The copies of this run of the program, made from the built-in copy on first use.
Copies& run_copies();

}  // namespace anvil::trusted
