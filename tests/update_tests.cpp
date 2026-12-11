// anvil_update (ADR 0026, docs/spec/versioned-install-v1.md): the pin and its
// envelope (§5), the download with its size and SHA-256, staging a package
// with its loader renames and the switch (§6), update-state.toml (§8), staged
// catalog plugins (§7), the `updates` setting (§9) and the facade update.hpp.
// Packages are zips made here, the network a fake Fetch; keys are made with
// CNG for each run. The first argument is version.dll, whose AnvilLoaderAbi
// the loader-ABI case reads.

#include "core/catalog_signature.hpp"
#include "core/json.hpp"
#include "core/versions.hpp"
#include "harness.hpp"
#include "update/fetch.hpp"
#include "update/pin.hpp"
#include "update/plugin_update.hpp"
#include "update/setting.hpp"
#include "update/stage.hpp"
#include "update/staged_plugins.hpp"
#include "update/state.hpp"
#include "update/update.hpp"
#include "updater.hpp"
#include "zip/zip.hpp"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace anvil;
using namespace anvil::update;
namespace fs = std::filesystem;

// ---- files -----------------------------------------------------------------

void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

bool on_disk(const fs::path& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

struct Temp {
    fs::path dir;
    Temp() {
        static int counter = 0;
        dir = fs::temp_directory_path() / ("anvil_update_tests_" + std::to_string(GetCurrentProcessId()) + "_" +
                                           std::to_string(GetTickCount64()) + "_" + std::to_string(++counter));
        fs::create_directories(dir / "anvil");
    }
    ~Temp() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    fs::path anvil() const { return dir / "anvil"; }
};

// A file held open without FILE_SHARE_DELETE: Windows refuses to rename or
// delete it, or a folder above it, while it is held.
struct Held {
    HANDLE handle;
    explicit Held(const fs::path& file)
        : handle(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr)) {
        REQUIRE(handle != INVALID_HANDLE_VALUE);
    }
    ~Held() { release(); }
    void release() {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
        handle = INVALID_HANDLE_VALUE;
    }
};

// ---- hashes and keys -------------------------------------------------------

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

// A P-256 key pair made for this run.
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

    trusted::PublicKey public_key() const {
        trusted::PublicKey key;
        key.id = id_;
        key.point = point_;
        key.added = "2026-12-06";
        return key;
    }
    std::string sign(std::string_view message) const {
        std::string digest = sha256(message);
        unsigned char signature[64] = {};
        ULONG size = 0;
        BCryptSignHash(key_, nullptr, reinterpret_cast<PUCHAR>(digest.data()), 32, signature, sizeof(signature), &size,
                       0);
        return std::string(reinterpret_cast<const char*>(signature), size);
    }
    const std::string& id() const { return id_; }

private:
    BCRYPT_ALG_HANDLE algorithm_ = nullptr;
    BCRYPT_KEY_HANDLE key_ = nullptr;
    std::array<unsigned char, 65> point_{};
    std::string id_;
};

// An envelope as catalog/update.py --sign writes it.
std::string envelope(std::string_view file, int64_t sequence, std::string_view payload, const TestKey& key) {
    Json root = Json::object();
    root.set("schema", Json(int64_t{1}));
    root.set("file", Json(std::string(file)));
    root.set("sequence", Json(sequence));
    root.set("payload", Json(trusted::encode_base64(payload)));
    Json signatures = Json::array();
    Json signature = Json::object();
    signature.set("key", Json(key.id()));
    signature.set("signature",
                  Json(trusted::encode_base64(key.sign(trusted::signed_message(file, sequence, payload)))));
    signatures.push(std::move(signature));
    root.set("signatures", std::move(signatures));
    return write_json(root);
}

// ---- pins, packages and the fake network -----------------------------------

constexpr const char* kPrimary = "https://dl.happydwarf.dev/anvil/";
constexpr const char* kFallback = "https://github.com/happy-dwarf-team/anvil/releases/download/";
constexpr const char* kCatalog = "https://raw.githubusercontent.com/happy-dwarf-team/anvil/main/catalog/";

Artifact artifact_of(const std::string& version, const std::string& name, const std::string& bytes) {
    Artifact a;
    a.url = std::string(kPrimary) + version + "/" + name;
    a.fallback_url = std::string(kFallback) + "v" + version + "/" + name;
    a.size = bytes.size();
    a.sha256 = hex(sha256(bytes));
    return a;
}

std::string pin_json(const std::string& version, const std::string& package, const std::string& manager = "exe",
                     const std::string& extra = {}) {
    const Artifact p = artifact_of(version, "anvil-windows-x64.zip", package);
    const Artifact m = artifact_of(version, "AnvilManager.exe", manager);
    const auto artifact = [](const Artifact& a) {
        return "{\"url\": \"" + a.url + "\", \"fallback_url\": \"" + a.fallback_url +
               "\", \"size\": " + std::to_string(a.size) + ", \"sha256\": \"" + a.sha256 + "\"}";
    };
    return "{\"schema\": 1, \"anvil\": {\"version\": \"" + version + "\", \"tag\": \"v" + version +
           "\", \"package\": " + artifact(p) + ", \"manager\": " + artifact(m) +
           ", \"min_loader_abi\": 1, \"notes\": {\"en\": [\"Faster starts.\", \"Fixes.\"], \"de\": [\"Schneller.\"], "
           "\"xx\": [\"ignored\"]}, \"published\": \"2026-12-08\"" +
           extra + "}, \"future\": true}";
}

struct PackageSpec {
    std::string version = "1.29.0";
    std::string loader = "loader 1.29.0";
    uint32_t loader_abi = 1;
    uint32_t core_min_loader_abi = 1;
    std::map<std::string, std::string> files = {
        {"anvil_core.dll", "core 1.29.0"},
        {"anvil-crash.exe", "crash 1.29.0"},
        {"plugins/anvil-game/plugin.toml", "id = \"anvil-game\"\n"},
    };
    // Changes after the manifest is made, to break it.
    std::map<std::string, std::string> after;
    std::vector<std::pair<std::string, std::string>> extra_entries;
    bool manifest = true;
    bool with_loader = true;
    std::string manifest_version;  // "" = version
};

// A package zip as the release builds it: version.dll, anvil/anvil.toml,
// anvil/plugins/README.txt and anvil/versions/<v>/ with its manifest.txt.
std::string make_package(const PackageSpec& spec) {
    Temp scratch;
    const fs::path folder = scratch.dir / "v";
    for (const auto& [path, bytes] : spec.files) write(folder / fs::path(path), bytes);
    std::string error;
    std::optional<versions::Manifest> manifest =
        versions::manifest_of_folder(folder, spec.manifest_version.empty() ? spec.version : spec.manifest_version,
                                     error);
    REQUIRE(manifest);
    manifest->loader_abi = spec.loader_abi;
    manifest->core_min_loader_abi = spec.core_min_loader_abi;
    std::vector<std::pair<std::string, std::string>> entries;
    if (spec.with_loader) entries.emplace_back("version.dll", spec.loader);
    entries.emplace_back("anvil/anvil.toml", "# defaults\n");
    entries.emplace_back("anvil/plugins/README.txt", "plugins go here\n");
    const std::string prefix = "anvil/versions/" + spec.version + "/";
    std::map<std::string, std::string> files = spec.files;
    for (const auto& [path, bytes] : spec.after) files[path] = bytes;
    for (const auto& [path, bytes] : files) entries.emplace_back(prefix + path, bytes);
    if (spec.manifest) entries.emplace_back(prefix + "manifest.txt", versions::format_manifest(*manifest));
    for (const auto& entry : spec.extra_entries) entries.push_back(entry);
    const std::vector<uint8_t> zip = zip::make_zip(entries);
    REQUIRE(!zip.empty());
    return std::string(zip.begin(), zip.end());
}

fs::path package_file(const Temp& temp, const std::string& bytes, const std::string& name = "package.zip") {
    const fs::path file = temp.dir / "downloads" / name;
    write(file, bytes);
    return file;
}

// A version folder already installed, with its manifest.
void install_version(const fs::path& anvil, const std::string& version) {
    const fs::path folder = versions::version_dir(anvil, version);
    write(folder / "anvil_core.dll", "core " + version);
    std::string error;
    const auto manifest = versions::manifest_of_folder(folder, version, error);
    REQUIRE(manifest);
    write(folder / "manifest.txt", versions::format_manifest(*manifest));
}

void set_current(const fs::path& anvil, const std::string& current, const std::string& previous = {},
                 bool pending = false) {
    versions::CurrentFile file;
    file.current = current;
    file.previous = previous;
    file.pending = pending;
    std::string error;
    REQUIRE(versions::write_current(versions::current_file(anvil), file, error));
}

versions::CurrentFile current_of(const fs::path& anvil) {
    const auto current = versions::read_current(versions::current_file(anvil));
    REQUIRE(current);
    return *current;
}

// The fake network: URLs and their bodies, or failures, and what was asked.
struct FakeNet {
    std::map<std::string, std::string> bodies;
    std::map<std::string, int> statuses;  // an HTTP status other than 200
    std::vector<std::string> asked;
    size_t piece = 7;  // bytes per sink call

    Fetch fetch() {
        return [this](const std::string& url, uint64_t limit, FetchKind, const Sink& sink) {
            asked.push_back(url);
            FetchResult out;
            if (const auto status = statuses.find(url); status != statuses.end()) {
                out.http_status = status->second;
                out.error = "the server answered " + std::to_string(status->second);
                return out;
            }
            const auto body = bodies.find(url);
            if (body == bodies.end()) {
                out.win32 = 12007;  // ERROR_WINHTTP_NAME_NOT_RESOLVED
                out.error = "cannot reach the server (error 12007)";
                return out;
            }
            if (body->second.size() > limit) {
                out.error = "the server sent more than expected";
                return out;
            }
            for (size_t at = 0; at < body->second.size(); at += piece) {
                if (!sink(std::string_view(body->second).substr(at, piece))) {
                    out.cancelled = true;
                    return out;
                }
            }
            out.ok = true;
            return out;
        };
    }
    size_t count(const std::string& url) const { return static_cast<size_t>(std::count(asked.begin(), asked.end(), url)); }
};

Options options_for(const Temp& temp, FakeNet& net) {
    Options options;
    options.game_dir = temp.dir;
    options.fetch = net.fetch();
    options.keys = std::vector<trusted::PublicKey>{};
    options.signatures_required = false;
    options.loader_abi_of = [](const fs::path&) { return 1u; };
    return options;
}

StageOptions stage_options(uint32_t installed_abi = 1) {
    StageOptions options;
    options.loader_abi_of = [installed_abi](const fs::path&) { return installed_abi; };
    return options;
}

}  // namespace

// ---- the pin (§5) ----------------------------------------------------------

TEST_CASE("update: a valid pin parses, unknown keys passed by", "[update][pin]") {
    std::string error;
    const auto pin = parse_pin(pin_json("1.29.0", "zip"), error);
    REQUIRE(pin);
    CHECK(pin->version == "1.29.0");
    CHECK(pin->tag == "v1.29.0");
    CHECK(pin->package.url == "https://dl.happydwarf.dev/anvil/1.29.0/anvil-windows-x64.zip");
    CHECK(pin->package.fallback_url ==
          "https://github.com/happy-dwarf-team/anvil/releases/download/v1.29.0/anvil-windows-x64.zip");
    CHECK(pin->package.size == 3);
    CHECK(pin->manager.url.ends_with("/AnvilManager.exe"));
    CHECK(pin->min_loader_abi == 1);
    CHECK(pin->notes == std::map<std::string, std::vector<std::string>>{
                            {"en", {"Faster starts.", "Fixes."}}, {"de", {"Schneller."}}});
    CHECK(notes_for(*pin, "de") == std::vector<std::string>{"Schneller."});
    CHECK(notes_for(*pin, "pl") == std::vector<std::string>{"Faster starts.", "Fixes."});
    CHECK(notes_for(*pin, "xx") == notes_for(*pin, "en"));  // an unknown code is passed by
    CHECK(pin->published == "2026-12-08");
    // Spec §5: stable releases only.
    CHECK_FALSE(parse_pin(pin_json("1.29.0-rc.1", "zip"), error));
    CHECK(error.find("not a stable release") != std::string::npos);
    CHECK_FALSE(parse_pin(pin_json("1.29.0+build.5", "zip"), error));
    CHECK(error.find("not a stable release") != std::string::npos);
}

TEST_CASE("update: each invalid pin is refused with the member named", "[update][pin]") {
    const std::string good = pin_json("1.29.0", "zip");
    const auto refused = [](const std::string& json, const std::string& names) {
        std::string error;
        CHECK_FALSE(parse_pin(json, error));
        INFO(error);
        CHECK(error.find(names) != std::string::npos);
    };
    const auto replaced = [&](const std::string& from, const std::string& to) {
        std::string json = good;
        const size_t at = json.find(from);
        REQUIRE(at != std::string::npos);
        return json.replace(at, from.size(), to);
    };
    refused("not json", "not JSON");
    refused("[]", "not an object");
    refused(replaced("\"schema\": 1", "\"schema\": 2"), "newer");
    refused(replaced("\"schema\": 1", "\"schema\": 0"), "schema");
    refused("{\"schema\": 1}", "anvil");
    refused(replaced("\"version\": \"1.29.0\"", "\"version\": \"1.29\""), "anvil.version");
    refused(replaced("\"version\": \"1.29.0\"", "\"version\": \"../1.29.0\""), "anvil.version");
    refused(replaced("\"tag\": \"v1.29.0\"", "\"tag\": \"v1.28.0\""), "anvil.tag");
    refused(replaced("https://dl.happydwarf.dev/anvil/1.29.0/anvil-windows-x64.zip",
                     "https://evil.example/anvil/1.29.0/anvil-windows-x64.zip"),
            "anvil.package.url");
    refused(replaced("https://dl.happydwarf.dev/anvil/1.29.0/anvil-windows-x64.zip",
                     "https://dl.happydwarf.dev/anvil/1.28.0/anvil-windows-x64.zip"),
            "anvil.package.url");
    refused(replaced("https://dl.happydwarf.dev/anvil/1.29.0/anvil-windows-x64.zip",
                     "https://dl.happydwarf.dev/anvil/1.29.0/x/anvil-windows-x64.zip"),
            "anvil.package.url");
    refused(replaced("https://dl.happydwarf.dev/anvil/1.29.0/anvil-windows-x64.zip",
                     "https://dl.happydwarf.dev/anvil/1.29.0/anvil.zip?x=1"),
            "anvil.package.url");
    refused(replaced("http", "htt"), "anvil.package.url");
    refused(replaced("releases/download/v1.29.0/anvil-windows-x64.zip", "releases/download/v1.28.0/anvil-windows-x64.zip"),
            "anvil.package.fallback_url");
    refused(replaced("\"size\": 3", "\"size\": 0"), "anvil.package.size");
    refused(replaced("\"size\": 3", "\"size\": 268435457"), "anvil.package.size");
    refused(replaced("\"size\": 3", "\"size\": \"3\""), "anvil.package.size");
    {
        std::string json = good;
        const size_t at = json.find("\"sha256\": \"") + 11;
        json[at] = 'A';
        refused(json, "anvil.package.sha256");
    }
    refused(replaced("\"min_loader_abi\": 1", "\"min_loader_abi\": 0"), "min_loader_abi");
    refused(replaced("\"min_loader_abi\": 1, ", ""), "min_loader_abi");
    refused(replaced("\"published\": \"2026-12-08\"", "\"published\": \"8.12.2026\""), "published");
    refused(replaced("[\"Faster starts.\", \"Fixes.\"]", "\"Faster starts.\""), "anvil.notes.en");
    refused(replaced("\"Fixes.\"", "\"" + std::string(301, 'x') + "\""), "anvil.notes.en[1]");
    refused(replaced("\"Fixes.\"", "\"\""), "anvil.notes.en[1]");
    refused(replaced("\"Fixes.\"", "3"), "anvil.notes.en[1]");
    refused(replaced("\"Schneller.\"", "\"two\xE2\x80\xA8lines\""), "anvil.notes.de[0]");  // U+2028
    refused(replaced("\"Schneller.\"", "\"two\xE2\x80\xA9lines\""), "anvil.notes.de[0]");  // U+2029
    refused(replaced("\"Schneller.\"", "\"next\xC2\x85line\""), "anvil.notes.de[0]");    // U+0085
    refused(replaced("\"Schneller.\"", "\"del\x7F\""), "anvil.notes.de[0]");
    refused(replaced("\"Schneller.\"", "\"bell\\u0007\""), "anvil.notes.de[0]");
    refused(replaced("\"Schneller.\"", "\"tab\\tbed\""), "anvil.notes.de[0]");
    refused(replaced("\"Schneller.\"", "\"bad \xC3\""), "anvil.notes.de[0]");  // not UTF-8
    refused(replaced("\"en\": ", "\"fr\": "), "anvil.notes.en is missing");
    refused(replaced("{\"en\": [\"Faster starts.\", \"Fixes.\"], \"de\": [\"Schneller.\"], "
                     "\"xx\": [\"ignored\"]}",
                     "[\"Faster starts.\"]"),
            "anvil.notes is not an object");
    refused(replaced("\"notes\": ", "\"note\": "), "anvil.notes is missing");
    refused(replaced("https://dl.happydwarf.dev/anvil/1.29.0/AnvilManager.exe",
                     "https://dl.happydwarf.dev/anvil/1.29.0/anvil-windows-x64.zip"),
            "anvil.manager.url");
    {
        // A list may be empty; the reader falls back to en.
        std::string error;
        const auto empty = parse_pin(replaced("[\"Schneller.\"]", "[]"), error);
        INFO(error);
        REQUIRE(empty);
        CHECK(empty->notes.at("de").empty());
        CHECK(notes_for(*empty, "de") == empty->notes.at("en"));
    }
    {
        std::string many;
        for (int i = 0; i < 21; ++i) many += std::string(i ? ", " : "") + "\"n\"";
        refused(replaced("\"Faster starts.\", \"Fixes.\"", many), "anvil.notes.en has more than 20");
        std::string twenty;
        for (int i = 0; i < 20; ++i) twenty += std::string(i ? ", " : "") + "\"n\"";
        std::string error;
        CHECK(parse_pin(replaced("\"Faster starts.\", \"Fixes.\"", twenty), error));
    }
    {
        // 300 characters of two bytes each are 300, not 600.
        std::string note;
        for (int i = 0; i < 300; ++i) note += "\xC3\xA9";
        std::string error;
        CHECK(parse_pin(replaced("\"Fixes.\"", "\"" + note + "\""), error));
    }
    refused(replaced("\"manager\": ", "\"other\": "), "anvil.manager");
}

TEST_CASE("update: \"anvil\": null pins nothing", "[update][pin]") {
    std::string error = "before";
    bool no_pin = false;
    CHECK_FALSE(parse_pin("{\"schema\": 1, \"anvil\": null}", error, &no_pin));
    CHECK(error.empty());
    CHECK(no_pin);
    CHECK_FALSE(parse_pin("{\"schema\": 1, \"anvil\": 3}", error, &no_pin));
    CHECK_FALSE(no_pin);
    CHECK(error.find("anvil is not an object") != std::string::npos);
    FakeNet net;
    net.bodies[std::string(kCatalog) + "anvil.json"] = "{\"schema\": 1, \"anvil\": null}";
    const PinFetch got = fetch_pin(net.fetch(), PinTrust::FromMain, 0, {}, false);
    CHECK(got.ok());
    CHECK_FALSE(got.pin);
}

TEST_CASE("update: a pin is offered when newer and not declined", "[update][pin]") {
    std::string error;
    const auto pin = parse_pin(pin_json("1.29.0", "zip"), error);
    REQUIRE(pin);
    CHECK(pin_is_newer(*pin, "1.28.3"));
    CHECK(pin_is_newer(*pin, "1.29.0-rc.1"));
    CHECK(pin_is_newer(*pin, ""));
    CHECK_FALSE(pin_is_newer(*pin, "1.29.0"));
    CHECK_FALSE(pin_is_newer(*pin, "1.30.0"));
    CHECK_FALSE(pin_is_newer(*pin, "1.28.3", "1.29.0"));
    CHECK(pin_is_newer(*pin, "1.28.3", "1.28.4"));
}

TEST_CASE("update: the pin from main, plain or in its envelope", "[update][pin]") {
    const std::string json = pin_json("1.29.0", "zip");
    const TestKey key;
    const TestKey other;
    const std::vector<trusted::PublicKey> keys{key.public_key()};
    const std::string plain_url = std::string(kCatalog) + "anvil.json";
    const std::string signed_url = std::string(kCatalog) + "anvil.signed.json";

    SECTION("without keys, notify and the Manager read the plain anvil.json") {
        FakeNet net;
        net.bodies[plain_url] = json;
        const PinFetch got = fetch_pin(net.fetch(), PinTrust::FromMain, 0, {}, false);
        REQUIRE(got.ok());
        CHECK(got.pin->version == "1.29.0");
        CHECK_FALSE(got.verified);
        CHECK(got.url == plain_url);
        CHECK(got.log.find("without a signature check") != std::string::npos);
        // With the build's own keys (catalog/keys.json): when it lists one, only the envelope is asked for.
        const PinFetch built = fetch_pin(net.fetch(), PinTrust::FromMain, 0);
        CHECK(built.ok() == !trusted::signatures_required());
        CHECK(built.url == (trusted::signatures_required() ? signed_url : plain_url));
    }
    SECTION("auto needs a key: unavailable without one, nothing fetched") {
        FakeNet net;
        const PinFetch got = fetch_pin(net.fetch(), PinTrust::Signed, 0, {}, false);
        CHECK(got.error == Error::PinUnsigned);
        CHECK(net.asked.empty());
    }
    SECTION("with keys, both read the envelope and verify it") {
        FakeNet net;
        net.bodies[signed_url] = envelope("anvil.json", 5, json, key);
        for (const PinTrust trust : {PinTrust::FromMain, PinTrust::Signed}) {
            const PinFetch got = fetch_pin(net.fetch(), trust, 0, keys, true);
            REQUIRE(got.ok());
            CHECK(got.verified);
            CHECK(got.sequence == 5);
            CHECK(got.pin->version == "1.29.0");
        }
        CHECK(net.count(plain_url) == 0);
    }
    SECTION("auto reads the envelope even where the build would read plain files") {
        FakeNet net;
        net.bodies[signed_url] = envelope("anvil.json", 5, json, key);
        net.bodies[plain_url] = json;
        const PinFetch got = fetch_pin(net.fetch(), PinTrust::Signed, 0, keys, false);
        REQUIRE(got.ok());
        CHECK(got.verified);
        CHECK(net.count(plain_url) == 0);
    }
    SECTION("an envelope that does not verify is refused, with no fallback") {
        FakeNet net;
        net.bodies[plain_url] = json;
        for (const std::string& body : {envelope("anvil.json", 5, json, other), envelope("plugins.json", 5, json, key),
                                        envelope("anvil.json", 3, json, key), json}) {
            net.bodies[signed_url] = body;
            const PinFetch got = fetch_pin(net.fetch(), PinTrust::FromMain, 4, keys, true);
            CHECK(got.error == Error::PinUnsigned);
            CHECK_FALSE(got.pin);
        }
        CHECK(net.count(plain_url) == 0);
    }
    SECTION("offline, an HTTP error and an invalid payload") {
        FakeNet net;
        CHECK(fetch_pin(net.fetch(), PinTrust::FromMain, 0, {}, false).error == Error::Offline);
        net.statuses[plain_url] = 404;
        const PinFetch missing = fetch_pin(net.fetch(), PinTrust::FromMain, 0, {}, false);
        CHECK(missing.error == Error::PinInvalid);
        CHECK(missing.http_status == 404);
        net.statuses.clear();
        net.bodies[signed_url] = envelope("anvil.json", 5, "{\"schema\": 1}", key);
        const PinFetch invalid = fetch_pin(net.fetch(), PinTrust::Signed, 0, keys, true);
        CHECK(invalid.error == Error::PinInvalid);
        CHECK_FALSE(invalid.verified);
    }
}

// ---- the download ----------------------------------------------------------

TEST_CASE("update: the download checks size and SHA-256, url then fallback_url", "[update][download]") {
    Temp temp;
    const std::string bytes = "the package bytes, a few pieces long";
    const Artifact artifact = artifact_of("1.29.0", "anvil-windows-x64.zip", bytes);
    const fs::path dir = update_dir(temp.anvil());
    const fs::path file = dir / "anvil-windows-x64.zip";
    const fs::path part = dir / "anvil-windows-x64.zip.part";

    SECTION("from the url, with progress to the size") {
        FakeNet net;
        net.bodies[artifact.url] = bytes;
        std::vector<uint64_t> seen;
        const DownloadResult got = download(net.fetch(), artifact, dir, "anvil-windows-x64.zip",
                                            [&](uint64_t done, uint64_t total) {
                                                CHECK(total == bytes.size());
                                                seen.push_back(done);
                                            });
        REQUIRE(got.ok());
        CHECK(got.file == file);
        CHECK(read(file) == bytes);
        CHECK_FALSE(on_disk(part));
        REQUIRE(!seen.empty());
        CHECK(seen.back() == bytes.size());
        CHECK(net.count(artifact.fallback_url) == 0);
    }
    SECTION("the fallback when the url is unreachable or wrong") {
        for (const bool wrong : {false, true}) {
            FakeNet net;
            if (wrong) net.bodies[artifact.url] = "not the package bytes at all, other ones";
            net.bodies[artifact.fallback_url] = bytes;
            const DownloadResult got = download(net.fetch(), artifact, dir, "anvil-windows-x64.zip");
            REQUIRE(got.ok());
            CHECK(read(file) == bytes);
            CHECK(got.log.size() == 2);
        }
    }
    SECTION("a wrong hash, a short body and a long one from both: nothing kept") {
        std::string same_size = bytes;
        same_size[0] = 'T';
        for (const std::string& body : {same_size, bytes.substr(1)}) {
            FakeNet net;
            net.bodies[artifact.url] = body;
            net.bodies[artifact.fallback_url] = body;
            const DownloadResult got = download(net.fetch(), artifact, dir, "other.zip");
            CHECK(got.error == Error::HashMismatch);
            CHECK_FALSE(on_disk(dir / "other.zip"));
            CHECK_FALSE(on_disk(dir / "other.zip.part"));
        }
        FakeNet net;
        net.bodies[artifact.url] = bytes + "x";
        net.statuses[artifact.fallback_url] = 404;
        const DownloadResult got = download(net.fetch(), artifact, dir, "other.zip");
        CHECK(got.error == Error::DownloadFailed);
        CHECK(got.http_status == 404);
        CHECK(got.log.front().find("more bytes than the pin's") != std::string::npos);
        CHECK_FALSE(on_disk(dir / "other.zip.part"));
    }
    SECTION("offline") {
        FakeNet net;
        const DownloadResult got = download(net.fetch(), artifact, dir, "other.zip");
        CHECK(got.error == Error::Offline);
        CHECK(got.win32 == 12007);
        CHECK(net.asked.size() == 2);
    }
    SECTION("a cancel stops at once and leaves no part file") {
        FakeNet net;
        net.bodies[artifact.url] = bytes;
        int pieces = 0;
        const DownloadResult got =
            download(net.fetch(), artifact, dir, "other.zip", [&](uint64_t, uint64_t) { ++pieces; },
                     [&] { return pieces >= 2; });
        CHECK(got.error == Error::Cancelled);
        CHECK(pieces == 2);
        CHECK_FALSE(on_disk(dir / "other.zip.part"));
        CHECK(net.count(artifact.fallback_url) == 0);
        const DownloadResult before = download(net.fetch(), artifact, dir, "other.zip", {}, [] { return true; });
        CHECK(before.error == Error::Cancelled);
    }
}

// ---- staging (§6) ----------------------------------------------------------

TEST_CASE("update: a package is staged beside the running version and switched", "[update][stage]") {
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    set_current(temp.anvil(), "1.28.0", "1.27.0");
    write(temp.dir / "version.dll", "loader 1.28.0");
    write(versions::version_dir(temp.anvil(), "1.28.0") / "version.dll.retired", "loader 1.27.0");
    const std::string core_before = read(versions::version_dir(temp.anvil(), "1.28.0") / "anvil_core.dll");
    // A leftover staging folder of the same version goes first.
    write(versions::versions_dir(temp.anvil()) / "1.29.0.staging" / "stale.txt", "stale");

    std::vector<Step> steps;
    StageOptions options = stage_options();
    options.expected_version = "1.29.0";
    options.running_version = "1.28.0";
    options.progress = [&](Step step, uint64_t, uint64_t) {
        if (steps.empty() || steps.back() != step) steps.push_back(step);
    };
    const StageResult r = stage_package(temp.dir, package_file(temp, make_package({})), options);
    INFO(r.message);
    REQUIRE(r.ok());
    CHECK(r.version == "1.29.0");
    CHECK_FALSE(r.kept_existing);
    CHECK(r.loader == LoaderStep::Replaced);
    CHECK(r.switched);
    CHECK(r.wrote_anvil_toml);
    CHECK(steps == std::vector<Step>{Step::Unpack, Step::VerifyManifest, Step::Stage, Step::Loader, Step::Switch});

    const fs::path folder = versions::version_dir(temp.anvil(), "1.29.0");
    CHECK(versions::check_full(folder, "1.29.0").empty());
    CHECK(read(folder / "anvil_core.dll") == "core 1.29.0");
    CHECK_FALSE(on_disk(versions::versions_dir(temp.anvil()) / "1.29.0.staging"));
    CHECK_FALSE(on_disk(folder / "version.dll.next"));
    CHECK(read(temp.dir / "version.dll") == "loader 1.29.0");
    // The old loader is retired into the version it came with; the older retired one went.
    CHECK(read(versions::version_dir(temp.anvil(), "1.28.0") / "version.dll.retired") == "loader 1.28.0");
    // Nothing of the running version changed.
    CHECK(read(versions::version_dir(temp.anvil(), "1.28.0") / "anvil_core.dll") == core_before);
    const versions::CurrentFile current = current_of(temp.anvil());
    CHECK(current.current == "1.29.0");
    CHECK(current.previous == "1.28.0");
    CHECK(current.pending);
    CHECK(current.pending_starts == 0);
    CHECK(read(temp.anvil() / "anvil.toml") == "# defaults\n");
    const UpdateState state = read_update_state(temp.anvil());
    CHECK(state.staged == "1.29.0");
    CHECK(state.previous_before_switch == "1.27.0");
    CHECK(state.loader_waiting.empty());
    CHECK(state.error.empty());

    SECTION("staged again: the folder is kept, nothing switches, anvil.toml stays the player's") {
        write(temp.anvil() / "anvil.toml", "mine\n");
        const StageResult again = stage_package(temp.dir, package_file(temp, make_package({})), stage_options());
        REQUIRE(again.ok());
        CHECK(again.kept_existing);
        CHECK(again.loader == LoaderStep::Same);
        CHECK_FALSE(again.switched);
        CHECK(again.not_switched == "it is the current version already");
        CHECK_FALSE(again.wrote_anvil_toml);
        CHECK(read(temp.anvil() / "anvil.toml") == "mine\n");
    }
    SECTION("a newer one while 1.29.0 is pending keeps 1.28.0 as the fallback") {
        PackageSpec spec;
        spec.version = "1.29.1";
        spec.loader = "loader 1.29.0";
        spec.files["anvil_core.dll"] = "core 1.29.1";
        const StageResult next = stage_package(temp.dir, package_file(temp, make_package(spec)), stage_options());
        REQUIRE(next.ok());
        CHECK(next.loader == LoaderStep::Same);
        CHECK(current_of(temp.anvil()).current == "1.29.1");
        CHECK(current_of(temp.anvil()).previous == "1.28.0");
    }
}

TEST_CASE("update: a first install, without current.toml or a loader", "[update][stage]") {
    Temp temp;
    const StageResult r = stage_package(temp.dir, package_file(temp, make_package({})), stage_options(0));
    INFO(r.message);
    REQUIRE(r.ok());
    CHECK(r.loader == LoaderStep::Replaced);
    CHECK(read(temp.dir / "version.dll") == "loader 1.29.0");
    const versions::CurrentFile current = current_of(temp.anvil());
    CHECK(current.current == "1.29.0");
    CHECK(current.previous.empty());
}

TEST_CASE("update: each package the staging refuses", "[update][stage]") {
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    set_current(temp.anvil(), "1.28.0");
    write(temp.dir / "version.dll", "loader 1.28.0");
    const auto refused = [&](const std::string& package, Error error, const std::string& names,
                             StageOptions options = stage_options()) {
        const StageResult r = stage_package(temp.dir, package_file(temp, package), options);
        INFO(r.message);
        CHECK(r.error == error);
        CHECK(r.message.find(names) != std::string::npos);
        // Nothing changed: no folder, no staging, the same loader and current.toml.
        CHECK_FALSE(on_disk(versions::version_dir(temp.anvil(), "1.29.0")));
        CHECK_FALSE(on_disk(versions::versions_dir(temp.anvil()) / "1.29.0.staging"));
        CHECK(read(temp.dir / "version.dll") == "loader 1.28.0");
        CHECK(current_of(temp.anvil()).current == "1.28.0");
        CHECK(read_update_state(temp.anvil()).error == r.message);
    };
    refused("not a zip", Error::ZipRefused, "not a zip");
    {
        PackageSpec spec;
        spec.extra_entries = {{"../evil.dll", "x"}};
        refused(make_package(spec), Error::ZipRefused, "'..'");
    }
    {
        PackageSpec spec;
        spec.extra_entries = {{"anvil/versions/1.29.0/Anvil_Core.dll", "x"}};
        refused(make_package(spec), Error::ZipRefused, "twice");
    }
    {
        PackageSpec spec;
        spec.extra_entries = {{"anvil/versions/1.30.0/anvil_core.dll", "x"}};
        refused(make_package(spec), Error::ZipRefused, "2 version folders");
    }
    {
        PackageSpec spec;
        spec.extra_entries = {{"anvil/versions/current.toml", "current = \"1.29.0\""}};
        refused(make_package(spec), Error::ZipRefused, "outside a version folder");
    }
    {
        PackageSpec spec;
        spec.with_loader = false;
        refused(make_package(spec), Error::ZipRefused, "no version.dll");
    }
    {
        StageOptions options = stage_options();
        options.expected_version = "1.29.1";
        refused(make_package({}), Error::ZipRefused, "the pin says 1.29.1", options);
    }
    {
        PackageSpec spec;
        spec.loader_abi = 1;
        spec.core_min_loader_abi = 2;
        refused(make_package(spec), Error::ZipRefused, "cannot start its own core");
    }
    {
        StageOptions options = stage_options();
        options.expected_min_loader_abi = 2;
        refused(make_package({}), Error::ManifestMismatch, "the pin says 2", options);
    }
    {
        PackageSpec spec;
        spec.manifest = false;
        refused(make_package(spec), Error::ManifestMismatch, "no manifest.txt");
    }
    {
        PackageSpec spec;
        spec.manifest_version = "1.29.1";
        refused(make_package(spec), Error::ManifestMismatch, "names 1.29.1");
    }
    {
        PackageSpec spec;
        spec.after = {{"anvil_core.dll", "core 1.29.0, changed"}};
        refused(make_package(spec), Error::ManifestMismatch, "fails its manifest");
    }
    {
        PackageSpec spec;
        spec.after = {{"plugins/extra.txt", "not listed"}};
        refused(make_package(spec), Error::ManifestMismatch, "fails its manifest");
    }
}

TEST_CASE("update: an existing version folder is kept, replaced or left", "[update][stage]") {
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    set_current(temp.anvil(), "1.28.0");
    write(temp.dir / "version.dll", "loader 1.29.0");
    const fs::path folder = versions::version_dir(temp.anvil(), "1.29.0");

    SECTION("a damaged one that does not run is replaced") {
        write(folder / "anvil_core.dll", "damaged");
        write(folder / "manifest.txt", "anvil-manifest 1\n");
        const StageResult r = stage_package(temp.dir, package_file(temp, make_package({})), stage_options());
        REQUIRE(r.ok());
        CHECK_FALSE(r.kept_existing);
        CHECK(read(folder / "anvil_core.dll") == "core 1.29.0");
    }
    SECTION("the running version's folder is never rewritten") {
        set_current(temp.anvil(), "1.28.0");
        write(folder / "anvil_core.dll", "damaged");
        StageOptions options = stage_options();
        options.running_version = "1.29.0";
        const StageResult r = stage_package(temp.dir, package_file(temp, make_package({})), options);
        CHECK(r.error == Error::ManifestMismatch);
        CHECK(r.message.find("running version") != std::string::npos);
        CHECK(read(folder / "anvil_core.dll") == "damaged");
    }
    SECTION("a valid one with the loader's leftovers is kept") {
        StageResult first = stage_package(temp.dir, package_file(temp, make_package({})), stage_options());
        REQUIRE(first.ok());
        write(folder / "version.dll.retired", "an old loader");
        set_current(temp.anvil(), "1.28.0");
        const StageResult r = stage_package(temp.dir, package_file(temp, make_package({})), stage_options());
        REQUIRE(r.ok());
        CHECK(r.kept_existing);
        CHECK(r.switched);
    }
    SECTION("a kept one: a leftover staging folder goes too") {
        REQUIRE(stage_package(temp.dir, package_file(temp, make_package({})), stage_options()).ok());
        set_current(temp.anvil(), "1.28.0");
        write(versions::versions_dir(temp.anvil()) / "1.29.0.staging" / "half.dll", "half");
        const StageResult r = stage_package(temp.dir, package_file(temp, make_package({})), stage_options());
        REQUIRE(r.ok());
        CHECK(r.kept_existing);
        CHECK_FALSE(on_disk(versions::versions_dir(temp.anvil()) / "1.29.0.staging"));
    }
    SECTION("a whole folder whose manifest.txt is not the package's is replaced") {
        install_version(temp.anvil(), "1.29.0");  // valid, but its own manifest
        REQUIRE(versions::check_at_start(folder, "1.29.0").empty());
        const StageResult r = stage_package(temp.dir, package_file(temp, make_package({})), stage_options());
        REQUIRE(r.ok());
        CHECK_FALSE(r.kept_existing);
        CHECK(read(folder / "anvil_core.dll") == "core 1.29.0");
        CHECK(on_disk(folder / "anvil-crash.exe"));
    }
    SECTION("a folder matching a package without anvil_core.dll is not kept") {
        PackageSpec spec;
        spec.files.erase("anvil_core.dll");
        const fs::path zip = package_file(temp, make_package(spec));
        std::string error;
        const auto archive = zip::ZipArchive::open_file(zip, error);
        REQUIRE(archive);
        for (const zip::ZipEntry& entry : archive->entries()) {
            if (!entry.path.starts_with("anvil/versions/1.29.0/")) continue;
            write(folder / fs::path(entry.path.substr(22)), *archive->read(entry, error));
        }
        const StageResult r = stage_package(temp.dir, zip, stage_options());
        INFO(r.message);
        CHECK_FALSE(r.kept_existing);
        CHECK(r.error == Error::ManifestMismatch);
        CHECK(r.message.find("anvil_core.dll") != std::string::npos);
    }
}

TEST_CASE("update: a loader that cannot be renamed waits, and its next try", "[update][stage]") {
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    set_current(temp.anvil(), "1.28.0");
    write(temp.dir / "version.dll", "loader 1.28.0");
    const fs::path next = versions::version_dir(temp.anvil(), "1.29.0") / "version.dll.next";

    SECTION("a core the old loader starts is switched to all the same") {
        Held held(temp.dir / "version.dll");
        const StageResult r = stage_package(temp.dir, package_file(temp, make_package({})), stage_options(1));
        INFO(r.message);
        REQUIRE(r.ok());
        CHECK(r.loader == LoaderStep::Waiting);
        CHECK(r.switched);
        CHECK(r.win32 != 0);
        CHECK(read(temp.dir / "version.dll") == "loader 1.28.0");
        CHECK(read(next) == "loader 1.29.0");
        CHECK(read_update_state(temp.anvil()).loader_waiting == "1.29.0");
        held.release();
        const StageResult again = place_waiting_loader(temp.dir, stage_options(1));
        REQUIRE(again.ok());
        CHECK(again.loader == LoaderStep::Replaced);
        CHECK_FALSE(again.switched);  // current already
        CHECK(read(temp.dir / "version.dll") == "loader 1.29.0");
        CHECK(read_update_state(temp.anvil()).loader_waiting.empty());
    }
    SECTION("a core that needs the new loader is staged, not switched, until it is in place") {
        PackageSpec spec;
        spec.loader_abi = 2;
        spec.core_min_loader_abi = 2;
        Held held(temp.dir / "version.dll");
        const StageResult r = stage_package(temp.dir, package_file(temp, make_package(spec)), stage_options(1));
        CHECK(r.error == Error::LoaderWaiting);
        CHECK(r.loader == LoaderStep::Waiting);
        CHECK_FALSE(r.switched);
        CHECK(r.not_switched.find("needs loader ABI 2") != std::string::npos);
        CHECK(current_of(temp.anvil()).current == "1.28.0");
        CHECK(on_disk(versions::version_dir(temp.anvil(), "1.29.0")));
        const UpdateState state = read_update_state(temp.anvil());
        CHECK(state.loader_waiting == "1.29.0");
        CHECK(state.staged.empty());
        // Still held: it waits again.
        CHECK(place_waiting_loader(temp.dir, stage_options(1)).error == Error::LoaderWaiting);
        held.release();
        const StageResult again = place_waiting_loader(temp.dir, stage_options(1));
        REQUIRE(again.ok());
        CHECK(again.loader == LoaderStep::Replaced);
        CHECK(again.switched);
        CHECK(current_of(temp.anvil()).current == "1.29.0");
        CHECK(current_of(temp.anvil()).previous == "1.28.0");
        CHECK(read_update_state(temp.anvil()).staged == "1.29.0");
    }
    SECTION("another loader's version.dll stays: the player switched to Harmony (design §2)") {
        const std::string harmony = read(ANVIL_FAKE_HARMONY);
        write(temp.dir / "version.dll", harmony);
        write(temp.dir / "version.dll.anvil", "loader 1.28.0");
        const StageResult r = stage_package(temp.dir, package_file(temp, make_package({})), stage_options(1));
        CHECK(r.loader == LoaderStep::Waiting);
        CHECK(read(temp.dir / "version.dll") == harmony);
        CHECK(read_update_state(temp.anvil()).loader_waiting == "1.29.0");
        // Switched back: the next run puts the new loader in place.
        write(temp.dir / "version.dll", "loader 1.28.0");
        const StageResult again = place_waiting_loader(temp.dir, stage_options(1));
        CHECK(again.loader == LoaderStep::Replaced);
        CHECK(read(temp.dir / "version.dll") == "loader 1.29.0");
    }
    SECTION("a held .next leaves the old loader where it is") {
        REQUIRE(stage_package(temp.dir, package_file(temp, make_package({})), stage_options()).ok());
        // A newer .next waits and is held: the old loader does not move aside for it (#858).
        write(temp.dir / "version.dll", "loader 1.28.0");
        write(next, "loader 1.29.0");
        UpdateState state = read_update_state(temp.anvil());
        state.loader_waiting = "1.29.0";
        std::string error;
        REQUIRE(write_update_state(temp.anvil(), state, error));
        Held held(next);
        const StageResult r = place_waiting_loader(temp.dir, stage_options(1));
        CHECK(r.loader == LoaderStep::Waiting);
        CHECK(read(temp.dir / "version.dll") == "loader 1.28.0");
        CHECK(on_disk(next));
        CHECK(read_update_state(temp.anvil()).loader_waiting == "1.29.0");
    }
    SECTION("the loader's state is written before its first rename") {
        bool checked = false;
        StageOptions options = stage_options();
        options.before_move = [&](const fs::path& from) {
            if (from.filename() != "version.dll.next") return;
            // The wait for a scanner to let go of .next comes before the old loader moves (#858):
            // the folder keeps a version.dll meanwhile, and update-state.toml names the .next already.
            CHECK(read(temp.dir / "version.dll") == "loader 1.28.0");
            CHECK(read_update_state(temp.anvil()).loader_waiting == "1.29.0");
            checked = true;
        };
        REQUIRE(stage_package(temp.dir, package_file(temp, make_package({})), options).ok());
        CHECK(checked);
        CHECK(read_update_state(temp.anvil()).loader_waiting.empty());
        // The crash itself: no version.dll, the .next and the record are there.
        std::error_code ec;
        fs::rename(temp.dir / "version.dll", next, ec);
        REQUIRE_FALSE(ec);
        UpdateState state = read_update_state(temp.anvil());
        state.loader_waiting = "1.29.0";
        std::string error;
        REQUIRE(write_update_state(temp.anvil(), state, error));
        const StageResult again = place_waiting_loader(temp.dir, stage_options());
        REQUIRE(again.ok());
        CHECK(again.loader == LoaderStep::Replaced);
        CHECK(read(temp.dir / "version.dll") == "loader 1.29.0");
    }
    SECTION("a folder retention took part of: stage it again") {
        {
            Held held(temp.dir / "version.dll");
            REQUIRE(stage_package(temp.dir, package_file(temp, make_package({})), stage_options()).ok());
        }
        REQUIRE(read_update_state(temp.anvil()).loader_waiting == "1.29.0");
        set_current(temp.anvil(), "1.28.0");
        std::error_code ec;
        fs::remove(versions::version_dir(temp.anvil(), "1.29.0") / "anvil_core.dll", ec);
        const StageResult r = place_waiting_loader(temp.dir, stage_options());
        CHECK(r.error == Error::FileError);
        CHECK(r.message.find("stage the version again") != std::string::npos);
        CHECK(read(temp.dir / "version.dll") == "loader 1.28.0");
        CHECK(current_of(temp.anvil()).current == "1.28.0");
        CHECK(read_update_state(temp.anvil()).loader_waiting.empty());
    }
    SECTION("switched already: only the loader goes in, current.toml is not written") {
        {
            Held held(temp.dir / "version.dll");
            REQUIRE(stage_package(temp.dir, package_file(temp, make_package({})), stage_options()).ok());
        }
        versions::CurrentFile current = current_of(temp.anvil());
        REQUIRE(current.current == "1.29.0");
        current.pending_starts = 1;  // it started once, still pending
        std::string error;
        REQUIRE(versions::write_current(versions::current_file(temp.anvil()), current, error));
        const StageResult r = place_waiting_loader(temp.dir, stage_options());
        REQUIRE(r.ok());
        CHECK(r.loader == LoaderStep::Replaced);
        CHECK_FALSE(r.switched);
        CHECK(current_of(temp.anvil()).pending);
        CHECK(current_of(temp.anvil()).pending_starts == 1);
    }
    SECTION("a waiting version that was declined, rolled back from or is older is dropped") {
        {
            Held held(temp.dir / "version.dll");
            REQUIRE(stage_package(temp.dir, package_file(temp, make_package({})), stage_options()).ok());
        }
        // "Keep 1.28.0": unswitch ends the wait.
        REQUIRE(unswitch(temp.dir).empty());
        UpdateState state = read_update_state(temp.anvil());
        CHECK(state.loader_waiting.empty());
        CHECK(state.declined == "1.29.0");
        // Were it still recorded, notify and auto would not switch, nor clear declined.
        state.loader_waiting = "1.29.0";
        std::string error;
        REQUIRE(write_update_state(temp.anvil(), state, error));
        StageResult r = place_waiting_loader(temp.dir, stage_options());
        CHECK(r.ok());
        CHECK(r.loader == LoaderStep::Same);
        CHECK(r.not_switched == "the player declined it");
        CHECK(current_of(temp.anvil()).current == "1.28.0");
        CHECK(read(temp.dir / "version.dll") == "loader 1.28.0");
        CHECK(read_update_state(temp.anvil()).declined == "1.29.0");
        CHECK(read_update_state(temp.anvil()).loader_waiting.empty());
        CHECK_FALSE(on_disk(next));

        // Rolled back from twice: no switch back, and read_state ends the wait.
        write(next, "loader 1.29.0");
        state = read_update_state(temp.anvil());
        state.declined.clear();
        state.loader_waiting = "1.29.0";
        REQUIRE(write_update_state(temp.anvil(), state, error));
        versions::CurrentFile rolled;
        rolled.current = "1.28.0";
        rolled.rolled_back_from = "1.29.0";
        REQUIRE(versions::write_current(versions::current_file(temp.anvil()), rolled, error));
        r = place_waiting_loader(temp.dir, stage_options());
        CHECK(r.ok());
        CHECK(r.not_switched == "it was rolled back from");
        CHECK(current_of(temp.anvil()).current == "1.28.0");
        write(next, "loader 1.29.0");
        REQUIRE(write_update_state(temp.anvil(), state, error));
        CHECK(read_state(temp.dir).update.loader_waiting.empty());
        CHECK(read_update_state(temp.anvil()).loader_waiting.empty());

        // An older version than the current one: never a downgrade.
        install_version(temp.anvil(), "1.30.0");
        set_current(temp.anvil(), "1.30.0", "1.28.0");
        REQUIRE(write_update_state(temp.anvil(), state, error));
        r = place_waiting_loader(temp.dir, stage_options());
        CHECK(r.ok());
        CHECK(r.not_switched == "the current 1.30.0 is newer");
        CHECK(current_of(temp.anvil()).current == "1.30.0");
        CHECK(read(temp.dir / "version.dll") == "loader 1.28.0");
    }
    SECTION("by_player, a declined version's waiting loader goes in and it is switched to") {
        {
            Held held(temp.dir / "version.dll");
            REQUIRE(stage_package(temp.dir, package_file(temp, make_package({})), stage_options()).ok());
        }
        REQUIRE(unswitch(temp.dir).empty());
        UpdateState state = read_update_state(temp.anvil());
        state.loader_waiting = "1.29.0";
        std::string error;
        REQUIRE(write_update_state(temp.anvil(), state, error));
        StageOptions options = stage_options();
        options.by_player = true;
        const StageResult r = place_waiting_loader(temp.dir, options);
        REQUIRE(r.ok());
        CHECK(r.switched);
        CHECK(current_of(temp.anvil()).current == "1.29.0");
        CHECK(read_update_state(temp.anvil()).declined.empty());
    }
    SECTION("nothing waits") {
        const StageResult r = place_waiting_loader(temp.dir, stage_options());
        CHECK(r.ok());
        CHECK(r.loader == LoaderStep::Same);
    }
}

TEST_CASE("update: a cancel stops staging until the loader step starts", "[update][stage]") {
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    set_current(temp.anvil(), "1.28.0");
    write(temp.dir / "version.dll", "loader 1.28.0");
    for (const Step at : {Step::Unpack, Step::VerifyManifest, Step::Stage, Step::Loader, Step::Switch}) {
        Temp fresh;
        install_version(fresh.anvil(), "1.28.0");
        set_current(fresh.anvil(), "1.28.0");
        write(fresh.dir / "version.dll", "loader 1.28.0");
        bool cancel = false;
        StageOptions options = stage_options();
        // Cancelled once the step before `at` ends.
        options.progress = [&](Step step, uint64_t done, uint64_t total) {
            if (static_cast<int>(step) == static_cast<int>(at) - 1 && done == total) cancel = true;
        };
        options.cancelled = [&] { return cancel; };
        if (at == Step::Unpack) cancel = true;
        const StageResult r = stage_package(fresh.dir, package_file(fresh, make_package({})), options);
        INFO(step_name(at));
        CHECK_FALSE(on_disk(versions::versions_dir(fresh.anvil()) / "1.29.0.staging"));
        CHECK(read_update_state(fresh.anvil()).error.empty());
        CHECK(read_update_state(fresh.anvil()).loader_waiting.empty());
        if (at == Step::Switch) {
            // Cancelled once Loader started: the loader and the switch finish.
            CHECK(r.ok());
            CHECK(current_of(fresh.anvil()).current == "1.29.0");
            CHECK(read(fresh.dir / "version.dll") == "loader 1.29.0");
            continue;
        }
        CHECK(r.error == Error::Cancelled);
        CHECK(current_of(fresh.anvil()).current == "1.28.0");
        CHECK(on_disk(versions::version_dir(fresh.anvil(), "1.29.0")) == (at == Step::Loader));
        CHECK(read(fresh.dir / "version.dll") == "loader 1.28.0");
    }
}

TEST_CASE("update: the installed loader's ABI from its version resource", "[update][stage]") {
    Temp temp;
    CHECK(installed_loader_abi(temp.dir / "version.dll") == 0);
    write(temp.dir / "version.dll", "not a PE file");
    CHECK(installed_loader_abi(temp.dir / "version.dll") == 0);
    wchar_t system[MAX_PATH] = {};
    GetSystemDirectoryW(system, MAX_PATH);
    CHECK(installed_loader_abi(fs::path(system) / L"version.dll") == 0);  // Windows' own: no such string
    if (anvil_test::argc() < 2) SKIP("no version.dll given");
    CHECK(installed_loader_abi(anvil_test::argv()[1]) == versions::kLoaderAbi);
}

TEST_CASE("update: no update path touches another loader's version.dll", "[update][stage]") {
    // EU4 Harmony's, after the player's switch (design §2), and a DLL that names nobody.
    for (const std::string& other : {read(ANVIL_FAKE_HARMONY), std::string("MZ some other mod's DLL")}) {
        REQUIRE(other.starts_with("MZ"));
        Temp temp;
        install_version(temp.anvil(), "1.28.0");
        set_current(temp.anvil(), "1.28.0");
        write(temp.dir / "version.dll", other);
        write(temp.dir / "version.dll.anvil", "loader 1.28.0");
        const auto untouched = [&] {
            CHECK(read(temp.dir / "version.dll") == other);
            CHECK(read(temp.dir / "version.dll.anvil") == "loader 1.28.0");
            for (const char* version : {"1.28.0", "1.29.0"}) {
                CHECK_FALSE(on_disk(versions::version_dir(temp.anvil(), version) / "version.dll.retired"));
            }
        };
        // The update: that DLL has no loader ABI, so nothing is switched to either.
        StageResult r = stage_package(temp.dir, package_file(temp, make_package({})), stage_options(0));
        CHECK(r.error == Error::LoaderWaiting);
        CHECK_FALSE(r.switched);
        CHECK(current_of(temp.anvil()).current == "1.28.0");
        untouched();
        // Every later try.
        CHECK(place_waiting_loader(temp.dir, stage_options(0)).loader == LoaderStep::Waiting);
        untouched();
        // Go back, and forward again.
        install_version(temp.anvil(), "1.29.0");
        set_current(temp.anvil(), "1.29.0", "1.28.0");
        CHECK(go_back(temp.dir).empty());
        untouched();
        CHECK(go_back(temp.dir).empty());
        untouched();
        // A rolled-back version tried again.
        versions::CurrentFile rolled;
        rolled.current = "1.28.0";
        rolled.rolled_back_from = "1.29.0";
        std::string error;
        REQUIRE(versions::write_current(versions::current_file(temp.anvil()), rolled, error));
        CHECK(retry_rolled_back(temp.dir, "1.29.0").empty());
        untouched();
        // The team withdraws it.
        std::string dropped;
        CHECK(note_withdrawn(temp.dir, 7, {"1.29.0"}).empty());
        CHECK(drop_withdrawn(temp.dir, {"1.29.0"}, dropped).empty());
        untouched();
        // The player switches back to Anvil: the waiting loader comes in.
        fs::remove(temp.dir / "version.dll");
        fs::rename(temp.dir / "version.dll.anvil", temp.dir / "version.dll");
        set_current(temp.anvil(), "1.28.0");
        CHECK(note_withdrawn(temp.dir, 8, {}).empty());
        UpdateState state = read_update_state(temp.anvil());
        state.declined.clear();
        REQUIRE(write_update_state(temp.anvil(), state, error));
        r = stage_package(temp.dir, package_file(temp, make_package({})), stage_options(1));
        INFO(r.message);
        CHECK(r.ok());
        CHECK(r.loader == LoaderStep::Replaced);
        CHECK(read(temp.dir / "version.dll") == "loader 1.29.0");
    }
}

// ---- update-state.toml (§8) ------------------------------------------------

TEST_CASE("update: update-state.toml round trip and a damaged file", "[update][state]") {
    Temp temp;
    CHECK(read_update_state(temp.anvil()) == UpdateState{});
    UpdateState state;
    state.last_check = "2026-12-08T18:00:00Z";
    state.latest = "1.29.0";
    state.staged = "1.29.0";
    state.loader_waiting = "";
    state.error = "cannot write C:\\Games\\EU4\\version.dll (error 5): \"denied\"\nsecond line\t\x01";
    state.declined = "1.28.5";
    state.previous_before_switch = "1.27.0";
    std::string error;
    REQUIRE(write_update_state(temp.anvil(), state, error));
    CHECK(on_disk(update_state_file(temp.anvil())));
    CHECK(read_update_state(temp.anvil()) == state);
    CHECK(parse_update_state(format_update_state(state)) == state);

    const UpdateState lenient = parse_update_state(
        "schema = 1 # mine\nlatest = \"1.30.0\"  # a comment\nfuture = \"x\"\nstaged = 1.29.0\nnot a line\n"
        "declined = \"broken\\q\"\r\nprevious_before_switch = \"1.27.0\"\r\nseen_notes = \"1.29.0\"\r\n");
    CHECK(lenient.latest == "1.30.0");
    CHECK(lenient.staged.empty());
    CHECK(lenient.declined.empty());
    CHECK(lenient.previous_before_switch == "1.27.0");
    CHECK(parse_update_state("\xEF\xBB\xBFschema = 1\nlatest = \"1.30.0\"\n").latest == "1.30.0");  // a BOM
    CHECK(parse_update_state("schema = 2\nlatest = \"1.30.0\"\n") == UpdateState{});
    CHECK(parse_update_state("latest = \"1.30.0\"\n") == UpdateState{});
}

// ---- the setting (§9) ------------------------------------------------------

TEST_CASE("update: the updates setting and the older ones", "[update][setting]") {
    for (const Updates value : {Updates::Ask, Updates::Off, Updates::Notify, Updates::Auto}) {
        CHECK(parse_updates(updates_name(value)) == value);
    }
    CHECK_FALSE(parse_updates("on"));
    CHECK_FALSE(parse_updates("Auto"));
    CHECK(read_updates(std::nullopt, std::nullopt, std::nullopt) == Updates::Ask);
    CHECK(read_updates("auto", "off", false) == Updates::Auto);
    CHECK(read_updates("off", "on", true) == Updates::Off);
    CHECK(read_updates("bogus", "on", std::nullopt) == Updates::Notify);
    CHECK(read_updates(std::nullopt, "on", std::nullopt) == Updates::Notify);
    CHECK(read_updates(std::nullopt, "off", true) == Updates::Off);
    CHECK(read_updates(std::nullopt, "ask", std::nullopt) == Updates::Ask);
    CHECK(read_updates(std::nullopt, "ask", true) == Updates::Notify);
    CHECK(read_updates(std::nullopt, std::nullopt, false) == Updates::Off);
}

TEST_CASE("update: the Manager's updates and the overlay's choice", "[update][setting]") {
    // Its own choice first, then its older answer, then the overlay's.
    CHECK(manager_updates("off", true, "automatic", "on") == Updates::Off);
    CHECK(manager_updates("auto", std::nullopt, std::nullopt, std::nullopt) == Updates::Auto);
    CHECK(manager_updates(std::nullopt, true, "off", "off") == Updates::Notify);
    CHECK(manager_updates(std::nullopt, false, "notify", std::nullopt) == Updates::Off);
    CHECK(manager_updates("ask", std::nullopt, "automatic", std::nullopt) == Updates::Auto);
    CHECK(manager_updates("bogus", std::nullopt, "notify", "off") == Updates::Notify);
    CHECK(manager_updates(std::nullopt, std::nullopt, "ask", "on") == Updates::Notify);
    CHECK(manager_updates(std::nullopt, std::nullopt, "ask", "off") == Updates::Off);
    CHECK(manager_updates(std::nullopt, std::nullopt, "ask", "ask") == Updates::Ask);
    CHECK(manager_updates(std::nullopt, std::nullopt, std::nullopt, std::nullopt) == Updates::Ask);
}

// ---- staged catalog plugins (§7) -------------------------------------------

TEST_CASE("update: staged catalog plugins are swapped in", "[update][plugins]") {
    Temp temp;
    const fs::path plugins = temp.anvil() / "plugins";
    const fs::path staged = staged_plugins_dir(temp.anvil());
    const fs::path replaced = replaced_plugins_dir(temp.anvil());
    write(plugins / "map-tools" / "plugin.toml", "id = \"map-tools\"\nversion = \"1.0.0\"\n[deps]\nversion = \"9\"\n");
    write(plugins / "map-tools" / "map_tools.dll", "old");
    write(staged / "map-tools" / "plugin.toml", "id = \"map-tools\"\nversion = \"1.1.0\"\n");
    write(staged / "map-tools" / "map_tools.dll", "new");
    write(replaced / "map-tools-1.0.0" / "stale.txt", "an older copy");
    write(staged / "fresh" / "plugin.toml", "id = \"fresh\"\nversion = \"0.1.0\"\n");
    write(plugins / "odd" / "plugin.toml", "id = \"odd\"\n");
    write(staged / "odd" / "plugin.toml", "id = \"odd\"\nversion = \"2.0.0\"\n");

    const SwapResult r = swap_staged_plugins(temp.anvil());
    CHECK(r.swapped == std::vector<std::string>{"map-tools", "odd"});
    CHECK(r.failed.empty());
    CHECK(r.lost.empty());
    CHECK(read(plugins / "map-tools" / "map_tools.dll") == "new");
    CHECK(read(replaced / "map-tools-1.0.0" / "map_tools.dll") == "old");
    CHECK_FALSE(on_disk(replaced / "map-tools-1.0.0" / "stale.txt"));
    // Staged for a plugin the player removed since: it goes, and the plugin does not come back.
    CHECK(r.dropped == std::vector<std::string>{"fresh"});
    CHECK_FALSE(on_disk(plugins / "fresh"));
    CHECK(on_disk(replaced / "odd-unknown" / "plugin.toml"));
    CHECK_FALSE(on_disk(staged));
    CHECK(r.log.size() == 5);
}

TEST_CASE("update: a staged plugin that cannot move leaves both as they were", "[update][plugins]") {
    Temp temp;
    const fs::path plugins = temp.anvil() / "plugins";
    const fs::path staged = staged_plugins_dir(temp.anvil());
    write(staged / "Bad_Id" / "plugin.toml", "id = \"x\"\n");
    write(staged / "anvil" / "plugin.toml", "id = \"anvil\"\n");
    write(staged / "no-toml" / "x.dll", "x");
    write(staged / "loose.txt", "a file, passed by");
    write(plugins / "held" / "plugin.toml", "version = \"1.0.0\"\n");
    write(plugins / "held" / "held.dll", "old");
    write(staged / "held" / "plugin.toml", "id = \"held\"\nversion = \"1.1.0\"\n");
    write(plugins / "busy" / "plugin.toml", "version = \"1.0.0\"\n");
    write(staged / "busy" / "plugin.toml", "id = \"busy\"\nversion = \"1.1.0\"\n");
    // A folder must hold the plugin it is named after: the inventory takes the id from plugin.toml.
    write(plugins / "named" / "plugin.toml", "id = \"named\"\n");
    write(staged / "named" / "plugin.toml", "id = \"other\"\n");
    write(staged / "busy" / "busy.dll", "new");
    {
        Held old_dll(plugins / "held" / "held.dll");     // the installed one cannot move aside
        Held new_dll(staged / "busy" / "busy.dll");      // the staged one cannot move in
        const SwapResult r = swap_staged_plugins(temp.anvil());
        INFO(r.log.size());
        CHECK(r.swapped.empty());
        CHECK(r.failed == std::vector<std::string>{"anvil", "Bad_Id", "busy", "held", "named", "no-toml"});
        CHECK(r.dropped.empty());
        CHECK(r.lost.empty());
    }
    CHECK(read(plugins / "named" / "plugin.toml") == "id = \"named\"\n");
    CHECK(read(plugins / "held" / "held.dll") == "old");
    CHECK(on_disk(staged / "held" / "plugin.toml"));
    CHECK(read(plugins / "busy" / "plugin.toml") == "version = \"1.0.0\"\n");
    CHECK(on_disk(staged / "busy" / "busy.dll"));
    CHECK_FALSE(on_disk(replaced_plugins_dir(temp.anvil()) / "busy-1.0.0"));
    CHECK(swap_staged_plugins(temp.anvil()).swapped == std::vector<std::string>{"busy", "held"});
}

TEST_CASE("update: a staged plugin whose installed copy a start lost comes in at the next", "[update][plugins]") {
    Temp temp;
    const fs::path plugins = temp.anvil() / "plugins";
    const fs::path staged = staged_plugins_dir(temp.anvil());
    // A start before moved anvil/plugins/lost aside and could put neither copy in place: it left the mark.
    fs::create_directories(plugins);
    write(staged / "lost" / "plugin.toml", "id = 'lost'\nversion = \"1.1.0\"\n");  // a literal string is an id too
    write(staged / "lost.installed", "installed\n");
    // Without the mark the same state is a plugin the player removed.
    write(staged / "gone" / "plugin.toml", "id = \"gone\"\n");

    const SwapResult r = swap_staged_plugins(temp.anvil());
    CHECK(r.swapped == std::vector<std::string>{"lost"});
    CHECK(r.dropped == std::vector<std::string>{"gone"});
    CHECK(r.failed.empty());
    CHECK(on_disk(plugins / "lost" / "plugin.toml"));
    CHECK_FALSE(on_disk(plugins / "gone"));
    CHECK_FALSE(on_disk(staged));  // the mark went with the swap, and .staged with it
}

TEST_CASE("update: a swap keeps one replaced copy of a plugin", "[update][plugins]") {
    Temp temp;
    const fs::path plugins = temp.anvil() / "plugins";
    const fs::path staged = staged_plugins_dir(temp.anvil());
    const fs::path replaced = replaced_plugins_dir(temp.anvil());
    write(plugins / "map-tools" / "plugin.toml", "id = \"map-tools\"\nversion = \"1.1.0\"\n");
    write(staged / "map-tools" / "plugin.toml", "id = \"map-tools\"\nversion = \"1.2.0\"\n");
    write(replaced / "map-tools-1.0.0" / "plugin.toml", "an update before");
    write(replaced / "map-tools-unknown" / "plugin.toml", "one without a version");
    write(replaced / "map-tools-extra-1.0.0" / "plugin.toml", "another plugin's copy");
    write(replaced / "map-tools-notes" / "x.txt", "not a copy");

    const SwapResult r = swap_staged_plugins(temp.anvil());
    CHECK(r.swapped == std::vector<std::string>{"map-tools"});
    CHECK(on_disk(replaced / "map-tools-1.1.0" / "plugin.toml"));
    CHECK_FALSE(on_disk(replaced / "map-tools-1.0.0"));
    CHECK_FALSE(on_disk(replaced / "map-tools-unknown"));
    CHECK(on_disk(replaced / "map-tools-extra-1.0.0" / "plugin.toml"));
    CHECK(on_disk(replaced / "map-tools-notes" / "x.txt"));
}

TEST_CASE("update: a swap writes its mark before the first move", "[update][plugins]") {
    Temp temp;
    const fs::path plugins = temp.anvil() / "plugins";
    const fs::path staged = staged_plugins_dir(temp.anvil());
    write(plugins / "held" / "plugin.toml", "id = \"held\"\nversion = \"1.0.0\"\n");
    write(staged / "held" / "plugin.toml", "id = \"held\"\nversion = \"1.1.0\"\n");
    // A start that ends between the two moves leaves no anvil/plugins/held: only the mark tells the next start
    // that the plugin was installed. A mark that cannot be written stops the swap before anything moves.
    fs::create_directories(staged / "held.installed");
    {
        const SwapResult r = swap_staged_plugins(temp.anvil());
        CHECK(r.swapped.empty());
        CHECK(std::find(r.failed.begin(), r.failed.end(), "held") != r.failed.end());
        CHECK(read(plugins / "held" / "plugin.toml") == "id = \"held\"\nversion = \"1.0.0\"\n");
        CHECK(on_disk(staged / "held" / "plugin.toml"));
        CHECK_FALSE(on_disk(replaced_plugins_dir(temp.anvil()) / "held-1.0.0"));
    }
    fs::remove(staged / "held.installed");
    const SwapResult r = swap_staged_plugins(temp.anvil());
    CHECK(r.swapped == std::vector<std::string>{"held"});
    CHECK_FALSE(on_disk(staged));  // no mark is left after a swap that went through
}

TEST_CASE("update: a mark left after a finished swap goes", "[update][plugins]") {
    Temp temp;
    const fs::path plugins = temp.anvil() / "plugins";
    const fs::path staged = staged_plugins_dir(temp.anvil());
    // A start ended after both moves but before it removed the mark: the plugin is in place.
    write(plugins / "done" / "plugin.toml", "id = \"done\"\nversion = \"1.1.0\"\n");
    write(staged / "done.installed", "installed\n");
    const SwapResult r = swap_staged_plugins(temp.anvil());
    CHECK(r.swapped.empty());
    CHECK(r.failed.empty());
    CHECK_FALSE(on_disk(staged));
    CHECK(on_disk(plugins / "done" / "plugin.toml"));
}

TEST_CASE("update: a staged plugin the team held since is removed, the installed copy stays", "[update][plugins]") {
    Temp temp;
    const fs::path plugins = temp.anvil() / "plugins";
    const fs::path staged = staged_plugins_dir(temp.anvil());
    write(plugins / "map-tools" / "plugin.toml", "id = \"map-tools\"\nversion = \"1.0.0\"\n");
    write(plugins / "map-tools" / "map_tools.dll", "old");
    write(staged / "map-tools" / "plugin.toml", "id = \"map-tools\"\nversion = \"1.1.0\"\n");
    write(plugins / "fine" / "plugin.toml", "id = \"fine\"\nversion = \"1.0.0\"\n");
    write(staged / "fine" / "plugin.toml", "id = \"fine\"\nversion = \"1.1.0\"\n");
    std::vector<std::string> asked;
    const SwapResult r = swap_staged_plugins(temp.anvil(), [&](const fs::path& folder, const std::string& id) {
        asked.push_back(id);
        CHECK(folder == staged / id);  // the staged copy is the one asked about
        return id == "map-tools" ? std::string("the team holds this version (blocked since 2026-12-08)") : std::string();
    });
    CHECK(asked == std::vector<std::string>{"fine", "map-tools"});
    CHECK(r.swapped == std::vector<std::string>{"fine"});
    CHECK(r.dropped == std::vector<std::string>{"map-tools"});
    CHECK(r.failed.empty());
    CHECK(read(plugins / "map-tools" / "map_tools.dll") == "old");
    CHECK_FALSE(on_disk(replaced_plugins_dir(temp.anvil()) / "map-tools-1.0.0"));
    CHECK_FALSE(on_disk(staged));
    CHECK(std::any_of(r.log.begin(), r.log.end(), [](const std::string& l) {
        return l.find("map-tools: the team holds this version") != std::string::npos;
    }));
}

TEST_CASE("update: a staged plugin no newer than the installed copy is removed", "[update][plugins]") {
    Temp temp;
    const fs::path plugins = temp.anvil() / "plugins";
    const fs::path staged = staged_plugins_dir(temp.anvil());
    // Staged in the game as 1.1.0; the Manager has installed 1.2.0 since.
    write(plugins / "map-tools" / "plugin.toml", "id = \"map-tools\"\nversion = \"1.2.0\"\n");
    write(staged / "map-tools" / "plugin.toml", "id = \"map-tools\"\nversion = \"1.1.0\"\n");
    // The same version again: nothing to swap.
    write(plugins / "same" / "plugin.toml", "id = \"same\"\nversion = \"1.0.0\"\n");
    write(staged / "same" / "plugin.toml", "id = \"same\"\nversion = \"1.0.0\"\n");
    // An installed copy without a version: swapped as before.
    write(plugins / "odd" / "plugin.toml", "id = \"odd\"\n");
    write(staged / "odd" / "plugin.toml", "id = \"odd\"\nversion = \"2.0.0\"\n");
    const SwapResult r = swap_staged_plugins(temp.anvil());
    CHECK(r.dropped == std::vector<std::string>{"map-tools", "same"});
    CHECK(r.swapped == std::vector<std::string>{"odd"});
    CHECK(read(plugins / "map-tools" / "plugin.toml") == "id = \"map-tools\"\nversion = \"1.2.0\"\n");
    CHECK_FALSE(on_disk(replaced_plugins_dir(temp.anvil()) / "map-tools-1.2.0"));
    CHECK_FALSE(on_disk(staged));
    CHECK(std::any_of(r.log.begin(), r.log.end(), [](const std::string& l) {
        return l.find("map-tools: its version 1.1.0 is not newer than the installed 1.2.0") != std::string::npos;
    }));
}

// ---- the facade (update.hpp) -----------------------------------------------

// ---- catalog plugins staged while the game runs (ADR 0026 point 10) --------

catalog::CatalogPlugin catalog_plugin(const std::string& id, const std::string& version, const std::string& zip_bytes) {
    catalog::CatalogPlugin plugin;
    plugin.id = id;
    plugin.name = id;
    plugin.version = version;
    plugin.page = "https://anvil.happydwarf.dev/plugins/" + id + "/";
    plugin.zip.url = "https://github.com/happy-dwarf-team/" + id + "/releases/download/v" + version + "/" + id + "-" +
                     version + ".zip";
    plugin.zip.size = zip_bytes.size();
    plugin.zip.sha256 = hex(sha256(zip_bytes));
    return plugin;
}

std::string plugin_zip(const std::string& id, const std::string& version, const std::string& root = "") {
    const auto bytes = zip::make_zip({{root + "plugin.toml", "id = \"" + id + "\"\nversion = \"" + version + "\"\n"},
                                      {root + id + ".dll", "new " + version},
                                      {root + "translations/de.toml", "x = \"y\"\n"},
                                      {"SHA256SUMS.txt", "not installed"}});
    return std::string(bytes.begin(), bytes.end());
}

TEST_CASE("update: the catalog's updates for anvil/plugins", "[update][plugins]") {
    Temp temp;
    const fs::path plugins = temp.anvil() / "plugins";
    write(plugins / "map-tools" / "plugin.toml", "id = \"map-tools\"\nversion = \"1.0.0\"\n");
    write(plugins / "sieges" / "plugin.toml", "id = \"sieges\"\nversion = \"2.0.0\"\n");
    write(plugins / "renamed" / "plugin.toml", "id = \"other\"\nversion = \"0.1.0\"\n");
    write(plugins / ".staged" / "fresh" / "plugin.toml", "id = \"fresh\"\nversion = \"0.1.0\"\n");
    CHECK(installed_plugins(temp.anvil()) ==
          std::vector<std::pair<std::string, std::string>>{{"map-tools", "1.0.0"}, {"sieges", "2.0.0"}});

    catalog::Catalog catalog;
    catalog.plugins = {catalog_plugin("map-tools", "1.1.0", "zip"), catalog_plugin("sieges", "2.0.0", "zip"),
                       catalog_plugin("fresh", "0.2.0", "zip"), catalog_plugin("other", "0.2.0", "zip")};
    catalog.plugins.push_back(catalog_plugin("gated", "9.0.0", "zip"));
    catalog.plugins.back().anvil = ">=2.0.0";
    write(plugins / "gated" / "plugin.toml", "id = \"gated\"\nversion = \"1.0.0\"\n");
    // An update: installed in anvil/plugins at an older version than the pin, which this Anvil can run.
    auto updates = plugin_updates(catalog, temp.anvil(), "", "1.29.0");
    REQUIRE(updates.size() == 1);
    CHECK((updates[0].plugin->id == "map-tools" && updates[0].installed == "1.0.0" && !updates[0].staged));
    // Once the pinned version waits in .staged, it is the update that comes in at the next start.
    write(plugins / ".staged" / "map-tools" / "plugin.toml", "id = \"map-tools\"\nversion = \"1.1.0\"\n");
    updates = plugin_updates(catalog, temp.anvil(), "", "1.29.0");
    REQUIRE(updates.size() == 1);
    CHECK(updates[0].staged);
    write(plugins / ".staged" / "map-tools" / "plugin.toml", "id = \"map-tools\"\nversion = \"1.0.5\"\n");
    CHECK_FALSE(plugin_updates(catalog, temp.anvil(), "", "1.29.0")[0].staged);
}

TEST_CASE("update: a catalog plugin's update is staged for the next start", "[update][plugins]") {
    Temp temp;
    const fs::path plugins = temp.anvil() / "plugins";
    const fs::path staged = staged_plugins_dir(temp.anvil());
    write(plugins / "map-tools" / "plugin.toml", "id = \"map-tools\"\nversion = \"1.0.0\"\n");
    write(plugins / "map-tools" / "map-tools.dll", "old");
    const std::string bytes = plugin_zip("map-tools", "1.1.0", "map-tools/");
    const catalog::CatalogPlugin plugin = catalog_plugin("map-tools", "1.1.0", bytes);
    FakeNet net;
    net.bodies[plugin.zip.url] = bytes;
    uint64_t last = 0;
    const PluginStageResult r =
        stage_plugin_update(temp.dir, plugin, net.fetch(), [&](uint64_t received, uint64_t) { last = received; });
    REQUIRE(r.ok());
    CHECK(last == bytes.size());
    CHECK(r.folder == staged / "map-tools");
    CHECK(read(staged / "map-tools" / "map-tools.dll") == "new 1.1.0");
    CHECK(on_disk(staged / "map-tools" / "translations" / "de.toml"));
    CHECK_FALSE(on_disk(staged / "map-tools" / "SHA256SUMS.txt"));
    CHECK_FALSE(on_disk(staged / "map-tools" / "map-tools"));
    // The running game keeps its copy; the download and the unpacked folder are gone.
    CHECK(read(plugins / "map-tools" / "map-tools.dll") == "old");
    CHECK(fs::is_empty(update_dir(temp.anvil())));
    CHECK(r.log.back() == "plugin map-tools 1.1.0 is staged in " + (staged / "map-tools").string() +
                              " (52 bytes); it replaces 1.0.0 at the next start");

    // The next start swaps it in.
    const SwapResult swap = swap_staged_plugins(temp.anvil());
    CHECK(swap.swapped == std::vector<std::string>{"map-tools"});
    CHECK(read(plugins / "map-tools" / "map-tools.dll") == "new 1.1.0");

    // A zip with the plugin at its root, over an update staged before.
    write(staged / "map-tools" / "plugin.toml", "id = \"map-tools\"\nversion = \"1.0.9\"\n");
    write(staged / "map-tools" / "stale.dll", "left from before");
    const std::string flat = plugin_zip("map-tools", "1.2.0");
    const catalog::CatalogPlugin next = catalog_plugin("map-tools", "1.2.0", flat);
    net.bodies[next.zip.url] = flat;
    REQUIRE(stage_plugin_update(temp.dir, next, net.fetch()).ok());
    CHECK(read(staged / "map-tools" / "map-tools.dll") == "new 1.2.0");
    CHECK_FALSE(on_disk(staged / "map-tools" / "stale.dll"));
}

TEST_CASE("update: each catalog plugin update that is not staged", "[update][plugins]") {
    Temp temp;
    const fs::path plugins = temp.anvil() / "plugins";
    const fs::path staged = staged_plugins_dir(temp.anvil());
    write(plugins / "map-tools" / "plugin.toml", "id = \"map-tools\"\nversion = \"1.0.0\"\n");
    FakeNet net;

    // Not installed: an update never installs a plugin, and nothing is fetched.
    const std::string sieges = plugin_zip("sieges", "2.0.0");
    const PluginStageResult missing = stage_plugin_update(temp.dir, catalog_plugin("sieges", "2.0.0", sieges), net.fetch());
    CHECK(missing.error == Error::FileError);
    CHECK(missing.message.ends_with("an update never installs a plugin"));
    CHECK(net.asked.empty());

    // Another SHA-256 than the pin's.
    const std::string bytes = plugin_zip("map-tools", "1.1.0");
    catalog::CatalogPlugin plugin = catalog_plugin("map-tools", "1.1.0", bytes);
    std::string changed = bytes;
    changed[changed.size() / 2] ^= 0x55;
    net.bodies[plugin.zip.url] = changed;
    CHECK(stage_plugin_update(temp.dir, plugin, net.fetch()).error == Error::HashMismatch);

    // plugin.toml names another version than the pin.
    const std::string other = plugin_zip("map-tools", "1.0.5");
    plugin = catalog_plugin("map-tools", "1.1.0", other);
    net.bodies[plugin.zip.url] = other;
    PluginStageResult r = stage_plugin_update(temp.dir, plugin, net.fetch());
    CHECK(r.error == Error::ManifestMismatch);
    CHECK(r.message == "plugin map-tools: the zip holds version 1.0.5, the catalog says 1.1.0");

    // No plugin.toml, and two plugins side by side.
    const auto none = zip::make_zip({{"map-tools.dll", "x"}});
    plugin = catalog_plugin("map-tools", "1.1.0", std::string(none.begin(), none.end()));
    net.bodies[plugin.zip.url] = std::string(none.begin(), none.end());
    CHECK(stage_plugin_update(temp.dir, plugin, net.fetch()).error == Error::ZipRefused);
    const auto two = zip::make_zip({{"a/plugin.toml", "id = \"map-tools\"\nversion = \"1.1.0\"\n"},
                                    {"b/plugin.toml", "id = \"map-tools\"\nversion = \"1.1.0\"\n"}});
    plugin = catalog_plugin("map-tools", "1.1.0", std::string(two.begin(), two.end()));
    net.bodies[plugin.zip.url] = std::string(two.begin(), two.end());
    r = stage_plugin_update(temp.dir, plugin, net.fetch());
    CHECK((r.error == Error::ZipRefused && r.message == "plugin map-tools: the zip holds more than one plugin"));

    // A cancel before the download ends.
    plugin = catalog_plugin("map-tools", "1.1.0", bytes);
    net.bodies[plugin.zip.url] = bytes;
    CHECK(stage_plugin_update(temp.dir, plugin, net.fetch(), {}, [] { return true; }).error == Error::Cancelled);

    // None of them left anything for the next start, or a download behind.
    CHECK_FALSE(on_disk(staged));
    CHECK(fs::is_empty(update_dir(temp.anvil())));
}

TEST_CASE("update: check reads the pin and records what it saw", "[update][facade]") {
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    set_current(temp.anvil(), "1.28.0");
    FakeNet net;
    const std::string package = make_package({});
    net.bodies[std::string(kCatalog) + "anvil.json"] = pin_json("1.29.0", package);
    Options options = options_for(temp, net);

    CheckResult r = check(options);
    REQUIRE(r.ok());
    CHECK(r.current == "1.28.0");
    CHECK(r.latest == "1.29.0");
    CHECK(r.newer);
    CHECK(r.notes.size() == 2);
    CHECK(r.notes.at("en") == std::vector<std::string>{"Faster starts.", "Fixes."});
    CHECK(r.notes.at("de") == std::vector<std::string>{"Schneller."});
    CHECK(r.package_size == package.size());
    CHECK_FALSE(r.pin_signed);
    CHECK(r.min_loader_abi == 1);
    UpdateState state = read_update_state(temp.anvil());
    CHECK(state.latest == "1.29.0");
    CHECK(state.last_check.size() == 20);
    CHECK(net.asked.size() == 1);  // no download

    // Declined: notify and auto pass it by, a check the player starts offers it.
    state.declined = "1.29.0";
    std::string error;
    REQUIRE(write_update_state(temp.anvil(), state, error));
    CHECK_FALSE(check(options).newer);
    CHECK(read_update_state(temp.anvil()).declined == "1.29.0");
    options.by_player = true;
    CHECK(check(options).newer);
    options.by_player = false;
    // A newer pin clears it.
    state.declined = "1.28.5";
    REQUIRE(write_update_state(temp.anvil(), state, error));
    CHECK(check(options).newer);
    CHECK(read_update_state(temp.anvil()).declined.empty());
    state = read_update_state(temp.anvil());
    options.installed = "1.29.0";
    state.declined.clear();
    REQUIRE(write_update_state(temp.anvil(), state, error));
    CHECK_FALSE(check(options).newer);

    net.bodies.clear();
    r = check(options);
    CHECK(r.error == Error::Offline);
    CHECK(read_update_state(temp.anvil()).error == r.message);

    SECTION("a pin of nothing") {
        net.bodies[std::string(kCatalog) + "anvil.json"] = "{\"schema\": 1, \"anvil\": null}";
        r = check(options);
        CHECK(r.ok());
        CHECK(r.latest.empty());
        CHECK_FALSE(r.newer);
        std::atomic<bool> cancel{false};
        const RunResult ran = run(options, {}, cancel);
        CHECK(ran.ok());
        CHECK(ran.up_to_date);
    }
    SECTION("a signed pin") {
        const TestKey key;
        net.bodies[std::string(kCatalog) + "anvil.signed.json"] =
            envelope("anvil.json", 9, pin_json("1.29.0", package), key);
        options.keys = std::vector<trusted::PublicKey>{key.public_key()};
        options.trust = PinTrust::Signed;
        r = check(options);
        REQUIRE(r.ok());
        CHECK(r.pin_signed);
        CHECK(r.sequence == 9);
    }
}

TEST_CASE("update: a version rolled back from is not offered again until a newer one is pinned", "[update][facade]") {
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    install_version(temp.anvil(), "1.29.0");
    // 1.29.0 failed two starts: the loader went back to 1.28.0 and wrote it down.
    versions::CurrentFile rolled;
    rolled.current = "1.28.0";
    rolled.rolled_back_from = "1.29.0";
    std::string error;
    REQUIRE(versions::write_current(versions::current_file(temp.anvil()), rolled, error));
    FakeNet net;
    const std::string package = make_package({});
    net.bodies[std::string(kCatalog) + "anvil.json"] = pin_json("1.29.0", package);
    Options options = options_for(temp, net);

    CheckResult r = check(options);
    REQUIRE(r.ok());
    CHECK(r.latest == "1.29.0");
    CHECK_FALSE(r.newer);
    std::atomic<bool> cancel{false};
    const RunResult ran = run(options, {}, cancel);
    CHECK(ran.ok());
    CHECK(ran.up_to_date);
    CHECK(net.asked.size() == 2);  // two pin reads, no download
    CHECK(current_of(temp.anvil()).current == "1.28.0");

    // The player may ask for it.
    options.by_player = true;
    CHECK(check(options).newer);
    options.by_player = false;

    // A newer pin is offered.
    net.bodies[std::string(kCatalog) + "anvil.json"] = pin_json("1.30.0", package);
    CHECK(check(options).newer);
}

TEST_CASE("update: a switch keeps the version rolled back from until a newer one is current", "[update][stage]") {
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    versions::CurrentFile rolled;
    rolled.current = "1.28.0";
    rolled.rolled_back_from = "1.30.0";
    std::string error;
    REQUIRE(versions::write_current(versions::current_file(temp.anvil()), rolled, error));
    StageOptions options = stage_options();
    options.expected_version = "1.29.0";
    options.running_version = "1.28.0";
    StageResult r = stage_package(temp.dir, package_file(temp, make_package({})), options);
    INFO(r.message);
    REQUIRE(r.ok());
    REQUIRE(r.switched);
    CHECK(current_of(temp.anvil()).current == "1.29.0");
    CHECK(current_of(temp.anvil()).rolled_back_from == "1.30.0");

    // Once current is newer than it, or is it, the record goes.
    rolled.current = "1.28.0";
    rolled.rolled_back_from = "1.29.0";
    REQUIRE(versions::write_current(versions::current_file(temp.anvil()), rolled, error));
    r = stage_package(temp.dir, package_file(temp, make_package({})), options);
    INFO(r.message);
    REQUIRE(r.ok());
    CHECK(current_of(temp.anvil()).current == "1.29.0");
    CHECK(current_of(temp.anvil()).rolled_back_from.empty());
}

TEST_CASE("update: run downloads, verifies and stages the pinned package", "[update][facade]") {
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    set_current(temp.anvil(), "1.28.0");
    write(temp.dir / "version.dll", "loader 1.28.0");
    FakeNet net;
    const std::string package = make_package({});
    const std::string pin_url = std::string(kCatalog) + "anvil.json";
    const Artifact artifact = artifact_of("1.29.0", "anvil-windows-x64.zip", package);
    net.bodies[pin_url] = pin_json("1.29.0", package);
    net.bodies[artifact.url] = package;
    net.piece = 4096;
    Options options = options_for(temp, net);
    options.running = "1.28.0";
    std::atomic<bool> cancel{false};

    SECTION("the whole chain, every step reported in order") {
        std::vector<Step> steps;
        const RunResult r = run(options, [&](Step step, uint64_t, uint64_t) {
            if (steps.empty() || steps.back() != step) steps.push_back(step);
        }, cancel);
        INFO(r.message);
        REQUIRE(r.ok());
        CHECK(r.version == "1.29.0");
        CHECK(r.staged_version == "1.29.0");
        CHECK(r.loader_waiting.empty());
        CHECK_FALSE(r.up_to_date);
        CHECK(steps == std::vector<Step>{Step::Download, Step::Verify, Step::Unpack, Step::VerifyManifest,
                                         Step::Stage, Step::Loader, Step::Switch});
        CHECK(current_of(temp.anvil()).current == "1.29.0");
        CHECK(read(temp.dir / "version.dll") == "loader 1.29.0");
        CHECK_FALSE(on_disk(update_dir(temp.anvil()) / kPackageFileName));
        const InstallState state = read_state(temp.dir);
        CHECK(state.current == "1.29.0");
        CHECK(state.previous == "1.28.0");
        CHECK(state.pending);
        CHECK(state.update.staged == "1.29.0");
        CHECK(state.update.latest == "1.29.0");
        CHECK(state.update.previous_before_switch.empty());

        // Up to date now: nothing downloaded.
        const size_t asked = net.count(artifact.url);
        const RunResult again = run(options, {}, cancel);
        CHECK(again.ok());
        CHECK(again.up_to_date);
        CHECK(net.count(artifact.url) == asked);
    }
    SECTION("a wrong package from both URLs") {
        net.bodies[artifact.url] = make_package({.loader = "loader 1.29.0, another build"});
        net.bodies[artifact.fallback_url] = net.bodies[artifact.url];
        const RunResult r = run(options, {}, cancel);
        CHECK(r.error == Error::HashMismatch);
        CHECK(r.staged_version.empty());
        CHECK(current_of(temp.anvil()).current == "1.28.0");
        CHECK(read_update_state(temp.anvil()).error == r.message);
    }
    SECTION("cancelled before and during the download") {
        cancel = true;
        CHECK(run(options, {}, cancel).error == Error::Cancelled);
        CHECK(net.count(artifact.url) == 0);
        cancel = false;
        net.piece = 64;
        const RunResult r = run(options, [&](Step step, uint64_t done, uint64_t) {
            if (step == Step::Download && done > 0) cancel = true;
        }, cancel);
        CHECK(r.error == Error::Cancelled);
        CHECK(current_of(temp.anvil()).current == "1.28.0");
        CHECK_FALSE(on_disk(versions::version_dir(temp.anvil(), "1.29.0")));
    }
    SECTION("a player's run installs the declined version and clears it") {
        UpdateState declined;
        declined.declined = "1.29.0";
        std::string error;
        REQUIRE(write_update_state(temp.anvil(), declined, error));
        CHECK(run(options, {}, cancel).up_to_date);
        options.by_player = true;
        const RunResult r = run(options, {}, cancel);
        INFO(r.message);
        REQUIRE(r.ok());
        CHECK(r.staged_version == "1.29.0");
        CHECK(read_update_state(temp.anvil()).declined.empty());
    }
    SECTION("a pin whose min_loader_abi is not the manifest's") {
        net.bodies[pin_url] = pin_json("1.29.0", package, "exe");
        const size_t at = net.bodies[pin_url].find("\"min_loader_abi\": 1");
        net.bodies[pin_url].replace(at, 19, "\"min_loader_abi\": 2");
        const RunResult r = run(options, {}, cancel);
        CHECK(r.error == Error::ManifestMismatch);
        CHECK(current_of(temp.anvil()).current == "1.28.0");
    }
    SECTION("the pin's errors pass through") {
        net.statuses[pin_url] = 404;
        const RunResult r = run(options, {}, cancel);
        CHECK(r.error == Error::PinInvalid);
        CHECK(r.http_status == 404);
    }
    SECTION("a staged version whose loader waits: the loader again, no download") {
        PackageSpec spec;
        spec.loader_abi = 2;
        spec.core_min_loader_abi = 2;
        const std::string needs_loader = make_package(spec);
        net.bodies[pin_url] = pin_json("1.29.0", needs_loader);
        const size_t abi_at = net.bodies[pin_url].find("\"min_loader_abi\": 1");
        net.bodies[pin_url].replace(abi_at, 19, "\"min_loader_abi\": 2");
        net.bodies[artifact.url] = needs_loader;
        RunResult r;
        {
            Held held(temp.dir / "version.dll");
            r = run(options, {}, cancel);
        }
        CHECK(r.error == Error::LoaderWaiting);
        CHECK(r.loader_waiting == "1.29.0");
        CHECK(r.staged_version.empty());
        const size_t asked = net.count(artifact.url);
        const RunResult again = run(options, {}, cancel);
        INFO(again.message);
        REQUIRE(again.ok());
        CHECK(again.staged_version == "1.29.0");
        CHECK(again.loader_waiting.empty());
        CHECK(net.count(artifact.url) == asked);
        CHECK(read(temp.dir / "version.dll") == "loader 1.29.0");
    }
}

TEST_CASE("update: read_state and retry_rolled_back", "[update][facade]") {
    Temp temp;
    CHECK(read_state(temp.dir).current.empty());
    install_version(temp.anvil(), "1.28.0");
    install_version(temp.anvil(), "1.29.0");
    versions::CurrentFile rolled;
    rolled.current = "1.28.0";
    rolled.rolled_back_from = "1.29.0";
    std::string error;
    REQUIRE(versions::write_current(versions::current_file(temp.anvil()), rolled, error));
    UpdateState update;
    update.declined = "1.29.0";
    update.staged = "1.29.0";  // as the switch left it before the two failed starts
    REQUIRE(write_update_state(temp.anvil(), update, error));
    InstallState state = read_state(temp.dir);
    CHECK(state.current == "1.28.0");
    CHECK(state.rolled_back_from == "1.29.0");
    CHECK_FALSE(state.pending);
    CHECK(state.update.declined == "1.29.0");
    // The loader undid the switch: nothing is staged, also in the file.
    CHECK(state.update.staged.empty());
    CHECK(read_update_state(temp.anvil()).staged.empty());

    CHECK_FALSE(retry_rolled_back(temp.dir, "1.30.0").empty());  // no such folder
    CHECK_FALSE(retry_rolled_back(temp.dir, "../x").empty());
    CHECK(current_of(temp.anvil()).current == "1.28.0");
    CHECK(retry_rolled_back(temp.dir, "1.29.0").empty());
    state = read_state(temp.dir);
    CHECK(state.current == "1.29.0");
    CHECK(state.previous == "1.28.0");
    CHECK(state.pending);
    CHECK(state.pending_starts == 0);
    CHECK(state.rolled_back_from.empty());
    CHECK(state.update.declined.empty());
    CHECK(state.update.staged == "1.29.0");
}

TEST_CASE("update: go_back makes the previous version current and keeps the one left", "[update][facade]") {
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    install_version(temp.anvil(), "1.29.0");
    CHECK(go_back(temp.dir).find("cannot be read") != std::string::npos);  // no current.toml
    set_current(temp.anvil(), "1.29.0", "");
    CHECK(go_back(temp.dir).find("no previous") != std::string::npos);
    versions::CurrentFile now;
    now.current = "1.29.0";
    now.previous = "1.28.0";
    now.pending = true;
    now.pending_starts = 1;
    std::string error;
    REQUIRE(versions::write_current(versions::current_file(temp.anvil()), now, error));
    UpdateState update;
    update.staged = "1.29.0";
    update.loader_waiting = "1.29.0";
    REQUIRE(write_update_state(temp.anvil(), update, error));

    SECTION("back, then forward again") {
        REQUIRE(go_back(temp.dir).empty());
        InstallState state = read_state(temp.dir);
        CHECK(state.current == "1.28.0");
        CHECK(state.previous == "1.29.0");
        CHECK_FALSE(state.pending);
        CHECK(state.pending_starts == 0);
        CHECK(state.rolled_back_from.empty());
        CHECK(state.update.declined == "1.29.0");
        CHECK(state.update.staged.empty());
        CHECK(state.update.loader_waiting.empty());
        // The version left stays to return to.
        REQUIRE(go_back(temp.dir).empty());
        state = read_state(temp.dir);
        CHECK(state.current == "1.29.0");
        CHECK(state.previous == "1.28.0");
        CHECK(state.update.declined == "1.28.0");
    }
    SECTION("after a rollback") {
        versions::CurrentFile rolled;
        rolled.current = "1.28.0";
        rolled.previous = "1.29.0";
        rolled.rolled_back_from = "1.29.0";
        REQUIRE(versions::write_current(versions::current_file(temp.anvil()), rolled, error));
        REQUIRE(go_back(temp.dir).empty());
        CHECK(current_of(temp.anvil()).current == "1.29.0");
        CHECK(current_of(temp.anvil()).rolled_back_from.empty());
    }
    SECTION("the previous folder is missing") {
        std::error_code ec;
        fs::remove_all(versions::version_dir(temp.anvil(), "1.28.0"), ec);
        CHECK(go_back(temp.dir).find("1.28.0") != std::string::npos);
        CHECK(current_of(temp.anvil()).current == "1.29.0");
        CHECK(read_update_state(temp.anvil()).staged == "1.29.0");
    }
}

TEST_CASE("update: the pin's withdrawn list (ADR 0026 point 17)", "[update][pin]") {
    CHECK(parse_withdrawn("{\"schema\": 1, \"anvil\": null}").empty());
    CHECK(parse_withdrawn("not json").empty());
    CHECK(parse_withdrawn("{\"schema\": 1, \"anvil\": null, \"withdrawn\": \"1.29.1\"}").empty());
    // Only stable SemVer versions, each once, in the file's order.
    CHECK(parse_withdrawn("{\"schema\": 1, \"anvil\": null, \"withdrawn\": [\"1.29.1\", 7, \"1.30\", \"1.31.0-rc.1\", "
                          "\"1.28.2\", \"1.29.1\"]}") == std::vector<std::string>{"1.29.1", "1.28.2"});
    CHECK(is_withdrawn({"1.29.1"}, "1.29.1"));
    CHECK_FALSE(is_withdrawn({"1.29.1"}, "1.29.10"));

    const TestKey key;
    const std::vector<trusted::PublicKey> keys{key.public_key()};
    std::string json = pin_json("1.30.0", "zip");
    json.insert(json.rfind('}'), ", \"withdrawn\": [\"1.29.1\"]");
    SECTION("a plain file withdraws nothing") {
        FakeNet net;
        net.bodies[std::string(kCatalog) + "anvil.json"] = json;
        const PinFetch got = fetch_pin(net.fetch(), PinTrust::FromMain, 0, {}, false);
        REQUIRE(got.ok());
        CHECK(got.withdrawn.empty());
    }
    SECTION("a verified envelope does") {
        FakeNet net;
        net.bodies[std::string(kCatalog) + "anvil.signed.json"] = envelope("anvil.json", 4, json, key);
        const PinFetch got = fetch_pin(net.fetch(), PinTrust::Signed, 0, keys, true);
        REQUIRE(got.ok());
        CHECK(got.withdrawn == std::vector<std::string>{"1.29.1"});
    }
}

TEST_CASE("update: drop_withdrawn drops a staged version only before its first start", "[update][facade]") {
    Temp temp;
    install_version(temp.anvil(), "1.27.0");
    install_version(temp.anvil(), "1.28.0");
    set_current(temp.anvil(), "1.28.0", "1.27.0");
    write(temp.dir / "version.dll", "loader 1.28.0");
    std::string dropped = "x";
    CHECK(drop_withdrawn(temp.dir, {"1.29.0"}, dropped).empty());  // nothing staged
    CHECK(dropped.empty());
    StageOptions options = stage_options();
    options.expected_version = "1.29.0";
    REQUIRE(stage_package(temp.dir, package_file(temp, make_package({})), options).ok());
    REQUIRE(current_of(temp.anvil()).current == "1.29.0");

    SECTION("another version is withdrawn") {
        CHECK(drop_withdrawn(temp.dir, {"1.28.0", "1.29.1"}, dropped).empty());
        CHECK(dropped.empty());
        CHECK(current_of(temp.anvil()).current == "1.29.0");
    }
    SECTION("the staged one, not started") {
        CHECK(drop_withdrawn(temp.dir, {"1.29.0"}, dropped).empty());
        CHECK(dropped == "1.29.0");
        const InstallState state = read_state(temp.dir);
        CHECK(state.current == "1.28.0");
        CHECK(state.previous == "1.27.0");
        CHECK_FALSE(state.pending);
        CHECK(state.update.staged.empty());
        CHECK(state.update.declined == "1.29.0");
    }
    SECTION("the staged one, started already: it keeps running") {
        versions::CurrentFile current = current_of(temp.anvil());
        current.pending_starts = 1;
        std::string error;
        REQUIRE(versions::write_current(versions::current_file(temp.anvil()), current, error));
        CHECK(drop_withdrawn(temp.dir, {"1.29.0"}, dropped).empty());
        CHECK(dropped.empty());
        CHECK(current_of(temp.anvil()).current == "1.29.0");
    }
}

TEST_CASE("update: a withdrawn version is neither tried again nor gone back to", "[update][facade]") {
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    install_version(temp.anvil(), "1.29.0");
    versions::CurrentFile rolled;
    rolled.current = "1.28.0";
    rolled.rolled_back_from = "1.29.0";
    std::string error;
    REQUIRE(versions::write_current(versions::current_file(temp.anvil()), rolled, error));
    CHECK_FALSE(read_state(temp.dir).rolled_back_withdrawn);
    CHECK(note_withdrawn(temp.dir, 7, {"1.29.0"}).empty());
    CHECK(read_state(temp.dir).rolled_back_withdrawn);
    CHECK(retry_rolled_back(temp.dir, "1.29.0") == "the Anvil team withdrew 1.29.0");
    CHECK(current_of(temp.anvil()).current == "1.28.0");
    // A list of an older pin does not lift it; one of a newer pin does.
    CHECK(note_withdrawn(temp.dir, 6, {}).empty());
    CHECK_FALSE(retry_rolled_back(temp.dir, "1.29.0").empty());

    set_current(temp.anvil(), "1.28.0", "1.29.0");
    CHECK(go_back(temp.dir) == "the Anvil team withdrew 1.29.0");
    CHECK(current_of(temp.anvil()).current == "1.28.0");
    CHECK(note_withdrawn(temp.dir, 8, {}).empty());
    CHECK(go_back(temp.dir).empty());
    CHECK(current_of(temp.anvil()).current == "1.29.0");
}

TEST_CASE("update: unswitch keeps the old version before the new one starts", "[update][facade]") {
    Temp temp;
    install_version(temp.anvil(), "1.27.0");
    install_version(temp.anvil(), "1.28.0");
    set_current(temp.anvil(), "1.28.0", "1.27.0");
    write(temp.dir / "version.dll", "loader 1.28.0");
    CHECK(unswitch(temp.dir).find("nothing is staged") != std::string::npos);
    StageOptions options = stage_options();
    options.expected_version = "1.29.0";
    const StageResult staged = stage_package(temp.dir, package_file(temp, make_package({})), options);
    REQUIRE(staged.ok());
    REQUIRE(current_of(temp.anvil()).current == "1.29.0");

    SECTION("before its first start") {
        CHECK(unswitch(temp.dir).empty());
        const InstallState state = read_state(temp.dir);
        CHECK(state.current == "1.28.0");
        CHECK(state.previous == "1.27.0");
        CHECK_FALSE(state.pending);
        CHECK(state.pending_starts == 0);
        CHECK(state.update.staged.empty());
        CHECK(state.update.previous_before_switch.empty());
        CHECK(state.update.declined == "1.29.0");
        CHECK_FALSE(unswitch(temp.dir).empty());  // nothing staged any more
    }
    SECTION("it started already") {
        versions::CurrentFile current = current_of(temp.anvil());
        current.pending_starts = 1;
        std::string error;
        REQUIRE(versions::write_current(versions::current_file(temp.anvil()), current, error));
        CHECK(unswitch(temp.dir).find("started already") != std::string::npos);
        current.pending = false;
        current.pending_starts = 0;
        REQUIRE(versions::write_current(versions::current_file(temp.anvil()), current, error));
        CHECK(unswitch(temp.dir).find("started already") != std::string::npos);
        CHECK(current_of(temp.anvil()).current == "1.29.0");
    }
    SECTION("the previous folder is missing") {
        std::error_code ec;
        fs::remove_all(versions::version_dir(temp.anvil(), "1.28.0"), ec);
        CHECK(unswitch(temp.dir).find("1.28.0") != std::string::npos);
        CHECK(current_of(temp.anvil()).current == "1.29.0");
        CHECK(read_update_state(temp.anvil()).staged == "1.29.0");
    }
    SECTION("current.toml names another version than staged") {
        set_current(temp.anvil(), "1.28.0", "1.27.0", true);
        CHECK(unswitch(temp.dir).find("nothing is staged") != std::string::npos);
    }
}

TEST_CASE("update: a rename right after a write is tried again while a lock passes", "[update][stage]") {
    for (const bool forever : {false, true}) {
        INFO("held for good: " << forever);
        Temp temp;
        install_version(temp.anvil(), "1.28.0");
        set_current(temp.anvil(), "1.28.0");
        write(temp.dir / "version.dll", "loader 1.28.0");
        // Something opens the file just written (an antivirus, the indexer) and lets go after 300 ms.
        std::vector<std::thread> holders;
        std::vector<std::string> held;
        StageOptions options = stage_options();
        options.before_move = [&](const fs::path& from) {
            const fs::path file = from.filename() == "version.dll.next" ? from : from / "anvil_core.dll";
            const HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            REQUIRE(h != INVALID_HANDLE_VALUE);
            held.push_back(file.filename().string());
            holders.emplace_back([h, forever] {
                Sleep(forever ? 1500 : 300);
                CloseHandle(h);
            });
        };
        const StageResult r = stage_package(temp.dir, package_file(temp, make_package({})), options);
        for (std::thread& holder : holders) holder.join();
        INFO(r.message);
        if (!forever) {
            REQUIRE(r.ok());
            CHECK(held == std::vector<std::string>{"anvil_core.dll", "version.dll.next"});
            CHECK(r.loader == LoaderStep::Replaced);
            CHECK(read(temp.dir / "version.dll") == "loader 1.29.0");
            CHECK(current_of(temp.anvil()).current == "1.29.0");
        } else {
            // Held past the five tries: the staging folder cannot become the version folder.
            CHECK(r.error == Error::WriteDenied);
            CHECK(held == std::vector<std::string>{"anvil_core.dll"});
            CHECK_FALSE(on_disk(versions::version_dir(temp.anvil(), "1.29.0")));
            CHECK(current_of(temp.anvil()).current == "1.28.0");
        }
    }
}

TEST_CASE("update: the loader is replaced while the game has it mapped", "[update][stage]") {
    if (anvil_test::argc() < 2) SKIP("no version.dll given");
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    set_current(temp.anvil(), "1.28.0");
    const fs::path installed = temp.dir / "version.dll";
    std::error_code ec;
    fs::copy_file(anvil_test::argv()[1], installed, ec);
    REQUIRE_FALSE(ec);
    const std::string loader_before = read(installed);
    // Mapped as an image (SEC_IMAGE), as the game has it, without running its DllMain.
    const HMODULE mapped = LoadLibraryExW(installed.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    REQUIRE(mapped != nullptr);
    const StageResult r = stage_package(temp.dir, package_file(temp, make_package({})), stage_options());
    INFO(r.message);
    CHECK(r.ok());
    CHECK(r.loader == LoaderStep::Replaced);
    const fs::path retired = versions::version_dir(temp.anvil(), "1.28.0") / "version.dll.retired";
    CHECK(read(installed) == "loader 1.29.0");
    CHECK(read(retired) == loader_before);
    CHECK(read_update_state(temp.anvil()).loader_waiting.empty());
    FreeLibrary(mapped);
    CHECK(DeleteFileW(retired.c_str()));
}

// ---- the anvil-update plugin's updater (anvil-update.updater) ---------------

namespace {

// An Updater over a fake network, with what it logged and told.
struct UpdaterRig {
    std::mutex mutex;
    std::vector<std::string> lines;
    std::vector<uint32_t> phases;  // each status() seen at a change
    std::vector<uint32_t> steps;   // the steps seen while RUNNING
    std::atomic<int> changes{0};
    anvil_update::Updater* updater = nullptr;

    anvil_update::UpdaterConfig config(const Temp& temp, Fetch fetch) {
        anvil_update::UpdaterConfig c;
        c.game_dir = temp.dir;
        c.running = "1.28.0";
        c.fetch = std::move(fetch);
        c.keys = std::vector<trusted::PublicKey>{};
        c.signatures_required = false;
        c.loader_abi_of = [](const fs::path&) { return 1u; };
        c.log = [this](bool warning, const std::string& line) {
            std::lock_guard lock(mutex);
            lines.push_back(std::string(warning ? "warn " : "info ") + line);
        };
        // As the overlay's subscriber: read the status again, nothing more.
        c.changed = [this] {
            ++changes;
            if (updater == nullptr) return;
            AnvilUpdateStatus s{};
            s.size = sizeof(s);
            updater->status(&s);
            std::lock_guard lock(mutex);
            if (phases.empty() || phases.back() != s.phase) phases.push_back(s.phase);
            if (s.phase == ANVIL_UPDATE_RUNNING && (steps.empty() || steps.back() != s.step)) steps.push_back(s.step);
        };
        return c;
    }
    bool logged(std::string_view part) {
        std::lock_guard lock(mutex);
        return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
    }
};

AnvilUpdateStatus status_of(const anvil_update::Updater& updater) {
    AnvilUpdateStatus s{};
    s.size = sizeof(s);
    updater.status(&s);
    return s;
}

std::vector<std::string> notes_of(const anvil_update::Updater& updater, const char* language) {
    std::vector<std::string> lines;
    const uint32_t count = updater.notes(language, +[](const char* line, void* context) {
        static_cast<std::vector<std::string>*>(context)->push_back(line);
    }, &lines);
    CHECK(count == lines.size());
    return lines;
}

}  // namespace

TEST_CASE("anvil-update: the updater checks, stages and says where it stands", "[update][updater]") {
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    set_current(temp.anvil(), "1.28.0");
    write(temp.dir / "version.dll", "loader 1.28.0");
    FakeNet net;
    net.piece = 4096;
    const std::string package = make_package({});
    const std::string pin_url = std::string(kCatalog) + "anvil.json";
    const Artifact artifact = artifact_of("1.29.0", "anvil-windows-x64.zip", package);
    net.bodies[pin_url] = pin_json("1.29.0", package);
    net.bodies[artifact.url] = package;
    UpdaterRig rig;

    SECTION("off sends nothing") {
        anvil_update::Updater u(rig.config(temp, net.fetch()));
        rig.updater = &u;
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_OFF, 0) == ANVIL_OK);
        u.wait_idle();
        const AnvilUpdateStatus s = status_of(u);
        CHECK(s.phase == ANVIL_UPDATE_OFF);
        CHECK(s.mode == ANVIL_UPDATE_MODE_OFF);
        CHECK(std::string(s.installed) == "1.28.0");
        CHECK(std::string(s.running) == "1.28.0");
        CHECK(net.asked.empty());
        CHECK(rig.logged("update check: updates are off, nothing is sent"));
        CHECK(u.update_now() == ANVIL_ERROR_WRONG_PHASE);
        CHECK(u.check(3, 0) == ANVIL_ERROR_INVALID_ARGUMENT);
    }
    SECTION("a check asked for before ready and then turned off sends nothing") {
        anvil_update::Updater u(rig.config(temp, net.fetch()));
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
        CHECK(u.check(ANVIL_UPDATE_MODE_OFF, 1) == ANVIL_OK);
        u.game_ready();
        u.wait_idle();
        CHECK(status_of(u).phase == ANVIL_UPDATE_OFF);
        CHECK(net.asked.empty());
    }
    SECTION("a benchmark start never checks") {
        anvil_update::UpdaterConfig config = rig.config(temp, net.fetch());
        config.benchmark = true;
        anvil_update::Updater u(std::move(config));
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 1) == ANVIL_OK);
        u.wait_idle();
        CHECK(status_of(u).phase == ANVIL_UPDATE_OFF);
        CHECK(net.asked.empty());
        CHECK(rig.logged("none in a benchmark start (ANVIL_BENCHMARK)"));
    }
    SECTION("newer: offered with its notes, then staged") {
        anvil_update::Updater u(rig.config(temp, net.fetch()));
        rig.updater = &u;
        const uint64_t before = status_of(u).generation;
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
        // The check waits for anvil-game.ready: nothing runs yet.
        CHECK(status_of(u).phase == ANVIL_UPDATE_IDLE);
        CHECK(net.asked.empty());
        u.game_ready();
        u.wait_idle();
        AnvilUpdateStatus s = status_of(u);
        CHECK(s.phase == ANVIL_UPDATE_NEWER);
        CHECK(s.generation > before);
        CHECK(rig.changes.load() > 0);
        CHECK(s.mode == ANVIL_UPDATE_MODE_NOTIFY);
        CHECK(s.by_player == 0);
        CHECK(s.error == ANVIL_UPDATE_ERROR_NONE);
        CHECK(std::string(s.latest) == "1.29.0");
        CHECK(std::string(s.installed) == "1.28.0");
        CHECK(std::string(s.staged).empty());
        CHECK(s.pin_signed == 0);
        CHECK(s.sequence == 0);
        CHECK(notes_of(u, "de") == std::vector<std::string>{"Schneller."});
        CHECK(notes_of(u, "fr") == std::vector<std::string>{"Faster starts.", "Fixes."});  // en
        CHECK(u.notes("en", nullptr, nullptr) == 2);
        CHECK(rig.logged("update check (notify): reading the Anvil pin"));
        CHECK(rig.logged("update check: the pin is Anvil 1.29.0, installed 1.28.0: newer, offered"));

        // Once per start, unless the player asks.
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
        u.wait_idle();
        CHECK(net.count(pin_url) == 1);
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 1) == ANVIL_OK);
        u.wait_idle();
        CHECK(net.count(pin_url) == 2);
        CHECK(status_of(u).by_player == 1);
        CHECK(status_of(u).phase == ANVIL_UPDATE_NEWER);
        CHECK(u.cancel() == ANVIL_ERROR_NOT_FOUND);
        CHECK(u.retry_rolled_back() == ANVIL_ERROR_NOT_FOUND);

        CHECK(u.update_now() == ANVIL_OK);
        u.wait_idle();
        s = status_of(u);
        INFO(s.message);
        CHECK(s.phase == ANVIL_UPDATE_STAGED);
        CHECK(s.error == ANVIL_UPDATE_ERROR_NONE);
        CHECK(std::string(s.staged) == "1.29.0");
        CHECK(std::string(s.installed) == "1.29.0");
        CHECK(std::string(s.previous) == "1.28.0");
        CHECK(std::string(s.running) == "1.28.0");
        CHECK(s.pending == 1);
        CHECK(current_of(temp.anvil()).current == "1.29.0");
        CHECK(read(temp.dir / "version.dll") == "loader 1.29.0");
        CHECK(rig.logged("update: downloading and staging Anvil 1.29.0"));
        CHECK(rig.logged("update: Anvil 1.29.0 is staged and starts at the next start"));
        {
            std::lock_guard lock(rig.mutex);
            CHECK(std::find(rig.phases.begin(), rig.phases.end(), uint32_t(ANVIL_UPDATE_RUNNING)) != rig.phases.end());
            CHECK(rig.phases.back() == ANVIL_UPDATE_STAGED);
            CHECK(rig.steps.front() == ANVIL_UPDATE_STEP_DOWNLOAD);
            CHECK(rig.steps.back() == ANVIL_UPDATE_STEP_SWITCH);
            CHECK(std::is_sorted(rig.steps.begin(), rig.steps.end()));
        }
        CHECK(u.update_now() == ANVIL_ERROR_WRONG_PHASE);
    }
    SECTION("up to date") {
        net.bodies[pin_url] = pin_json("1.28.0", package);
        anvil_update::Updater u(rig.config(temp, net.fetch()));
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_AUTO, 0) == ANVIL_OK);
        u.wait_idle();
        const AnvilUpdateStatus s = status_of(u);
        CHECK(s.phase == ANVIL_UPDATE_UP_TO_DATE);
        CHECK(s.mode == ANVIL_UPDATE_MODE_AUTO);
        CHECK(std::string(s.latest) == "1.28.0");
        CHECK(u.update_now() == ANVIL_ERROR_WRONG_PHASE);
        CHECK(net.count(artifact.url) == 0);
        CHECK(rig.logged("installed 1.28.0: not offered"));
    }
    SECTION("offline") {
        net.bodies.clear();
        anvil_update::Updater u(rig.config(temp, net.fetch()));
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
        u.wait_idle();
        const AnvilUpdateStatus s = status_of(u);
        CHECK(s.phase == ANVIL_UPDATE_FAILED);
        CHECK(s.error == ANVIL_UPDATE_ERROR_OFFLINE);
        CHECK(s.win32 == 12007);
        CHECK_FALSE(std::string(s.message).empty());
        CHECK(u.update_now() == ANVIL_ERROR_WRONG_PHASE);  // no newer version was found
        CHECK(rig.logged("warn update check: offline: "));
    }
    SECTION("a network that cannot be used is not asked") {
        anvil_update::UpdaterConfig config = rig.config(temp, net.fetch());
        int asked = 0;
        config.network_ready = [&](std::string& why) {
            ++asked;
            why = "winhttp.dll cannot be loaded (error 126)";
            return false;
        };
        anvil_update::Updater u(std::move(config));
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
        u.wait_idle();
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 1) == ANVIL_OK);
        u.wait_idle();
        const AnvilUpdateStatus s = status_of(u);
        CHECK(s.phase == ANVIL_UPDATE_FAILED);
        CHECK(s.error == ANVIL_UPDATE_ERROR_OFFLINE);
        CHECK(std::string(s.message) == "winhttp.dll cannot be loaded (error 126)");
        CHECK(asked == 1);
        CHECK(net.asked.empty());
    }
    SECTION("cancel stops the download; the version is still offered") {
        net.piece = 64;  // the first piece is not the whole package
        std::atomic<bool> started{false}, release{false}, gate{true};
        Fetch inner = net.fetch();
        Fetch gated = [&, inner](const std::string& url, uint64_t limit, FetchKind kind, const Sink& sink) {
            if (url != artifact.url || !gate.exchange(false)) return inner(url, limit, kind, sink);
            bool first = true;
            return inner(url, limit, kind, [&](std::string_view piece) {
                if (first) {
                    first = false;
                    if (!sink(piece)) return false;
                    started = true;
                    while (!release.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    return true;
                }
                return sink(piece);
            });
        };
        anvil_update::Updater u(rig.config(temp, gated));
        u.game_ready();
        CHECK(u.cancel() == ANVIL_ERROR_NOT_FOUND);
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
        u.wait_idle();
        REQUIRE(status_of(u).phase == ANVIL_UPDATE_NEWER);
        CHECK(u.update_now() == ANVIL_OK);
        while (!started.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        AnvilUpdateStatus s = status_of(u);
        CHECK(s.phase == ANVIL_UPDATE_RUNNING);
        CHECK(s.step == ANVIL_UPDATE_STEP_DOWNLOAD);
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 1) == ANVIL_ERROR_WRONG_PHASE);
        CHECK(u.update_now() == ANVIL_ERROR_WRONG_PHASE);
        CHECK(u.retry_rolled_back() == ANVIL_ERROR_WRONG_PHASE);
        CHECK(u.cancel() == ANVIL_OK);
        release = true;
        u.wait_idle();
        s = status_of(u);
        CHECK(s.phase == ANVIL_UPDATE_NEWER);
        CHECK(s.error == ANVIL_UPDATE_ERROR_NONE);
        CHECK(current_of(temp.anvil()).current == "1.28.0");
        CHECK_FALSE(on_disk(versions::version_dir(temp.anvil(), "1.29.0")));

        // And again, to the end.
        CHECK(u.update_now() == ANVIL_OK);
        u.wait_idle();
        CHECK(status_of(u).phase == ANVIL_UPDATE_STAGED);
        CHECK(current_of(temp.anvil()).current == "1.29.0");
    }
    SECTION("a short status is filled up to its size") {
        anvil_update::Updater u(rig.config(temp, net.fetch()));
        AnvilUpdateStatus s;
        std::memset(&s, 0x7F, sizeof(s));
        s.size = static_cast<uint32_t>(offsetof(AnvilUpdateStatus, running));
        u.status(&s);
        CHECK(s.size == offsetof(AnvilUpdateStatus, running));
        CHECK(s.phase == ANVIL_UPDATE_IDLE);
        CHECK(static_cast<unsigned char>(s.running[0]) == 0x7F);
    }
}

TEST_CASE("anvil-update: Try again after a rollback", "[update][updater]") {
    Temp temp;
    FakeNet net;
    UpdaterRig rig;
    {
        anvil_update::Updater nothing(rig.config(temp, net.fetch()));
        CHECK(nothing.retry_rolled_back() == ANVIL_ERROR_NOT_FOUND);
    }
    install_version(temp.anvil(), "1.28.0");
    install_version(temp.anvil(), "1.29.0");
    versions::CurrentFile rolled;
    rolled.current = "1.28.0";
    rolled.rolled_back_from = "1.29.0";
    std::string error;
    REQUIRE(versions::write_current(versions::current_file(temp.anvil()), rolled, error));

    anvil_update::Updater u(rig.config(temp, net.fetch()));
    AnvilUpdateStatus s = status_of(u);
    CHECK(std::string(s.rolled_back_from) == "1.29.0");
    CHECK(std::string(s.installed) == "1.28.0");
    CHECK(u.retry_rolled_back() == ANVIL_OK);
    u.wait_idle();
    s = status_of(u);
    INFO(s.message);
    CHECK(s.phase == ANVIL_UPDATE_STAGED);
    CHECK(std::string(s.staged) == "1.29.0");
    CHECK(std::string(s.installed) == "1.29.0");
    CHECK(std::string(s.previous) == "1.28.0");
    CHECK(std::string(s.rolled_back_from).empty());
    CHECK(s.pending == 1);
    CHECK(current_of(temp.anvil()).current == "1.29.0");
    CHECK(u.retry_rolled_back() == ANVIL_ERROR_NOT_FOUND);
    CHECK(net.asked.empty());
    CHECK(rig.logged("update: Anvil 1.29.0 is tried again from the next start"));
}

TEST_CASE("anvil-update: a setting changed in the start checks again, not as the player's Check now", "[update][updater]") {
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    install_version(temp.anvil(), "1.29.0");
    write(temp.dir / "version.dll", "loader 1.28.0");
    FakeNet net;
    net.piece = 4096;
    const std::string package = make_package({});
    const std::string pin_url = std::string(kCatalog) + "anvil.json";
    net.bodies[pin_url] = pin_json("1.29.0", package);
    UpdaterRig rig;

    const auto settings_changed = [&](const char* what) {
        INFO(what);
        anvil_update::Updater u(rig.config(temp, net.fetch()));
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
        u.wait_idle();
        CHECK(status_of(u).phase == ANVIL_UPDATE_UP_TO_DATE);
        // The same mode again: once per start.
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
        u.wait_idle();
        CHECK(net.count(pin_url) == 1);
        // The player turns Updates to Automatic: checked again, and the version stays unoffered.
        CHECK(u.check(ANVIL_UPDATE_MODE_AUTO, 0) == ANVIL_OK);
        u.wait_idle();
        CHECK(net.count(pin_url) == 2);
        AnvilUpdateStatus s = status_of(u);
        CHECK(s.phase == ANVIL_UPDATE_UP_TO_DATE);
        CHECK(s.mode == ANVIL_UPDATE_MODE_AUTO);
        CHECK(s.by_player == 0);
        CHECK(u.update_now() == ANVIL_ERROR_WRONG_PHASE);
        // Off and back: the same.
        CHECK(u.check(ANVIL_UPDATE_MODE_OFF, 0) == ANVIL_OK);
        CHECK(status_of(u).phase == ANVIL_UPDATE_OFF);
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
        u.wait_idle();
        CHECK(net.count(pin_url) == 3);
        CHECK(status_of(u).phase == ANVIL_UPDATE_UP_TO_DATE);
        // Only the player's Check now offers it (spec §8).
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 1) == ANVIL_OK);
        u.wait_idle();
        s = status_of(u);
        CHECK(s.phase == ANVIL_UPDATE_NEWER);
        CHECK(s.by_player == 1);
    };

    SECTION("the version the loader rolled back from") {
        versions::CurrentFile rolled;
        rolled.current = "1.28.0";
        rolled.rolled_back_from = "1.29.0";
        std::string error;
        REQUIRE(versions::write_current(versions::current_file(temp.anvil()), rolled, error));
        settings_changed("rolled back from");
    }
    SECTION("the version the player declined") {
        set_current(temp.anvil(), "1.28.0");
        UpdateState state;
        state.declined = "1.29.0";
        std::string error;
        REQUIRE(write_update_state(temp.anvil(), state, error));
        settings_changed("declined");
    }
}

TEST_CASE("anvil-update: a mode chosen while a check runs counts when it ends", "[update][updater]") {
    // anvil#869: the player picks another mode while the start's check reads the pin.
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    set_current(temp.anvil(), "1.28.0");
    write(temp.dir / "version.dll", "loader 1.28.0");
    FakeNet net;
    const std::string package = make_package({});
    const std::string pin_url = std::string(kCatalog) + "anvil.json";
    net.bodies[pin_url] = pin_json("1.29.0", package);
    std::atomic<bool> entered{false}, release{false};
    Fetch inner = net.fetch();
    Fetch slow = [&](const std::string& url, uint64_t limit, FetchKind kind, const Sink& sink) {
        if (!entered.exchange(true)) {
            while (!release) Sleep(1);
        }
        return inner(url, limit, kind, sink);
    };
    UpdaterRig rig;
    anvil_update::Updater u(rig.config(temp, slow));
    rig.updater = &u;
    u.game_ready();
    CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
    while (!entered) Sleep(1);

    SECTION("off drops the running check's result") {
        CHECK(u.check(ANVIL_UPDATE_MODE_OFF, 0) == ANVIL_OK);
        CHECK(status_of(u).mode == ANVIL_UPDATE_MODE_OFF);
        release = true;
        u.wait_idle();
        const AnvilUpdateStatus s = status_of(u);
        CHECK(s.phase == ANVIL_UPDATE_OFF);
        CHECK(s.mode == ANVIL_UPDATE_MODE_OFF);
        CHECK(rig.logged("updates were turned off during the check"));
        CHECK(net.count(pin_url) == 1);
    }
    SECTION("another mode checks again once the running check ends") {
        CHECK(u.check(ANVIL_UPDATE_MODE_AUTO, 0) == ANVIL_OK);
        release = true;
        u.wait_idle();
        const AnvilUpdateStatus s = status_of(u);
        CHECK(s.phase == ANVIL_UPDATE_NEWER);
        CHECK(s.mode == ANVIL_UPDATE_MODE_AUTO);
        CHECK(s.by_player == 0);
        CHECK(net.count(pin_url) == 2);
    }
    SECTION("the same mode again is answered by the running check") {
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
        release = true;
        u.wait_idle();
        CHECK(status_of(u).phase == ANVIL_UPDATE_NEWER);
        CHECK(net.count(pin_url) == 1);
    }
}

TEST_CASE("anvil-update: Try again when the version folder is gone", "[update][updater]") {
    Temp temp;
    FakeNet net;
    UpdaterRig rig;
    install_version(temp.anvil(), "1.28.0");
    versions::CurrentFile rolled;
    rolled.current = "1.28.0";
    rolled.rolled_back_from = "1.29.0";
    std::string error;
    REQUIRE(versions::write_current(versions::current_file(temp.anvil()), rolled, error));
    anvil_update::Updater u(rig.config(temp, net.fetch()));
    CHECK(u.retry_rolled_back() == ANVIL_OK);
    u.wait_idle();
    const AnvilUpdateStatus s = status_of(u);
    CHECK(s.phase == ANVIL_UPDATE_FAILED);
    CHECK(s.error == ANVIL_UPDATE_ERROR_FILE_ERROR);
    CHECK_FALSE(std::string(s.message).empty());
    CHECK(current_of(temp.anvil()).current == "1.28.0");
    CHECK(rig.logged("warn update: cannot try Anvil 1.29.0 again: "));
}

TEST_CASE("anvil-update: the test source serves a folder by file name", "[update][updater]") {
    CHECK(anvil::update::url_file_name(std::string(kCatalog) + "anvil.json") == "anvil.json");
    CHECK(anvil::update::url_file_name(std::string(kCatalog) + "anvil.signed.json?x=1#y") == "anvil.signed.json");
    CHECK(anvil::update::url_file_name(std::string(kPrimary) + "1.29.0/anvil-windows-x64.zip") ==
          "anvil-windows-x64.zip");
    CHECK(anvil::update::url_file_name("anvil.json") == "anvil.json");
    CHECK(anvil::update::url_file_name(std::string(kCatalog)).empty());
    CHECK(anvil::update::url_file_name("https://x/..").empty());
    CHECK(anvil::update::url_file_name("https://x/.").empty());
    CHECK(anvil::update::url_file_name("https://x/a\\b.zip").empty());
    CHECK(anvil::update::url_file_name("https://x/c:b.zip").empty());

    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    set_current(temp.anvil(), "1.28.0");
    write(temp.dir / "version.dll", "loader 1.28.0");
    PackageSpec spec;
    spec.files["big.bin"] = std::string(200 * 1024 + 3, 'b');  // several 64 KB pieces
    const std::string package = make_package(spec);
    const fs::path source = temp.dir / "source";
    write(source / "anvil.json", pin_json("1.29.0", package));
    write(source / "anvil-windows-x64.zip", package);
    const Fetch fetch = anvil::update::folder_fetch(source);

    std::string got;
    FetchResult r = fetch(std::string(kCatalog) + "anvil.json", 1 << 20, FetchKind::Small, [&](std::string_view p) {
        got.append(p);
        return true;
    });
    CHECK(r.ok);
    CHECK(got == read(source / "anvil.json"));
    r = fetch(std::string(kCatalog) + "anvil.signed.json", 1 << 20, FetchKind::Small, [](std::string_view) { return true; });
    CHECK_FALSE(r.ok);
    CHECK(r.http_status == 404);
    r = fetch(std::string(kCatalog) + "anvil.json", 3, FetchKind::Small, [](std::string_view) { return true; });
    CHECK_FALSE(r.ok);
    r = fetch(std::string(kCatalog) + "anvil.json", 1 << 20, FetchKind::Small, [](std::string_view) { return false; });
    CHECK(r.cancelled);

    // The pace waits before each 64 KB piece: four pieces wait at least 4 x 25 ms.
    write(source / "raw.bin", std::string(3 * 64 * 1024 + 5, 'r'));
    const auto started = std::chrono::steady_clock::now();
    size_t pieces = 0;
    r = anvil::update::folder_fetch(source, 25)(std::string(kCatalog) + "raw.bin", 1 << 20, FetchKind::Download,
                                                [&](std::string_view) { return ++pieces > 0; });
    CHECK((r.ok && pieces == 4));
    CHECK(std::chrono::steady_clock::now() - started >= std::chrono::milliseconds(100));
    SetEnvironmentVariableW(L"ANVIL_UPDATE_TEST_PACE_MS", L"40");
    CHECK(anvil::update::test_source_pace_ms() == 40);
    SetEnvironmentVariableW(L"ANVIL_UPDATE_TEST_PACE_MS", L"5000");
    CHECK(anvil::update::test_source_pace_ms() == 1000);
    SetEnvironmentVariableW(L"ANVIL_UPDATE_TEST_PACE_MS", L"fast");
    CHECK(anvil::update::test_source_pace_ms() == 0);
    SetEnvironmentVariableW(L"ANVIL_UPDATE_TEST_PACE_MS", nullptr);
    CHECK(anvil::update::test_source_pace_ms() == 0);

    UpdaterRig rig;
    anvil_update::Updater u(rig.config(temp, fetch));
    u.game_ready();
    CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 1) == ANVIL_OK);
    u.wait_idle();
    REQUIRE(status_of(u).phase == ANVIL_UPDATE_NEWER);
    CHECK(u.update_now() == ANVIL_OK);
    u.wait_idle();
    const AnvilUpdateStatus s = status_of(u);
    INFO(s.message);
    CHECK(s.phase == ANVIL_UPDATE_STAGED);
    CHECK(read(versions::version_dir(temp.anvil(), "1.29.0") / "big.bin") == spec.files["big.bin"]);
}

TEST_CASE("anvil-update: auto stages a signed pin without a click (ADR 0026 step U5)", "[update][updater]") {
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    set_current(temp.anvil(), "1.28.0");
    write(temp.dir / "version.dll", "loader 1.28.0");
    FakeNet net;
    net.piece = 4096;
    const std::string package = make_package({});
    const std::string plain_url = std::string(kCatalog) + "anvil.json";
    const std::string signed_url = std::string(kCatalog) + "anvil.signed.json";
    const Artifact artifact = artifact_of("1.29.0", "anvil-windows-x64.zip", package);
    const TestKey key;
    net.bodies[plain_url] = pin_json("1.29.0", package);
    net.bodies[signed_url] = envelope("anvil.json", 7, pin_json("1.29.0", package), key);
    net.bodies[artifact.url] = package;
    UpdaterRig rig;
    anvil_update::UpdaterConfig config = rig.config(temp, net.fetch());
    config.keys = std::vector<trusted::PublicKey>{key.public_key()};
    config.auto_available = true;

    SECTION("a signed pin: downloaded and staged for the next start") {
        anvil_update::Updater u(std::move(config));
        rig.updater = &u;
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_AUTO, 0) == ANVIL_OK);
        u.wait_idle();
        const AnvilUpdateStatus s = status_of(u);
        INFO(s.message);
        CHECK(s.phase == ANVIL_UPDATE_STAGED);
        CHECK(s.mode == ANVIL_UPDATE_MODE_AUTO);
        CHECK(s.pin_signed == 1);
        CHECK(s.by_player == 0);
        CHECK(std::string(s.staged) == "1.29.0");
        CHECK(net.count(plain_url) == 0);  // auto reads only the envelope
        CHECK(net.count(artifact.url) == 1);
        CHECK(rig.logged("update: automatic updates: Anvil 1.29.0 has a pin signed by the Anvil team"));
        CHECK(fs::exists(versions::version_dir(temp.anvil(), "1.29.0") / "manifest.txt"));
        // The overlay never saw an offer: the phases went from the check to the download.
        CHECK(std::find(rig.phases.begin(), rig.phases.end(), static_cast<uint32_t>(ANVIL_UPDATE_NEWER)) == rig.phases.end());
    }
    SECTION("notify with the same signed pin only offers") {
        anvil_update::Updater u(std::move(config));
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
        u.wait_idle();
        CHECK(status_of(u).phase == ANVIL_UPDATE_NEWER);
        CHECK(status_of(u).auto_available == 1);
        CHECK(net.count(artifact.url) == 0);
    }
    SECTION("an envelope that does not verify stages nothing") {
        const TestKey other;
        net.bodies[signed_url] = envelope("anvil.json", 7, pin_json("1.29.0", package), other);
        anvil_update::Updater u(std::move(config));
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_AUTO, 0) == ANVIL_OK);
        u.wait_idle();
        CHECK(status_of(u).phase == ANVIL_UPDATE_FAILED);
        CHECK(net.count(artifact.url) == 0);
        CHECK_FALSE(fs::exists(versions::version_dir(temp.anvil(), "1.29.0")));
    }
    SECTION("a build that knows no key: auto stays an offer") {
        config.keys = std::vector<trusted::PublicKey>{};
        config.auto_available = false;
        anvil_update::Updater u(std::move(config));
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_AUTO, 0) == ANVIL_OK);
        u.wait_idle();
        CHECK(status_of(u).phase == ANVIL_UPDATE_NEWER);
        CHECK(net.count(artifact.url) == 0);
        CHECK(rig.logged("update: automatic updates need a pin signed by a key this build knows; Anvil 1.29.0 is offered instead"));
    }
    SECTION("a benchmark start never stages") {
        config.benchmark = true;
        anvil_update::Updater u(std::move(config));
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_AUTO, 0) == ANVIL_OK);
        u.wait_idle();
        CHECK(status_of(u).phase == ANVIL_UPDATE_OFF);
        CHECK(net.asked.empty());
    }
}

TEST_CASE("anvil-update: a withdrawn version is never staged, and dropped while unused (ADR 0026 point 17)",
          "[update][updater]") {
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    set_current(temp.anvil(), "1.28.0");
    write(temp.dir / "version.dll", "loader 1.28.0");
    FakeNet net;
    net.piece = 4096;
    const std::string package = make_package({});
    const std::string signed_url = std::string(kCatalog) + "anvil.signed.json";
    const Artifact artifact = artifact_of("1.29.0", "anvil-windows-x64.zip", package);
    const TestKey key;
    const auto pin_with = [&](const std::string& version, const std::string& withdrawn, int64_t sequence) {
        std::string json = pin_json(version, package);
        json.insert(json.rfind('}'), ", \"withdrawn\": [\"" + withdrawn + "\"]");
        return envelope("anvil.json", sequence, json, key);
    };
    net.bodies[artifact.url] = package;
    UpdaterRig rig;
    anvil_update::UpdaterConfig config = rig.config(temp, net.fetch());
    config.keys = std::vector<trusted::PublicKey>{key.public_key()};
    config.auto_available = true;

    SECTION("auto does not stage a pinned version the list withdraws") {
        net.bodies[signed_url] = pin_with("1.29.0", "1.29.0", 7);
        anvil_update::Updater u(std::move(config));
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_AUTO, 0) == ANVIL_OK);
        u.wait_idle();
        CHECK(status_of(u).phase == ANVIL_UPDATE_UP_TO_DATE);
        CHECK(net.count(artifact.url) == 0);
        CHECK(current_of(temp.anvil()).current == "1.28.0");
    }
    SECTION("a staged, unused version is dropped at the next check") {
        net.bodies[signed_url] = pin_with("1.29.0", "1.27.0", 7);
        anvil_update::Updater u(std::move(config));
        rig.updater = &u;
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_AUTO, 0) == ANVIL_OK);
        u.wait_idle();
        REQUIRE(status_of(u).phase == ANVIL_UPDATE_STAGED);
        REQUIRE(current_of(temp.anvil()).current == "1.29.0");
        // The team withdraws 1.29.0 and pins nothing newer yet; the player checks again in the same start.
        net.bodies[signed_url] = pin_with("1.29.0", "1.29.0", 8);
        CHECK(u.check(ANVIL_UPDATE_MODE_AUTO, 1) == ANVIL_OK);
        u.wait_idle();
        const AnvilUpdateStatus s = status_of(u);
        CHECK(std::string(s.staged).empty());
        CHECK(s.phase != ANVIL_UPDATE_NEWER);
        CHECK(current_of(temp.anvil()).current == "1.28.0");
        CHECK(rig.logged("update: the Anvil team withdrew Anvil 1.29.0; it was staged and not started"));
        CHECK(net.count(artifact.url) == 1);
        // ... and the list waits for the loader.
        CHECK(versions::read_withdrawn(temp.anvil()).sequence == 8);
        CHECK(versions::read_withdrawn(temp.anvil()).has("1.29.0"));
    }
    SECTION("a signed file that pins nothing still withdraws") {
        net.bodies[signed_url] = envelope("anvil.json", 9, R"({"schema": 1, "anvil": null, "withdrawn": ["1.28.0"]})", key);
        anvil_update::Updater u(std::move(config));
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_AUTO, 0) == ANVIL_OK);
        u.wait_idle();
        CHECK(versions::read_withdrawn(temp.anvil()).has("1.28.0"));
    }
    SECTION("a plain file withdraws nothing") {
        config.keys = std::vector<trusted::PublicKey>{};
        config.auto_available = false;
        std::string json = pin_json("1.29.0", package);
        json.insert(json.rfind('}'), ", \"withdrawn\": [\"1.28.0\"]");
        net.bodies[std::string(kCatalog) + "anvil.json"] = json;
        anvil_update::Updater u(std::move(config));
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
        u.wait_idle();
        CHECK(status_of(u).phase == ANVIL_UPDATE_NEWER);
        CHECK_FALSE(fs::exists(versions::withdrawn_file(temp.anvil())));
    }
}

TEST_CASE("anvil-update: a pending version in a folder that refuses current.toml's replace (anvil#865)", "[update][updater]") {
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    install_version(temp.anvil(), "1.29.0");
    set_current(temp.anvil(), "1.29.0", "1.28.0", true);
    write(temp.dir / "version.dll", "loader 1.29.0");
    UpdaterRig rig;
    FakeNet net;
    {
        anvil_update::Updater u(rig.config(temp, net.fetch()));
        CHECK(status_of(u).rollback_off == 0);
    }
    const fs::path file = versions::current_file(temp.anvil());
    REQUIRE(SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_READONLY));
    {
        anvil_update::Updater u(rig.config(temp, net.fetch()));
        const AnvilUpdateStatus s = status_of(u);
        CHECK(s.rollback_off == 1);
        CHECK(s.pending == 1);
        CHECK(rig.logged("update: 1.29.0 is pending and anvil/versions/current.toml cannot be replaced here"));
    }
    // Not pending: nothing to tell, whatever the folder allows.
    REQUIRE(SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_NORMAL));
    set_current(temp.anvil(), "1.29.0", "1.28.0", false);
    REQUIRE(SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_READONLY));
    {
        anvil_update::Updater u(rig.config(temp, net.fetch()));
        CHECK(status_of(u).rollback_off == 0);
    }
    REQUIRE(SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_NORMAL));
}

// ---- catalog plugin updates in the game (ADR 0006 amendment, ADR 0026 point 10) ----

namespace {

std::string catalog_json(const std::vector<catalog::CatalogPlugin>& list) {
    std::string out = "{\"schema\": 1, \"plugins\": [";
    for (size_t i = 0; i < list.size(); ++i) {
        const catalog::CatalogPlugin& p = list[i];
        out += std::string(i == 0 ? "" : ", ") + "{\"id\": \"" + p.id + "\", \"name\": \"" + p.name + "\", \"page\": \"" +
               p.page + "\", \"version\": \"" + p.version + "\", \"affects_gameplay\": " +
               (p.affects_gameplay ? "true" : "false") +
               (p.anvil.empty() ? std::string() : ", \"anvil\": \"" + p.anvil + "\"") + ", \"zip\": {\"url\": \"" + p.zip.url + "\", \"size\": " +
               std::to_string(p.zip.size) + ", \"sha256\": \"" + p.zip.sha256 + "\"}}";
    }
    return out + "]}";
}

std::vector<AnvilUpdatePlugin> plugins_of(const anvil_update::Updater& updater) {
    std::vector<AnvilUpdatePlugin> list(updater.plugins(nullptr, 0));
    for (AnvilUpdatePlugin& p : list) p.size = sizeof(p);
    CHECK(updater.plugins(list.data(), static_cast<uint32_t>(list.size())) == list.size());
    return list;
}

}  // namespace

TEST_CASE("anvil-update: the same check reads the plugin catalog and stages an update", "[update][updater][plugins]") {
    Temp temp;
    install_version(temp.anvil(), "1.28.0");
    set_current(temp.anvil(), "1.28.0");
    write(temp.dir / "version.dll", "loader 1.28.0");
    const fs::path plugins = temp.anvil() / "plugins";
    const fs::path staged = staged_plugins_dir(temp.anvil());
    write(plugins / "map-tools" / "plugin.toml", "id = \"map-tools\"\nversion = \"1.0.0\"\n");
    write(plugins / "map-tools" / "map-tools.dll", "old");
    write(plugins / "sieges" / "plugin.toml", "id = \"sieges\"\nversion = \"2.0.0\"\n");
    FakeNet net;
    net.piece = 4096;
    const std::string package = make_package({});
    const std::string pin_url = std::string(kCatalog) + "anvil.json";
    const std::string catalog_url = std::string(kCatalog) + "plugins.json";
    net.bodies[pin_url] = pin_json("1.28.0", package);
    const std::string bytes = plugin_zip("map-tools", "1.1.0", "map-tools/");
    catalog::CatalogPlugin map_tools = catalog_plugin("map-tools", "1.1.0", bytes);
    map_tools.name = "Map Tools";
    map_tools.affects_gameplay = true;
    net.bodies[catalog_url] = catalog_json({map_tools, catalog_plugin("sieges", "2.0.0", "zip")});
    net.bodies[map_tools.zip.url] = bytes;
    UpdaterRig rig;

    SECTION("off reads no catalog") {
        anvil_update::Updater u(rig.config(temp, net.fetch()));
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_OFF, 0) == ANVIL_OK);
        u.wait_idle();
        CHECK(net.asked.empty());
        CHECK(u.plugins(nullptr, 0) == 0);
        CHECK(u.stage_plugin("map-tools") == ANVIL_ERROR_NOT_FOUND);
    }
    SECTION("offered, staged for the next start, and asked once") {
        anvil_update::Updater u(rig.config(temp, net.fetch()));
        rig.updater = &u;
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
        u.wait_idle();
        // The plugin catalog comes with the pin, in the same check: one read of each.
        CHECK(status_of(u).phase == ANVIL_UPDATE_UP_TO_DATE);
        CHECK(net.count(pin_url) == 1);
        CHECK(net.count(catalog_url) == 1);
        CHECK(net.count(map_tools.zip.url) == 0);
        CHECK(rig.logged("update check: the catalog offers map-tools 1.0.0 -> 1.1.0"));
        std::vector<AnvilUpdatePlugin> list = plugins_of(u);
        REQUIRE(list.size() == 1);
        CHECK(list[0].state == ANVIL_UPDATE_PLUGIN_OFFERED);
        CHECK(std::string(list[0].id) == "map-tools");
        CHECK(std::string(list[0].name) == "Map Tools");
        CHECK(std::string(list[0].installed) == "1.0.0");
        CHECK(std::string(list[0].version) == "1.1.0");
        CHECK(list[0].affects_gameplay == 1);
        // A short entry gets what fits.
        AnvilUpdatePlugin small{};
        small.size = static_cast<uint32_t>(offsetof(AnvilUpdatePlugin, error));
        CHECK(u.plugins(&small, 1) == 1);
        CHECK(small.state == ANVIL_UPDATE_PLUGIN_OFFERED);
        CHECK(small.error == 0);

        CHECK(u.stage_plugin("sieges") == ANVIL_ERROR_NOT_FOUND);
        CHECK(u.stage_plugin("map-tools") == ANVIL_OK);
        u.wait_idle();
        list = plugins_of(u);
        REQUIRE(list.size() == 1);
        INFO(list[0].message);
        CHECK(list[0].state == ANVIL_UPDATE_PLUGIN_STAGED);
        CHECK(list[0].done == bytes.size());
        CHECK(list[0].total == bytes.size());
        CHECK(read(staged / "map-tools" / "map-tools.dll") == "new 1.1.0");
        CHECK(read(plugins / "map-tools" / "map-tools.dll") == "old");  // the running game keeps its copy
        CHECK(rig.logged("update: staging plugin map-tools 1.1.0 for the next start"));
        CHECK(rig.logged("it replaces 1.0.0 at the next start"));
        CHECK(u.stage_plugin("map-tools") == ANVIL_OK);  // already staged: nothing more
        u.wait_idle();
        CHECK(net.count(map_tools.zip.url) == 1);

        // The next check sees the staged copy and offers it as staged.
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 1) == ANVIL_OK);
        u.wait_idle();
        list = plugins_of(u);
        REQUIRE(list.size() == 1);
        CHECK(list[0].state == ANVIL_UPDATE_PLUGIN_STAGED);
        CHECK(rig.logged("map-tools 1.0.0 -> 1.1.0 (staged)"));
    }
    SECTION("a download that fails, and Try again") {
        std::string changed = bytes;
        changed[changed.size() / 2] ^= 0x55;
        net.bodies[map_tools.zip.url] = changed;
        anvil_update::Updater u(rig.config(temp, net.fetch()));
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_AUTO, 0) == ANVIL_OK);
        u.wait_idle();
        CHECK(u.stage_plugin("map-tools") == ANVIL_OK);
        u.wait_idle();
        std::vector<AnvilUpdatePlugin> list = plugins_of(u);
        REQUIRE(list.size() == 1);
        CHECK(list[0].state == ANVIL_UPDATE_PLUGIN_FAILED);
        CHECK(list[0].error == static_cast<uint32_t>(Error::HashMismatch));
        CHECK_FALSE(std::string(list[0].message).empty());
        CHECK_FALSE(on_disk(staged));
        CHECK(rig.logged("update: plugin map-tools: "));

        net.bodies[map_tools.zip.url] = bytes;
        CHECK(u.stage_plugin("map-tools") == ANVIL_OK);
        u.wait_idle();
        list = plugins_of(u);
        CHECK(list[0].state == ANVIL_UPDATE_PLUGIN_STAGED);
        CHECK(list[0].error == 0);
        CHECK(read(staged / "map-tools" / "map-tools.dll") == "new 1.1.0");
    }
    SECTION("a catalog that cannot be read offers nothing and leaves the Anvil check as it was") {
        net.bodies.erase(catalog_url);
        anvil_update::Updater u(rig.config(temp, net.fetch()));
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
        u.wait_idle();
        CHECK(status_of(u).phase == ANVIL_UPDATE_UP_TO_DATE);
        CHECK(u.plugins(nullptr, 0) == 0);
        CHECK(rig.logged("warn update check: the plugin catalog: "));
    }
    SECTION("a plugin this Anvil cannot run is not offered") {
        map_tools.anvil = ">=2.0.0";
        net.bodies[catalog_url] = catalog_json({map_tools});
        anvil_update::Updater u(rig.config(temp, net.fetch()));
        u.game_ready();
        CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
        u.wait_idle();
        CHECK(u.plugins(nullptr, 0) == 0);
        CHECK(rig.logged("update check: the catalog offers no plugin update"));
    }
    SECTION("a pin the team's list withdrew is neither offered nor staged") {
        namespace trusted = anvil::trusted;
        const auto withdrawing = [&](std::string version, std::string zip_sha256) {
            trusted::ListedVersion v;
            v.version = std::move(version);
            v.zip_sha256 = std::move(zip_sha256);
            v.withdrawn = trusted::Withdrawal{"2026-12-08", trusted::WithdrawalKind::Other, "a test", false, {}};
            trusted::ListedPlugin p;
            p.game = std::string(trusted::kGame);
            p.id = "map-tools";
            p.versions.push_back(std::move(v));
            auto list = std::make_shared<trusted::List>();
            list->plugins.push_back(std::move(p));
            return std::shared_ptr<const trusted::List>(std::move(list));
        };
        std::shared_ptr<const trusted::List> team = std::make_shared<trusted::List>();
        anvil_update::UpdaterConfig config = rig.config(temp, net.fetch());
        config.team_list = [&] { return team; };

        SECTION("withdrawn by id and version before the check") {
            team = withdrawing("1.1.0", "");
            anvil_update::Updater u(std::move(config));
            u.game_ready();
            CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
            u.wait_idle();
            CHECK(u.plugins(nullptr, 0) == 0);
            CHECK(u.stage_plugin("map-tools") == ANVIL_ERROR_NOT_FOUND);
            CHECK(rig.logged("update check: the team's list withdrew map-tools 1.1.0; it is not offered"));
            CHECK(net.count(map_tools.zip.url) == 0);
        }
        SECTION("withdrawn by its zip under another version") {
            team = withdrawing("0.9.0", map_tools.zip.sha256);
            anvil_update::Updater u(std::move(config));
            u.game_ready();
            CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
            u.wait_idle();
            CHECK(u.plugins(nullptr, 0) == 0);
        }
        SECTION("withdrawn after the offer, before the click") {
            anvil_update::Updater u(std::move(config));
            u.game_ready();
            CHECK(u.check(ANVIL_UPDATE_MODE_NOTIFY, 0) == ANVIL_OK);
            u.wait_idle();
            REQUIRE(u.plugins(nullptr, 0) == 1);
            team = withdrawing("1.1.0", "");
            CHECK(u.stage_plugin("map-tools") == ANVIL_OK);
            u.wait_idle();
            CHECK(u.plugins(nullptr, 0) == 0);
            CHECK_FALSE(on_disk(staged));
            CHECK(net.count(map_tools.zip.url) == 0);
            CHECK(rig.logged("update: the team's list withdrew map-tools 1.1.0; it is not staged"));
        }
    }
}
