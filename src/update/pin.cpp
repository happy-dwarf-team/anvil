#include "update/pin.hpp"

#include "core/json.hpp"
#include "core/versions.hpp"

#include <algorithm>
#include <array>

namespace anvil::update {
namespace {

constexpr std::array<std::string_view, 9> kNotesLanguages = {"en", "fr", "de", "es", "zh-Hans", "zh-Hant",
                                                             "ja", "ko", "pl"};

struct Invalid {
    std::string message;
};

[[noreturn]] void fail(std::string message) { throw Invalid{std::move(message)}; }

const Json& member(const Json& object, std::string_view key, const std::string& where) {
    const Json* value = object.find(key);
    if (value == nullptr) fail(where + "." + std::string(key) + " is missing");
    return *value;
}

const std::string& text(const Json& object, std::string_view key, const std::string& where) {
    const Json& value = member(object, key, where);
    if (!value.is_string()) fail(where + "." + std::string(key) + " is not a string");
    return value.as_string();
}

int64_t integer(const Json& object, std::string_view key, const std::string& where) {
    const Json& value = member(object, key, where);
    if (!value.is_integer()) fail(where + "." + std::string(key) + " is not a whole number");
    return value.as_integer();
}

bool is_lower_hex(std::string_view text, size_t size) {
    return text.size() == size && text.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

bool is_date(std::string_view text) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') return false;
    for (size_t i = 0; i < text.size(); ++i) {
        if (i != 4 && i != 7 && (text[i] < '0' || text[i] > '9')) return false;
    }
    return true;
}

// The characters of one line of notes; SIZE_MAX when it is not UTF-8 or has a
// control or line-separator character (C0, DEL, C1 with U+0085, U+2028, U+2029).
size_t line_chars(std::string_view text) {
    size_t count = 0;
    for (size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        const size_t length = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
        if (length == 0 || i + length > text.size()) return SIZE_MAX;
        uint32_t code = length == 1 ? c : length == 2 ? (c & 0x1F) : length == 3 ? (c & 0x0F) : (c & 0x07);
        for (size_t j = 1; j < length; ++j) {
            const auto next = static_cast<unsigned char>(text[i + j]);
            if ((next & 0xC0) != 0x80) return SIZE_MAX;
            code = (code << 6) | (next & 0x3F);
        }
        static constexpr uint32_t kSmallest[] = {0, 0, 0x80, 0x800, 0x10000};
        if (code < kSmallest[length] || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) return SIZE_MAX;
        if (code < 0x20 || (code >= 0x7F && code <= 0x9F) || code == 0x2028 || code == 0x2029) return SIZE_MAX;
        i += length;
        ++count;
    }
    return count;
}

Artifact artifact(const Json& anvil, std::string_view key, std::string_view asset, const std::string& version,
                  const std::string& tag) {
    const std::string where = "anvil." + std::string(key);
    const Json& object = member(anvil, key, "anvil");
    if (!object.is_object()) fail(where + " is not an object");
    Artifact out;
    out.url = text(object, "url", where);
    out.fallback_url = text(object, "fallback_url", where);
    if (const std::string why = check_artifact_url(out.url, true, version, tag, asset); !why.empty()) {
        fail(where + ".url " + why);
    }
    if (const std::string why = check_artifact_url(out.fallback_url, false, version, tag, asset); !why.empty()) {
        fail(where + ".fallback_url " + why);
    }
    const int64_t size = integer(object, "size", where);
    if (size < 1 || static_cast<uint64_t>(size) > kMaxArtifactBytes) fail(where + ".size is not 1 byte to 256 MB");
    out.size = static_cast<uint64_t>(size);
    out.sha256 = text(object, "sha256", where);
    if (!is_lower_hex(out.sha256, 64)) fail(where + ".sha256 is not 64 lower-case hex digits");
    return out;
}

std::vector<std::string> note_lines(const Json& list, const std::string& where) {
    if (!list.is_array()) fail(where + " is not an array");
    if (list.items().size() > kMaxNotes) fail(where + " has more than 20 entries");
    std::vector<std::string> out;
    for (size_t i = 0; i < list.items().size(); ++i) {
        const Json& note = list.items()[i];
        const std::string at = where + "[" + std::to_string(i) + "]";
        if (!note.is_string()) fail(at + " is not a string");
        const size_t length = line_chars(note.as_string());
        if (length == SIZE_MAX) fail(at + " is not one line of text (a control or line-separator character)");
        if (length == 0 || length > kMaxNoteChars) fail(at + " is not 1 to 300 characters");
        out.push_back(note.as_string());
    }
    return out;
}

}  // namespace

bool known_notes_language(std::string_view code) {
    return std::find(kNotesLanguages.begin(), kNotesLanguages.end(), code) != kNotesLanguages.end();
}

const std::vector<std::string>& notes_for(const Pin& pin, std::string_view language) {
    static const std::vector<std::string> none;
    if (const auto it = pin.notes.find(std::string(language)); it != pin.notes.end() && !it->second.empty()) {
        return it->second;
    }
    if (const auto it = pin.notes.find("en"); it != pin.notes.end()) return it->second;
    return none;
}

std::string check_artifact_url(std::string_view url, bool primary, std::string_view version, std::string_view tag,
                               std::string_view asset) {
    const std::string expected =
        primary ? "https://dl.happydwarf.dev/anvil/" + std::string(version) + "/" + std::string(asset)
                : "https://github.com/happy-dwarf-team/anvil/releases/download/" + std::string(tag) + "/" +
                      std::string(asset);
    if (url != expected) return "is not " + expected;
    return {};
}

std::optional<Pin> parse_pin(std::string_view json, std::string& error, bool* no_pin) {
    error.clear();
    if (no_pin != nullptr) *no_pin = false;
    if (json.size() > kMaxPinBytes) {
        error = "anvil.json is larger than 1 MB";
        return std::nullopt;
    }
    std::string parse_error;
    const std::optional<Json> document = parse_json(json, parse_error);
    if (!document) {
        error = "anvil.json is not JSON: " + parse_error;
        return std::nullopt;
    }
    try {
        if (!document->is_object()) fail("anvil.json is not an object");
        const int64_t schema = integer(*document, "schema", "anvil.json");
        if (schema > kPinSchema) {
            fail("anvil.json: schema " + std::to_string(schema) + " is newer than this Anvil reads");
        }
        if (schema != kPinSchema) fail("anvil.json: schema is not 1");
        const Json& anvil = member(*document, "anvil", "anvil.json");
        if (anvil.is_null()) {
            if (no_pin != nullptr) *no_pin = true;
            return std::nullopt;
        }
        if (!anvil.is_object()) fail("anvil is not an object");
        Pin pin;
        pin.version = text(anvil, "version", "anvil");
        if (!versions::valid_version_name(pin.version)) {
            fail("anvil.version '" + pin.version + "' is not a SemVer version");
        }
        if (pin.version.find_first_of("-+") != std::string::npos) {
            fail("anvil.version '" + pin.version + "' is not a stable release (no pre-release or build part)");
        }
        pin.tag = text(anvil, "tag", "anvil");
        if (pin.tag != "v" + pin.version) fail("anvil.tag '" + pin.tag + "' is not v" + pin.version);
        pin.package = artifact(anvil, "package", kPackageAsset, pin.version, pin.tag);
        pin.manager = artifact(anvil, "manager", kManagerAsset, pin.version, pin.tag);
        const int64_t abi = integer(anvil, "min_loader_abi", "anvil");
        if (abi < 1 || abi > 0xffff) fail("anvil.min_loader_abi is not 1 to 65535");
        pin.min_loader_abi = static_cast<uint32_t>(abi);
        const Json& notes = member(anvil, "notes", "anvil");
        if (!notes.is_object()) fail("anvil.notes is not an object keyed by language");
        for (const auto& [code, list] : notes.members()) {
            // A language this Anvil does not know is a newer catalog's: passed by.
            if (!known_notes_language(code)) continue;
            pin.notes[code] = note_lines(list, "anvil.notes." + code);
        }
        if (pin.notes.find("en") == pin.notes.end()) fail("anvil.notes.en is missing");
        if (anvil.find("published") != nullptr) {
            pin.published = text(anvil, "published", "anvil");
            if (!is_date(pin.published)) fail("anvil.published is not YYYY-MM-DD");
        }
        return pin;
    } catch (const Invalid& invalid) {
        error = invalid.message;
        return std::nullopt;
    }
}

std::vector<std::string> parse_withdrawn(std::string_view json) {
    std::vector<std::string> out;
    if (json.size() > kMaxPinBytes) return out;
    std::string parse_error;
    const std::optional<Json> document = parse_json(json, parse_error);
    if (!document || !document->is_object()) return out;
    const Json* list = document->find("withdrawn");
    if (list == nullptr || !list->is_array()) return out;
    for (const Json& item : list->items()) {
        if (!item.is_string()) continue;
        const std::string& version = item.as_string();
        if (!versions::valid_version_name(version) || version.find_first_of("-+") != std::string::npos) continue;
        if (!is_withdrawn(out, version)) out.push_back(version);
    }
    return out;
}

bool is_withdrawn(const std::vector<std::string>& withdrawn, std::string_view version) {
    return std::find(withdrawn.begin(), withdrawn.end(), version) != withdrawn.end();
}

bool pin_is_newer(const Pin& pin, std::string_view installed, std::string_view declined) {
    if (!declined.empty() && pin.version == declined) return false;
    return installed.empty() || versions::compare_versions(pin.version, installed) > 0;
}

PinFetch fetch_pin(const Fetch& fetch, PinTrust trust, int64_t seen) {
    return fetch_pin(fetch, trust, seen, trusted::built_in_keys(), trusted::signatures_required());
}

PinFetch fetch_pin(const Fetch& fetch, PinTrust trust, int64_t seen, const std::vector<trusted::PublicKey>& keys,
                   bool signatures_required) {
    using trusted::CatalogFile;
    PinFetch out;
    if (trust == PinTrust::Signed && keys.empty()) {
        set_failure(out, Error::PinUnsigned,
                    "automatic updates need a signed pin, and this Anvil knows no catalog signing key");
        out.log = out.message;
        return out;
    }
    // FromMain reads what plugin pins are read from today; Signed always the envelope.
    const bool envelope = trust == PinTrust::Signed || signatures_required;
    const std::string_view name = envelope ? trusted::envelope_name(CatalogFile::Anvil)
                                           : trusted::plain_name(CatalogFile::Anvil);
    out.url = "https://raw.githubusercontent.com/happy-dwarf-team/anvil/main/catalog/" + std::string(name);
    std::string body;
    const FetchResult got = fetch_text(fetch, out.url, kMaxPinBytes, body);
    if (!got.ok) {
        if (got.cancelled) {
            set_failure(out, Error::Cancelled, "cancelled");
        } else {
            // No answer at all (a Windows error) is being offline; an HTTP error, no pin to read.
            set_failure(out, got.http_status == 0 && offline_error(got.win32) ? Error::Offline : Error::PinInvalid,
                        out.url + ": " + got.error, got.win32);
            out.http_status = got.http_status;
        }
        return out;
    }
    const trusted::Checked checked = trusted::check_fetched(body, CatalogFile::Anvil, seen, keys, envelope);
    out.log = checked.log;
    if (!checked.ok) {
        set_failure(out, Error::PinUnsigned,
                    std::string("the signature check refused anvil.signed.json: ") +
                        trusted::refusal_text(checked.refusal));
        return out;
    }
    std::string error;
    bool no_pin = false;
    out.pin = parse_pin(checked.payload, error, &no_pin);
    if (!out.pin && !no_pin) {
        set_failure(out, Error::PinInvalid, error);
        return out;
    }
    out.verified = envelope;
    out.sequence = checked.sequence;
    if (envelope) out.withdrawn = parse_withdrawn(checked.payload);
    return out;
}

}  // namespace anvil::update
