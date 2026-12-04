// The catalog's signatures (ADR 0021, src/core/catalog_signature.hpp): base64,
// the signed message, catalog/keys.json, opening an envelope and each reason to
// refuse one, the sequence floor and catalog-seen.toml, the reader's rule with
// and without keys, and the keys and envelopes built into this build. The keys
// are made here, with CNG, for each run; no real key is used or needed.

#include "core/catalog_signature.hpp"
#include "core/json.hpp"
#include "core/trusted_list.hpp"
#include "test_support.hpp"

#include <windows.h>
#include <bcrypt.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace anvil;
using namespace anvil::trusted;
namespace fs = std::filesystem;

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

std::string hex(std::string_view bytes) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    for (const char c : bytes) {
        out += kDigits[static_cast<unsigned char>(c) >> 4];
        out += kDigits[static_cast<unsigned char>(c) & 0x0f];
    }
    return out;
}

std::string sha256(std::string_view bytes) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    unsigned char digest[32] = {};
    BCryptHash(algorithm, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),
               static_cast<ULONG>(bytes.size()), digest, sizeof(digest));
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return std::string(reinterpret_cast<const char*>(digest), sizeof(digest));
}

// A P-256 key pair made for this run, as the maintainer's token or recovery key would hold it.
class TestKey {
public:
    TestKey() {
        BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0);
        BCryptGenerateKeyPair(algorithm_, &key_, 256, 0);
        BCryptFinalizeKeyPair(key_, 0);
        unsigned char blob[sizeof(BCRYPT_ECCKEY_BLOB) + 64] = {};
        ULONG size = 0;
        BCryptExportKey(key_, nullptr, BCRYPT_ECCPUBLIC_BLOB, blob, sizeof(blob), &size, 0);
        point_[0] = 0x04;
        std::memcpy(point_.data() + 1, blob + sizeof(BCRYPT_ECCKEY_BLOB), 64);
        id_ = hex(sha256(std::string_view(reinterpret_cast<const char*>(point_.data()), point_.size()))).substr(0, 16);
    }
    ~TestKey() {
        BCryptDestroyKey(key_);
        BCryptCloseAlgorithmProvider(algorithm_, 0);
    }
    TestKey(const TestKey&) = delete;
    TestKey& operator=(const TestKey&) = delete;

    const std::string& id() const { return id_; }
    std::string p256() const {
        return hex(std::string_view(reinterpret_cast<const char*>(point_.data()), point_.size()));
    }
    PublicKey public_key(KeyRole role = KeyRole::Primary) const {
        PublicKey key;
        key.id = id_;
        key.point = point_;
        key.role = role;
        key.added = "2026-12-03";
        return key;
    }
    // 64 bytes, r then s, over SHA-256 of `message`.
    std::string sign(std::string_view message) const {
        std::string digest = sha256(message);
        unsigned char signature[64] = {};
        ULONG size = 0;
        BCryptSignHash(key_, nullptr, reinterpret_cast<PUCHAR>(digest.data()), 32, signature, sizeof(signature), &size, 0);
        return std::string(reinterpret_cast<const char*>(signature), size);
    }

private:
    BCRYPT_ALG_HANDLE algorithm_ = nullptr;
    BCRYPT_KEY_HANDLE key_ = nullptr;
    std::array<unsigned char, 65> point_{};
    std::string id_;
};

struct Signer {
    const TestKey* key;
    std::string id;  // as written in the envelope (the key's own, unless a test changes it)
};

// An envelope as catalog/update.py --sign writes it; `signed_sequence` and
// `signed_file` let a test sign something other than what the envelope says.
std::string envelope(std::string_view file, int64_t sequence, std::string_view payload,
                     const std::vector<Signer>& signers, int64_t signed_sequence = 0,
                     std::string_view signed_file = {}, int64_t schema = 1) {
    Json root = Json::object();
    root.set("schema", Json(schema));
    root.set("file", Json(std::string(file)));
    root.set("sequence", Json(sequence));
    root.set("payload", Json(encode_base64(payload)));
    Json signatures = Json::array();
    for (const Signer& signer : signers) {
        const std::string message = signed_message(signed_file.empty() ? file : signed_file,
                                                   signed_sequence != 0 ? signed_sequence : sequence, payload);
        Json item = Json::object();
        item.set("key", Json(signer.id));
        item.set("signature", Json(encode_base64(signer.key->sign(message))));
        signatures.push(std::move(item));
    }
    root.set("signatures", std::move(signatures));
    return write_json(root, true);
}

std::string keys_json(const std::vector<std::string>& entries) {
    std::string out = "{\"keys\": [";
    for (size_t i = 0; i < entries.size(); ++i) out += (i ? ", " : "") + entries[i];
    return out + "]}";
}

std::string key_entry(const std::string& id, const std::string& p256, const std::string& role = "primary",
                      const std::string& added = "2026-12-03") {
    return "{\"id\": \"" + id + "\", \"p256\": \"" + p256 + "\", \"role\": \"" + role + "\", \"added\": \"" + added +
           "\"}";
}

const std::string kList = "{\"schema\": 1, \"plugins\": [], \"blocked\": []}\n";

}  // namespace

int main() {
    run("base64: RFC 4648's vectors, and one encoding only", [] {
        const std::pair<const char*, const char*> vectors[] = {
            {"", ""}, {"f", "Zg=="}, {"fo", "Zm8="}, {"foo", "Zm9v"}, {"foob", "Zm9vYg=="}, {"fooba", "Zm9vYmE="},
            {"foobar", "Zm9vYmFy"}};
        for (const auto& [plain, encoded] : vectors) {
            CHECK(encode_base64(plain) == encoded);
            const auto decoded = decode_base64(encoded);
            CHECK(decoded && *decoded == plain);
        }
        std::string all;
        for (int i = 0; i < 256; ++i) all += static_cast<char>(i);
        CHECK(decode_base64(encode_base64(all)) == all);
        for (const char* bad : {"Zg=", "Zg", "Zg==Zg==", "Zh==", "Zm9=", "Z===", "====", "Zm9v\n", "Zm-v", "Zm9v Zm9v",
                                "Zm_v", "=Zm9"}) {
            CHECK(!decode_base64(bad));
        }
    });

    run("the signed message names the file, the sequence and the payload's SHA-256", [] {
        CHECK(signed_message("trusted.json", 17, "abc") ==
              "anvil-catalog-signature-v1\nfile trusted.json\nsequence 17\n"
              "sha256 ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\n");
        CHECK(plain_name(CatalogFile::Trusted) == "trusted.json" && plain_name(CatalogFile::Plugins) == "plugins.json");
        CHECK(envelope_name(CatalogFile::Trusted) == "trusted.signed.json" &&
              envelope_name(CatalogFile::Plugins) == "plugins.signed.json");
    });

    run("ECDSA P-256 by CNG: a signature verifies over its message only", [] {
        const TestKey key, other;
        const std::string signature = key.sign("message");
        CHECK(signature.size() == 64);
        CHECK(verify_p256(key.public_key().point, "message", signature));
        CHECK(!verify_p256(key.public_key().point, "messagf", signature));
        CHECK(!verify_p256(other.public_key().point, "message", signature));
        CHECK(!verify_p256(key.public_key().point, "message", signature.substr(0, 63)));
        std::string flipped = signature;
        flipped[10] = static_cast<char>(flipped[10] ^ 1);
        CHECK(!verify_p256(key.public_key().point, "message", flipped));
    });

    run("keys.json: every member checked, the id is its point's, the point is on the curve", [] {
        const TestKey a, b;
        const auto two = parse_keys(keys_json({key_entry(a.id(), a.p256()), key_entry(b.id(), b.p256(), "recovery")}));
        CHECK(two.keys && two.keys->size() == 2 && two.error.empty());
        if (two.keys && two.keys->size() == 2) {
            CHECK((*two.keys)[0].id == a.id() && (*two.keys)[0].role == KeyRole::Primary);
            CHECK((*two.keys)[1].role == KeyRole::Recovery && (*two.keys)[1].added == "2026-12-03");
            CHECK((*two.keys)[0].point == a.public_key().point);
        }
        const auto none = parse_keys("{\"keys\": []}");
        CHECK(none.keys && none.keys->empty());
        // Unknown members are passed by.
        CHECK(parse_keys("{\"keys\": [], \"note\": 1}").keys);
        std::string upper = a.p256();
        for (char& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        std::string off_curve_point(65, '\x11');
        off_curve_point[0] = 4;
        const std::string off_curve_id = hex(sha256(off_curve_point)).substr(0, 16);
        const std::vector<std::string> refusals = {
            "not json", "[]", "{}", "{\"keys\": {}}",
            keys_json({key_entry(b.id(), a.p256())}),                                      // another point's id
            keys_json({key_entry(a.id(), a.p256(), "backup")}),                            // a role that is not one
            keys_json({key_entry(a.id(), a.p256(), "primary", "3 December")}),             // not a date
            keys_json({key_entry(a.id(), "02" + a.p256().substr(2, 64))}),                 // compressed
            keys_json({key_entry(a.id(), upper)}),                                         // upper case
            keys_json({key_entry(off_curve_id, hex(off_curve_point))}),                    // not on the curve
            keys_json({key_entry(a.id(), a.p256()), key_entry(a.id(), a.p256(), "recovery")}),  // twice
            "{\"keys\": [{\"id\": \"" + a.id() + "\", \"p256\": \"" + a.p256() + "\"}]}",   // members missing
        };
        for (const std::string& bad : refusals) {
            const auto refused = parse_keys(bad);
            CHECK(!refused.keys && !refused.error.empty());
            if (refused.keys) std::printf("  accepted: %s\n", bad.c_str());
        }
    });

    run("an envelope opens with a known key's signature, and gives the payload's exact bytes", [] {
        const TestKey key;
        const std::vector<PublicKey> keys{key.public_key()};
        const std::string payload = kList + "\r\n\xef\xbb\xbf trailing bytes";
        const Opened opened = open_envelope(envelope("trusted.json", 17, payload, {{&key, key.id()}}),
                                            CatalogFile::Trusted, keys, 17);
        CHECK(opened.refusal == Refusal::None && opened.payload == payload && opened.sequence == 17);
        CHECK(opened.key == key.id() && opened.detail.empty());
        const Opened plugins = open_envelope(envelope("plugins.json", 3, "{}", {{&key, key.id()}}),
                                             CatalogFile::Plugins, keys, 0);
        CHECK(plugins.refusal == Refusal::None && plugins.payload == "{}");
    });

    run("signatures by unknown keys, and ones that do not decode, are passed by", [] {
        const TestKey known, unknown, recovery;
        const std::vector<PublicKey> keys{known.public_key(), recovery.public_key(KeyRole::Recovery)};
        // An unknown key first, then the recovery key: the recovery key's signature counts.
        Opened opened = open_envelope(envelope("trusted.json", 5, kList, {{&unknown, unknown.id()}, {&recovery, recovery.id()}}),
                                      CatalogFile::Trusted, keys, 0);
        CHECK(opened.refusal == Refusal::None && opened.key == recovery.id());
        // A known id over another key's signature verifies nothing; the next one does.
        opened = open_envelope(envelope("trusted.json", 5, kList, {{&unknown, known.id()}, {&known, known.id()}}),
                               CatalogFile::Trusted, keys, 0);
        CHECK(opened.refusal == Refusal::None && opened.key == known.id());
        // A signature that is not base64 or not 64 bytes, before a good one.
        std::string text = envelope("trusted.json", 5, kList, {{&known, known.id()}});
        const size_t at = text.find("\"signatures\": [");
        CHECK(at != std::string::npos);
        text.insert(at + 15, "{\"key\": \"" + known.id() + "\", \"signature\": \"not base64\"}, {\"key\": \"" +
                                 known.id() + "\", \"signature\": \"" + encode_base64("short") + "\"}, ");
        opened = open_envelope(text, CatalogFile::Trusted, keys, 0);
        CHECK(opened.refusal == Refusal::None);
    });

    run("each reason to refuse an envelope, with nothing to read from it", [] {
        const TestKey key, stranger;
        const std::vector<PublicKey> keys{key.public_key()};
        const auto refused = [&](const std::string& text, Refusal why, int64_t floor = 0,
                                 CatalogFile file = CatalogFile::Trusted) {
            const Opened opened = open_envelope(text, file, keys, floor);
            CHECK(opened.refusal == why);
            CHECK(opened.payload.empty() && opened.key.empty() && !opened.detail.empty());
            if (opened.refusal != why) std::printf("  got: %s (%s)\n", refusal_text(opened.refusal), opened.detail.c_str());
        };
        const Signer good{&key, key.id()};
        refused("not json", Refusal::NotAnEnvelope);
        refused("[]", Refusal::NotAnEnvelope);
        refused(envelope("trusted.json", 5, kList, {good}, 0, {}, 2), Refusal::NewerSchema);
        refused(envelope("trusted.json", 5, kList, {good}, 0, {}, 0), Refusal::NotAnEnvelope);
        refused(envelope("trusted.json", 0, kList, {good}), Refusal::NotAnEnvelope);
        refused(envelope("trusted.json", -4, kList, {good}), Refusal::NotAnEnvelope);
        // The other file's envelope, though its signature verifies.
        refused(envelope("plugins.json", 5, "{}", {good}), Refusal::WrongFile);
        refused(envelope("trusted.json", 5, kList, {good}), Refusal::WrongFile, 0, CatalogFile::Plugins);
        // A signature moved from another file or another sequence, or over other bytes.
        refused(envelope("trusted.json", 5, kList, {good}, 0, "plugins.json"), Refusal::NoValidSignature);
        refused(envelope("trusted.json", 6, kList, {good}, 5), Refusal::NoValidSignature);
        std::string tampered = envelope("trusted.json", 5, kList, {good});
        const std::string payload = encode_base64(kList);
        tampered.replace(tampered.find(payload), payload.size(), encode_base64(kList + " "));
        refused(tampered, Refusal::NoValidSignature);
        // No signature, or only a stranger's, or no key known at all.
        refused(envelope("trusted.json", 5, kList, {}), Refusal::NoValidSignature);
        refused(envelope("trusted.json", 5, kList, {{&stranger, stranger.id()}}), Refusal::NoValidSignature);
        CHECK(open_envelope(envelope("trusted.json", 5, kList, {good}), CatalogFile::Trusted, {}, 0).refusal ==
              Refusal::NoValidSignature);
        // Below the floor; the floor itself is accepted.
        refused(envelope("trusted.json", 16, kList, {good}), Refusal::OlderSequence, 17);
        CHECK(open_envelope(envelope("trusted.json", 17, kList, {good}), CatalogFile::Trusted, keys, 17).refusal ==
              Refusal::None);
        // Members missing or of the wrong form.
        for (const char* member : {"\"schema\"", "\"file\"", "\"sequence\"", "\"payload\"", "\"signatures\""}) {
            std::string text = envelope("trusted.json", 5, kList, {good});
            text.replace(text.find(member), std::strlen(member), "\"renamed\"");
            refused(text, Refusal::NotAnEnvelope);
        }
        std::string text = envelope("trusted.json", 5, kList, {good});
        text.replace(text.find(payload), payload.size(), "not base64!");
        refused(text, Refusal::NotAnEnvelope);
        text = envelope("trusted.json", 5, kList, {good});
        text.replace(text.find("\"sequence\": 5"), 13, "\"sequence\": 5.5");
        refused(text, Refusal::NotAnEnvelope);
    });

    run("catalog-seen.toml: per file, damaged lines passed by, raised only", [] {
        Seen seen = parse_catalog_seen("# comment\r\ntrusted = 17\r\n plugins=4 \nother = 9\ntrusted = 012\nplugins = -5\n"
                                       "trusted = 99999999999999999999\nplugins = 3\n");
        CHECK(seen.trusted == 17 && seen.plugins == 4);
        CHECK(seen.of(CatalogFile::Trusted) == 17 && seen.of(CatalogFile::Plugins) == 4);
        const Seen back = parse_catalog_seen(format_catalog_seen(seen));
        CHECK(back.trusted == 17 && back.plugins == 4);
        CHECK(parse_catalog_seen(format_catalog_seen(Seen{})).trusted == 0);

        const fs::path dir = fs::temp_directory_path() / ("anvil-seen-" + std::to_string(GetCurrentProcessId()));
        fs::remove_all(dir);
        CHECK(read_catalog_seen(dir).trusted == 0 && read_catalog_seen(dir).plugins == 0);
        CHECK(catalog_seen_file(dir) == dir / "data" / "anvil" / "catalog-seen.toml");
        std::string error;
        CHECK(record_catalog_seen(dir, CatalogFile::Trusted, 17, error) && error.empty());
        CHECK(record_catalog_seen(dir, CatalogFile::Plugins, 9, error));
        CHECK(record_catalog_seen(dir, CatalogFile::Trusted, 12, error));  // lower: nothing changes
        seen = read_catalog_seen(dir);
        CHECK(seen.trusted == 17 && seen.plugins == 9);
        CHECK(read(catalog_seen_file(dir)).find("trusted = 17\nplugins = 9\n") != std::string::npos);
        fs::remove_all(dir);
    });

    run("the sequence floor: the build's envelope, this run's highest, this game folder's", [] {
        const int64_t built_in = built_in_sequence(CatalogFile::Plugins);
        CHECK(sequence_floor(CatalogFile::Plugins, 0) >= built_in);
        CHECK(sequence_floor(CatalogFile::Plugins, built_in + 50) == built_in + 50);
        note_accepted(CatalogFile::Plugins, built_in + 20);
        CHECK(sequence_floor(CatalogFile::Plugins, 0) == built_in + 20);
        CHECK(sequence_floor(CatalogFile::Plugins, built_in + 30) == built_in + 30);
        note_accepted(CatalogFile::Plugins, built_in + 10);  // lower: the run's highest stays
        CHECK(sequence_floor(CatalogFile::Plugins, 0) == built_in + 20);
        CHECK(sequence_floor(CatalogFile::Trusted, 0) == built_in_sequence(CatalogFile::Trusted));
    });

    run("the keys and envelopes built into this build: keys.json validates, the envelopes verify", [] {
        const fs::path catalog = fs::path(ANVIL_SOURCE_DIR) / "catalog";
        const KeysResult keys = parse_keys(read(catalog / "keys.json"));
        CHECK(keys.keys.has_value());
        if (!keys.keys) std::printf("  keys.json: %s\n", keys.error.c_str());
        CHECK(built_in_keys().size() == (keys.keys ? keys.keys->size() : 0));
        CHECK(signatures_required() == !built_in_keys().empty());
        for (const CatalogFile file : {CatalogFile::Trusted, CatalogFile::Plugins}) {
            CHECK(fetch_name(file) == (signatures_required() ? envelope_name(file) : plain_name(file)));
            const std::string_view built_in = built_in_envelope(file);
            if (built_in.empty()) {
                CHECK(built_in_sequence(file) == 0);
                continue;
            }
            // As release.yml requires: the envelope verifies and carries the file's bytes.
            const Opened opened = open_envelope(built_in, file, built_in_keys(), 0);
            CHECK(opened.refusal == Refusal::None);
            CHECK(opened.payload == read(catalog / plain_name(file)));
            CHECK(built_in_sequence(file) == opened.sequence && opened.sequence > 0);
        }
    });

    run("the reader's rule: plain without keys, the envelope with them", [] {
        if (!signatures_required()) {
            const Checked plain = check_fetched(kList, CatalogFile::Trusted, 0);
            CHECK(plain.ok && plain.payload == kList && plain.sequence == 0);
            CHECK(plain.log.find("without a signature check") != std::string::npos);
            // An envelope is not a list: the list's reader refuses it, as before.
            CHECK(check_fetched("{\"schema\": 1, \"file\": \"trusted.json\"}", CatalogFile::Trusted, 0).ok);
        } else {
            const Checked refused = check_fetched(kList, CatalogFile::Trusted, 0);
            CHECK(!refused.ok && refused.payload.empty() && refused.refusal == Refusal::NotAnEnvelope);
            CHECK(refused.log.find("refused") != std::string::npos);
            const std::string_view built_in = built_in_envelope(CatalogFile::Trusted);
            if (!built_in.empty()) {
                const Checked again = check_fetched(built_in, CatalogFile::Trusted, 0);
                CHECK(again.ok && again.sequence == built_in_sequence(CatalogFile::Trusted));
                CHECK(!check_fetched(built_in, CatalogFile::Trusted, again.sequence + 1).ok);
            }
        }
    });

    // Last: it notes accepted sequences of trusted.json for this run.
    run("the list's copies take a download through the signature check (offer_download)", [] {
        const TestKey key;
        const TestKey stranger;
        const PublicKey known = key.public_key();
        trusted::Copies copies{trusted::List{}, {known}};
        const std::string list = read(fs::path(ANVIL_SOURCE_DIR) / "tests" / "fixtures" / "catalog" / "trusted.json");
        std::string lf = list;
        std::erase(lf, '\r');

        // A signed list: the freshest copy, approving under the opt-in, its sequence noted for the run.
        ParseResult got = copies.offer_download(envelope("trusted.json", 7, lf, {{&key, key.id()}}),
                                                trusted::Copies::Consent::OptIn, 0);
        CHECK(got.list.has_value() && got.signature == Refusal::None && got.sequence == 7);
        CHECK(got.signature_log == "signature by key " + key.id() + " verified, sequence 7");
        CHECK(copies.freshest_kind() == trusted::Copies::Kind::Fetched && copies.approving() != nullptr);
        CHECK(sequence_floor(CatalogFile::Trusted, 0) >= 7);
        // A verified copy may hold (ADR 0016 A2), under either consent.
        CHECK(copies.holding_kind() == trusted::Copies::Kind::Fetched && copies.holding() == copies.freshest());

        // Refused: a plain list, a stranger's signature, an older sequence, a newer envelope format.
        trusted::Copies fresh{trusted::List{}, {known}};
        got = fresh.offer_download(lf, trusted::Copies::Consent::OptIn, 0);
        CHECK(!got.list && got.signature == Refusal::NotAnEnvelope && got.sequence == 0);
        CHECK(got.error == "the signature check refused it: not an envelope");
        CHECK(got.signature_log.rfind("refused by the signature check, not an envelope (", 0) == 0);
        got = fresh.offer_download(envelope("trusted.json", 8, lf, {{&stranger, stranger.id()}}),
                                   trusted::Copies::Consent::OptIn, 0);
        CHECK(!got.list && got.signature == Refusal::NoValidSignature);
        got = fresh.offer_download(envelope("trusted.json", 6, lf, {{&key, key.id()}}), trusted::Copies::Consent::OptIn, 0);
        CHECK(!got.list && got.signature == Refusal::OlderSequence);  // below this run's 7
        got = fresh.offer_download(envelope("trusted.json", 9, lf, {{&key, key.id()}}), trusted::Copies::Consent::OptIn, 12);
        CHECK(!got.list && got.signature == Refusal::OlderSequence);  // below this game folder's 12
        got = fresh.offer_download(envelope("trusted.json", 9, lf, {{&key, key.id()}}, 0, {}, 2),
                                   trusted::Copies::Consent::OptIn, 0);
        CHECK(!got.list && got.signature == Refusal::NewerSchema && got.newer_schema && fresh.newer_schema_seen());
        CHECK(fresh.freshest_kind() == trusted::Copies::Kind::BuiltIn && fresh.approving() == nullptr);

        // A signed payload that is not a valid list: the list's reader refuses it, no sequence noted.
        got = fresh.offer_download(envelope("trusted.json", 20, "{\"schema\": 1}", {{&key, key.id()}}),
                                   trusted::Copies::Consent::OptIn, 0);
        CHECK(!got.list && got.signature == Refusal::None && got.sequence == 0 && !got.error.empty());
        CHECK(sequence_floor(CatalogFile::Trusted, 0) < 20);

        // Without keys the plain file is read, as before the first signing.
        trusted::Copies plain{trusted::List{}};
        const std::shared_ptr<const trusted::List> built_in = plain.holding();
        got = plain.offer_download(lf, trusted::Copies::Consent::ReleaseCheck, 0);
        CHECK(got.list.has_value() && got.sequence == 0 && plain.approving() == nullptr);
        CHECK(got.signature_log == "read without a signature check: this build carries no catalog signing key");
        // ... and shows and warns, but only the built-in copy may hold (ADR 0016 A2).
        CHECK(plain.freshest_kind() == trusted::Copies::Kind::Fetched && plain.holding_kind() == trusted::Copies::Kind::BuiltIn);
        CHECK(plain.holding() == built_in && plain.freshest() != built_in);
        got = plain.offer_download(lf, trusted::Copies::Consent::OptIn, 0);
        CHECK(got.list.has_value() && plain.approving() != nullptr && plain.holding() == built_in);
    });

    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
