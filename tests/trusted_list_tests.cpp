// The team's list reader (ADR 0016, design §14.2, src/core/trusted_list.hpp):
// validation against schema 1, the `schema` rule, unknown fields, source
// levels, withdrawals and blocks, the built-in copy and the copies of a run;
// trust.toml's `by`, anvil.toml's `trusted_list` and anvil check's note.

#include "cli/check.hpp"
#include "core/discovery.hpp"
#include "core/trust.hpp"
#include "core/trusted_list.hpp"
#include "core/withdrawn_kept.hpp"
#include "test_support.hpp"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace anvil;
namespace fs = std::filesystem;

constexpr const char* kNewHash = "59b7bcdde4cfa21bcf05e50ddb19188bd407506cc90cd55bfff0919c73c56497";  // demo 1.1.0
constexpr const char* kOldHash = "cb756ccd3cf1ae00634580bcd7aaed98e6c4f123c3d2bbfd7c3b5cac69d0739a";  // demo 1.0.0, withdrawn
constexpr const char* kBlockedHash = "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc";
const std::string kOtherHash(64, 'd');

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

// The list CI's own fixture (tests/fixtures/catalog/trusted.json): every check passes on it.
// Line ends as LF, whatever the checkout made of them, so the edits below find their text.
std::string fixture() {
    std::string text = read(fs::path(ANVIL_SOURCE_DIR) / "tests" / "fixtures" / "catalog" / "trusted.json");
    std::erase(text, '\r');
    return text;
}

// The fixture with `from` replaced by `to` (once; `from` must be there).
std::string changed(const std::string& from, const std::string& to) {
    std::string text = fixture();
    const size_t at = text.find(from);
    if (at == std::string::npos) throw std::runtime_error("not in the fixture: " + from);
    return text.replace(at, from.size(), to);
}

bool refused(const std::string& json, const std::string& error_part) {
    const trusted::ParseResult r = trusted::parse_list(json);
    if (r.list || r.newer_schema) return false;
    if (r.error.find(error_part) == std::string::npos) {
        std::printf("  (refused with \"%s\", not \"%s\")\n", r.error.c_str(), error_part.c_str());
        return false;
    }
    return true;
}

}  // namespace

int main() {
    run("withdrawn-kept.txt: one hash per line, damaged lines passed by", [] {
        const std::string a(64, 'a'), b(64, 'b');
        const auto kept = parse_withdrawn_kept("  " + std::string(64, 'A') + "  \r\nnot a hash\n" + b + "\n\n" + std::string(63, 'c') + "\n");
        CHECK(kept.size() == 2 && kept.contains(a) && kept.contains(b));
        CHECK(parse_withdrawn_kept(format_withdrawn_kept(kept)) == kept);
        const fs::path dir = fs::temp_directory_path() / ("anvil-kept-" + std::to_string(GetCurrentProcessId()));
        fs::remove_all(dir);
        CHECK(read_withdrawn_kept(dir).empty());
        std::string error;
        CHECK(add_withdrawn_kept(dir, std::string(64, 'B'), error) && error.empty());
        CHECK(add_withdrawn_kept(dir, a, error));
        CHECK(add_withdrawn_kept(dir, a, error));  // twice is once
        CHECK(read_withdrawn_kept(dir) == kept);
        CHECK(!add_withdrawn_kept(dir, "not-a-hash", error) && !error.empty());
        CHECK(fs::exists(withdrawn_kept_file(dir)) && withdrawn_kept_file(dir).filename() == "withdrawn-kept.txt");
        fs::remove_all(dir);
    });

    run("a list that validates: the CI's fixture, every field read", [] {
        const trusted::ParseResult r = trusted::parse_list(fixture());
        CHECK(r.list && r.error.empty() && !r.newer_schema);
        if (!r.list) return;
        const trusted::List& list = *r.list;
        CHECK(list.plugins.size() == 1 && list.blocked.size() == 1);
        const trusted::ListedPlugin& demo = list.plugins[0];
        CHECK(demo.game == "eu4" && demo.id == "demo" && demo.repository == "https://github.com/happy-dwarf-team/demo");
        CHECK(demo.repository_id == 4242 && demo.workflow == ".github/workflows/release.yml" && demo.workshop == "1234567890");
        CHECK(demo.versions.size() == 2 && demo.versions[0].version == "1.1.0" && demo.versions[0].hash == kNewHash);
        CHECK(demo.versions[0].basis == trusted::Basis::Reviewed && !demo.versions[0].withdrawn);
        CHECK(demo.versions[0].commit == std::string(40, 'b') && demo.versions[0].listed == "2026-12-02");
        CHECK(demo.versions[0].zip_url == "https://github.com/happy-dwarf-team/demo/releases/download/v1.1.0/demo-windows-x64.zip");
        CHECK(demo.versions[1].basis == trusted::Basis::Baseline && demo.versions[1].withdrawn);
        CHECK(demo.versions[1].withdrawn->kind == trusted::WithdrawalKind::Crash && demo.versions[1].withdrawn->date == "2026-12-01");
        CHECK(demo.versions[1].withdrawn->reason == "Crashes on load with another plugin.");
        CHECK(list.blocked[0].id == "free-ducats" && list.blocked[0].hash == kBlockedHash && list.blocked[0].workshop == "987654321");
        // The optional fields may be left out.
        CHECK(trusted::parse_list(changed("\"workshop\": \"1234567890\",", "")).list);
        CHECK(trusted::parse_list(changed("\"workshop\": \"987654321\",", "")).list);
        CHECK(trusted::parse_list("{\"schema\": 1, \"plugins\": [], \"blocked\": []}").list);
    });

    run("unknown fields are ignored at every level (ADR 0016 point 5)", [] {
        std::string text = changed("\"schema\": 1,", "\"schema\": 1, \"note\": {\"any\": [1, 2]},");
        text.replace(text.find("\"game\": \"eu4\""), 13, "\"game\": \"eu4\", \"maintainer\": \"x\"");
        text.replace(text.find("\"basis\": \"reviewed\""), 19, "\"basis\": \"reviewed\", \"builds\": [\"b\"]");
        text.replace(text.find("\"kind\": \"crash\""), 15, "\"kind\": \"crash\", \"issue\": 7");
        text.replace(text.find("\"date\": \"2026-12-01\",\n      \"reason\""), 20, "\"date\": \"2026-12-01\", \"source\": null");
        const trusted::ParseResult r = trusted::parse_list(text);
        CHECK(r.list && r.list->plugins.size() == 1 && r.list->blocked.size() == 1);
    });

    run("the schema rule: a newer schema is refused as newer, any other one as invalid", [] {
        const trusted::ParseResult newer = trusted::parse_list(changed("\"schema\": 1,", "\"schema\": 2,"));
        CHECK(!newer.list && newer.newer_schema && newer.error.find("newer") != std::string::npos);
        // A newer schema may change the shape: it is refused as newer all the same.
        CHECK(trusted::parse_list("{\"schema\": 7, \"entries\": {}}").newer_schema);
        CHECK(refused(changed("\"schema\": 1,", "\"schema\": 0,"), "schema is not 1"));
        CHECK(refused(changed("\"schema\": 1,", "\"schema\": \"1\","), "schema is not a number"));
        CHECK(refused(changed("\"schema\": 1,", "\"schema\": 1.5,"), "schema is not a number"));
        CHECK(refused(changed("\"schema\": 1,", ""), "schema is missing"));
    });

    run("a list that does not validate is refused, with the reason", [] {
        CHECK(refused("", "not JSON"));
        CHECK(refused("{\"schema\": 1, \"plugins\": [],", "not JSON"));
        CHECK(refused("[]", "not an object"));
        CHECK(refused("{\"schema\": 1, \"plugins\": []}", "blocked is missing"));
        CHECK(refused("{\"schema\": 1, \"plugins\": {}, \"blocked\": []}", "are not lists"));
        CHECK(refused(changed("\"game\": \"eu4\"", "\"game\": \"\""), "game is not a game name"));
        CHECK(refused(changed("\"id\": \"demo\"", "\"id\": \"Demo\""), "is not a plugin id"));
        CHECK(refused(changed("\"https://github.com/happy-dwarf-team/demo\"", "\"https://gitlab.com/happy-dwarf-team/demo\""),
                      "repository is not"));
        CHECK(refused(changed("\"https://github.com/happy-dwarf-team/demo\"", "\"https://github.com/happy-dwarf-team/demo/\""),
                      "repository is not"));
        CHECK(refused(changed("\"https://github.com/happy-dwarf-team/demo\"", "\"https://github.com/-team/demo\""),
                      "repository is not"));
        CHECK(refused(changed("\"repository_id\": 4242", "\"repository_id\": 0"), "repository_id is not a positive number"));
        CHECK(refused(changed("\"repository_id\": 4242", "\"repository_id\": \"4242\""), "repository_id is not a positive number"));
        CHECK(refused(changed("\"repository_id\": 4242", "\"repository_id\": 42.5"), "repository_id is not a positive number"));
        CHECK(refused(changed(".github/workflows/release.yml", "release.yml"), "workflow is not"));
        CHECK(refused(changed(".github/workflows/release.yml", ".github/workflows/sub/release.yml"), "workflow is not"));
        CHECK(trusted::parse_list(changed(".github/workflows/release.yml", ".github/workflows/release.yaml")).list);
        CHECK(refused(changed("\"workshop\": \"1234567890\"", "\"workshop\": \"0123\""), "workshop is not"));
        CHECK(refused(changed("\"workshop\": \"987654321\"", "\"workshop\": 987654321"), "workshop is not a string"));
        CHECK(refused(changed("\"version\": \"1.1.0\"", "\"version\": \"1.1\""), "is not a SemVer version"));
        // SemVer exactly as update.py's pattern takes it, stricter than Version::parse.
        for (const char* bad : {" 1.1.0", "1.1.0 ", "1.1.0+", "1.1.0-01", "1.1.0-a..b", "1.1.0-\xC3\xA9", "1.1.0+a+b", "01.1.0",
                                "1.1.0-", "1.1.0.0", "v1.1.0"}) {
            CHECK(refused(changed("\"version\": \"1.1.0\"", std::string("\"version\": \"") + bad + "\""), "is not a SemVer version"));
        }
        for (const char* good : {"1.1.0-rc.1", "1.1.0-0a.1", "1.1.0+build.007", "1.1.0-rc.1+b", "4294967296.0.0", "1.1.0-x-y"}) {
            CHECK(trusted::parse_list(changed("\"version\": \"1.1.0\"", std::string("\"version\": \"") + good + "\"")).list);
        }
        CHECK(refused(changed(kNewHash, std::string(kNewHash).substr(0, 63)), "hash is not 64 lower-case hex digits"));
        CHECK(refused(changed(kNewHash, std::string(64, 'A')), "hash is not 64 lower-case hex digits"));
        CHECK(refused(changed(std::string(40, 'b'), std::string(39, 'b')), "commit is not 40"));
        CHECK(refused(changed("/releases/download/v1.1.0/demo-windows-x64.zip", "/archive/v1.1.0.zip"), "url is not a GitHub release asset"));
        CHECK(refused(changed("demo-windows-x64.zip\",\n            \"sha256\": \"3efc", "demo-windows-x64.tar\",\n            \"sha256\": \"3efc"),
                      "url is not a GitHub release asset"));
        CHECK(refused(changed("\"3efc149a6d3c107f7fc7006c21408acbcf7389a3fb97741f6eba45ced84ae2ba\"", "\"3efc\""), "sha256 is not 64"));
        CHECK(refused(changed("\"listed\": \"2026-12-02\"", "\"listed\": \"2026-02-30\""), "listed is not a date"));
        CHECK(refused(changed("\"listed\": \"2026-12-02\"", "\"listed\": \"2026-12-2\""), "listed is not a date"));
        CHECK(trusted::parse_list(changed("\"listed\": \"2026-12-02\"", "\"listed\": \"2028-02-29\"")).list);
        CHECK(refused(changed("\"basis\": \"reviewed\"", "\"basis\": \"audited\""), "basis is not one of"));
        CHECK(refused(changed("\"kind\": \"crash\"", "\"kind\": \"malware\""), "kind is not one of"));
        CHECK(refused(changed("\"date\": \"2026-12-01\",\n            \"kind\"", "\"date\": \"2026-11-19\",\n            \"kind\""),
                      "date is before listed"));
        CHECK(refused(changed("Crashes on load with another plugin.", ""), "reason is not one line"));
        CHECK(refused(changed("Crashes on load with another plugin.", " Crashes."), "reason is not one line"));
        CHECK(refused(changed("Crashes on load with another plugin.", "Crashes.\\nOn load."), "reason is not one line"));
        CHECK(refused(changed("Crashes on load with another plugin.", std::string(501, 'x')), "reason is not one line"));
        CHECK(trusted::parse_list(changed("Crashes on load with another plugin.", std::string(500, 'x'))).list);
        // 500 characters of two bytes each: characters count, not bytes.
        std::string polish;
        for (int i = 0; i < 500; ++i) polish += "\xC5\x82";
        CHECK(trusted::parse_list(changed("Crashes on load with another plugin.", polish)).list);
        // As update.py's valid_reason: DEL is allowed, what str.strip() removes is not at either end.
        CHECK(trusted::parse_list(changed("Crashes on load with another plugin.", "a\\u007fb")).list);
        for (const char* end : {"\\u00a0", "\\u0085", "\\u2028", "\\u3000", "\\u2009"}) {
            CHECK(refused(changed("Crashes on load with another plugin.", std::string("Crashes.") + end), "reason is not one line"));
            CHECK(refused(changed("Crashes on load with another plugin.", std::string(end) + "Crashes."), "reason is not one line"));
        }
        CHECK(trusted::parse_list(changed("Crashes on load with another plugin.", "Crashes\\u00a0on load.")).list);
        CHECK(refused(changed("\"withdrawn\": {", "\"withdrawn\": 1, \"x\": {"), "withdrawn: not an object"));
        CHECK(refused("{\"schema\": 1, \"plugins\": [{\"game\": \"eu4\", \"id\": \"a\", \"repository\": "
                      "\"https://github.com/o/a\", \"repository_id\": 1, \"workflow\": \".github/workflows/r.yml\", "
                      "\"versions\": []}], \"blocked\": []}",
                      "versions is not a list with at least one version"));
        CHECK(refused(changed("\"reason\": \"Sends Steam", "\"reasons\": \"Sends Steam"), "reason is missing"));
        CHECK(refused(changed("\"date\": \"2026-12-01\",\n      \"reason\"", "\"date\": \"1 Dec 2026\",\n      \"reason\""),
                      "date is not a date"));
    });

    run("what makes a lookup ambiguous: a plugin, a version or a hash twice", [] {
        CHECK(refused(changed(kOldHash, kNewHash), "its hash is there twice"));
        CHECK(refused(changed(kBlockedHash, kNewHash), "its hash is there twice"));
        CHECK(refused(changed("\"version\": \"1.0.0\"", "\"version\": \"1.1.0\""), "version 1.1.0 is there twice"));
        std::string twice = fixture();
        const size_t start = twice.find("    {\n      \"game\": \"eu4\",\n      \"id\": \"demo\"");
        const size_t end = twice.find("\n  ],\n  \"blocked\"");
        std::string copy = twice.substr(start, end - start);
        copy.replace(copy.find(kNewHash), 64, kOtherHash);
        copy.replace(copy.find(kOldHash), 64, std::string(64, 'e'));
        twice.insert(end, ",\n" + copy);
        CHECK(refused(twice, "plugin eu4/demo is there twice"));
    });

    run("another game's entries validate and are passed by", [] {
        std::string text = changed("\"game\": \"eu4\",\n      \"id\": \"demo\"", "\"game\": \"ck3\",\n      \"id\": \"demo\"");
        text.replace(text.find("\"game\": \"eu4\",\n      \"id\": \"free-ducats\""), 13, "\"game\": \"hoi4\"");
        const trusted::ParseResult r = trusted::parse_list(text);
        CHECK(r.list);
        if (!r.list) return;
        CHECK(!r.list->listed(kNewHash) && !r.list->withdrawn(kOldHash) && r.list->blocked_hash(kBlockedHash) == nullptr);
        CHECK(trusted::source_of(kNewHash, "", *r.list).level == trusted::Level::None);
    });

    run("source levels (#643 and its amendment): verified, declared, none; standard plugins", [] {
        const trusted::List list = *trusted::parse_list(fixture()).list;
        // Verified: the list's repository and commit, whatever plugin.toml says.
        trusted::Source s = trusted::source_of(kNewHash, "https://example.org/someone-else", list);
        CHECK(s.level == trusted::Level::Verified && s.repository == "https://github.com/happy-dwarf-team/demo");
        CHECK(s.commit == std::string(40, 'b') && s.basis == trusted::Basis::Reviewed && !s.standard);
        // A withdrawn version keeps its verified source; the warning is separate.
        s = trusted::source_of(kOldHash, "", list);
        CHECK(s.level == trusted::Level::Verified && s.commit == std::string(40, 'a') && s.basis == trusted::Basis::Baseline);
        // Declared: an https:// repository of any host, shown as the author named it.
        s = trusted::source_of(kOtherHash, "https://codeberg.org/someone/plugin", list);
        CHECK(s.level == trusted::Level::Declared && s.repository == "https://codeberg.org/someone/plugin" && s.commit.empty() && !s.basis);
        CHECK(trusted::source_of(kOtherHash, "HTTPS://github.com/o/p", list).level == trusted::Level::Declared);
        // None: no repository, or one that is not https://.
        CHECK(trusted::source_of(kOtherHash, "", list).level == trusted::Level::None);
        s = trusted::source_of(kOtherHash, "http://example.org/plugin", list);
        CHECK(s.level == trusted::Level::None && s.repository.empty());
        CHECK(trusted::source_of(kOtherHash, "https://", list).level == trusted::Level::None);
        // A folder that could not be hashed is never on the list.
        CHECK(trusted::source_of("", "https://github.com/o/p", list).level == trusted::Level::Declared);
        // A blocked hash has no source of its own.
        CHECK(trusted::source_of(kBlockedHash, "", list).level == trusted::Level::None);
        // A version newer than the copy shows declared until a fresher copy lists it.
        CHECK(trusted::source_of(kOtherHash, "https://github.com/happy-dwarf-team/demo", list).level == trusted::Level::Declared);
        // Standard plugins: part of Anvil, their level computed all the same.
        s = trusted::source_of(kOtherHash, "https://github.com/happy-dwarf-team/anvil", list, true);
        CHECK(s.standard && s.level == trusted::Level::Declared);
        CHECK(trusted::is_standard_plugin("anvil-game") && trusted::is_standard_plugin("anvil-overlay"));
        CHECK(trusted::is_standard_plugin("anvil-model-reload") && !trusted::is_standard_plugin("bellows"));
        CHECK(!trusted::is_standard_plugin(""));
        CHECK(std::string(trusted::level_name(trusted::Level::Verified)) == "verified" &&
              std::string(trusted::level_name(trusted::Level::Declared)) == "declared" &&
              std::string(trusted::level_name(trusted::Level::None)) == "none");
    });

    run("withdrawn and blocked lookups (#644)", [] {
        const trusted::List list = *trusted::parse_list(fixture()).list;
        CHECK(list.withdrawn(kNewHash) == nullptr && list.blocked_hash(kNewHash) == nullptr);
        const trusted::Withdrawal* w = list.withdrawn(kOldHash);
        CHECK(w != nullptr && w->kind == trusted::WithdrawalKind::Crash && w->date == "2026-12-01");
        CHECK(list.blocked_hash(kOldHash) == nullptr && list.withdrawn(kBlockedHash) == nullptr);
        const trusted::BlockedHash* b = list.blocked_hash(kBlockedHash);
        CHECK(b != nullptr && b->id == "free-ducats" && b->reason == "Sends Steam session files to a remote server.");
        CHECK(list.withdrawn(kOtherHash) == nullptr && list.blocked_hash(kOtherHash) == nullptr);
        CHECK(list.withdrawn("") == nullptr && list.blocked_hash("") == nullptr && !list.listed(""));
        // facts_of: copies of all three answers.
        trusted::HashFacts f = trusted::facts_of(kOldHash, "", list);
        CHECK(f.source.level == trusted::Level::Verified && f.withdrawn && f.withdrawn->reason == w->reason && !f.blocked);
        f = trusted::facts_of(kBlockedHash, "https://example.org/x", list);
        CHECK(f.source.level == trusted::Level::Declared && !f.withdrawn && f.blocked && f.blocked->date == "2026-12-01");
        f = trusted::facts_of(kNewHash, "", list);
        CHECK(!f.withdrawn && !f.blocked);
        for (const auto kind : {trusted::WithdrawalKind::Security, trusted::WithdrawalKind::Crash, trusted::WithdrawalKind::Gameplay,
                                trusted::WithdrawalKind::Other}) {
            const std::string name = trusted::kind_name(kind);
            CHECK(trusted::parse_list(changed("\"kind\": \"crash\"", "\"kind\": \"" + name + "\""))
                      .list->withdrawn(kOldHash)->kind == kind);
        }
    });

    run("harmful and cleared marks (ADR 0016 A1, A5)", [] {
        const std::string crash = "\"kind\": \"crash\"";
        const std::string withdrawal_reason = "\"reason\": \"Crashes on load with another plugin.\"";
        const std::string block_reason = "\"reason\": \"Sends Steam session files to a remote server.\"";
        const std::string cleared = ", \"cleared\": {\"date\": \"2026-12-04\", \"reason\": \"The report was wrong.\"}";

        // A block holds its hash; a crash withdrawal does not; a security one marked harmful does.
        trusted::List list = *trusted::parse_list(fixture()).list;
        std::optional<trusted::HarmfulMark> mark = list.harmful(kBlockedHash);
        CHECK(mark && mark->why == trusted::HarmfulMark::Why::Blocked && mark->id == "free-ducats" && mark->version.empty());
        CHECK(mark && mark->date == "2026-12-01" && mark->reason == "Sends Steam session files to a remote server.");
        CHECK(!list.harmful(kOldHash) && !list.harmful(kNewHash) && !list.harmful("") && !list.withdrawn(kOldHash)->harmful);
        list = *trusted::parse_list(changed(crash, "\"kind\": \"security\", \"harmful\": true")).list;
        mark = list.harmful(kOldHash);
        CHECK(mark && mark->why == trusted::HarmfulMark::Why::Withdrawn && mark->id == "demo" && mark->version == "1.0.0");
        CHECK(mark && mark->reason == "Crashes on load with another plugin." && list.withdrawn(kOldHash)->harmful);
        CHECK(!trusted::parse_list(changed(crash, "\"kind\": \"security\", \"harmful\": false")).list->harmful(kOldHash));
        CHECK(std::string(trusted::why_name(trusted::HarmfulMark::Why::Blocked)) == "blocked" &&
              std::string(trusted::why_name(trusted::HarmfulMark::Why::Withdrawn)) == "withdrawn");
        CHECK(refused(changed(crash, "\"kind\": \"crash\", \"harmful\": true"), "harmful goes only with kind security"));
        CHECK(refused(changed(crash, "\"kind\": \"security\", \"harmful\": 1"), "harmful is not true or false"));

        // A cleared withdrawal: no withdrawal, no hold, the version still listed; facts_of says it was taken back.
        list = *trusted::parse_list(changed(withdrawal_reason, withdrawal_reason + cleared)).list;
        CHECK(list.withdrawn(kOldHash) == nullptr && list.listed(kOldHash) && !list.harmful(kOldHash));
        std::optional<trusted::Cleared> c = list.cleared(kOldHash);
        CHECK(c && c->date == "2026-12-04" && c->reason == "The report was wrong.");
        const trusted::ListedVersion& old = *list.listed(kOldHash)->version;
        CHECK(!old.withdrawn && old.cleared_withdrawal && old.cleared_withdrawal->kind == trusted::WithdrawalKind::Crash);
        trusted::HashFacts f = trusted::facts_of(kOldHash, "", list);
        CHECK(!f.withdrawn && f.cleared && f.cleared->reason == "The report was wrong.");
        CHECK(!list.cleared(kNewHash) && !list.cleared(kBlockedHash) && !list.cleared(""));
        list = *trusted::parse_list(changed(crash, "\"kind\": \"security\", \"harmful\": true" + cleared)).list;
        CHECK(!list.harmful(kOldHash) && list.cleared(kOldHash));

        // A cleared block: not blocked, not held, and its hash stays unlisted.
        list = *trusted::parse_list(changed(block_reason, block_reason + cleared)).list;
        CHECK(list.blocked_hash(kBlockedHash) == nullptr && !list.harmful(kBlockedHash) && !list.listed(kBlockedHash));
        CHECK(list.blocked.empty() && list.cleared_blocks.size() == 1 && list.cleared(kBlockedHash));
        f = trusted::facts_of(kBlockedHash, "", list);
        CHECK(!f.blocked && f.cleared && f.source.level == trusted::Level::None);
        // Its hash still counts for uniqueness.
        CHECK(refused(changed(block_reason, block_reason + cleared).replace(
                          changed(block_reason, block_reason + cleared).find(kBlockedHash), 64, kNewHash),
                      "its hash is there twice"));

        // `cleared` as update.py writes it.
        CHECK(refused(changed(block_reason, block_reason + ", \"cleared\": {\"date\": \"2026-11-30\", \"reason\": \"x\"}"),
                      "date is before the mark's"));
        CHECK(refused(changed(withdrawal_reason, withdrawal_reason + ", \"cleared\": {\"date\": \"2026-12-04\"}"),
                      "reason is missing"));
        CHECK(refused(changed(withdrawal_reason, withdrawal_reason + ", \"cleared\": \"2026-12-04\""), "cleared: not an object"));
        CHECK(refused(changed(block_reason, block_reason + ", \"cleared\": {\"date\": \"2026-12-04\", \"reason\": \"\"}"),
                      "reason is not one line"));
    });

    run("the built-in copy: this build's catalog/trusted.json, or an empty list until it exists", [] {
        const fs::path file = fs::path(ANVIL_SOURCE_DIR) / "catalog" / "trusted.json";
        const trusted::ParseResult r = trusted::parse_list(trusted::built_in_json());
        CHECK(r.list && r.error.empty());  // a release never carries a list it cannot read
        CHECK(trusted::built_in_is_placeholder() == !fs::exists(file));
        if (fs::exists(file)) {
            CHECK(trusted::built_in_json() == read(file));
        } else {
            CHECK(r.list && r.list->plugins.empty() && r.list->blocked.empty());
        }
        const trusted::Copies copies;
        CHECK(copies.freshest() && copies.freshest_kind() == trusted::Copies::Kind::BuiltIn && !copies.approving());
        CHECK(trusted::run_copies().freshest() && &trusted::run_copies() == &trusted::run_copies());
    });

    run("the copies of a run: the freshest one shows and warns, only an opt-in fetch approves", [] {
        trusted::Copies copies(trusted::List{});
        CHECK(!copies.freshest()->listed(kNewHash) && !copies.approving());

        // Refused fetches keep the copy in hand.
        trusted::ParseResult r = copies.offer_fetched("{\"schema\": 1", trusted::Copies::Consent::OptIn);
        CHECK(!r.list && !r.error.empty() && copies.freshest_kind() == trusted::Copies::Kind::BuiltIn && !copies.approving());
        r = copies.offer_fetched(changed("\"schema\": 1,", "\"schema\": 2,"), trusted::Copies::Consent::OptIn);
        CHECK(r.newer_schema && copies.newer_schema_seen() && copies.freshest_kind() == trusted::Copies::Kind::BuiltIn);

        // The release check's fetch shows and warns, and never approves.
        r = copies.offer_fetched(fixture(), trusted::Copies::Consent::ReleaseCheck);
        CHECK(r.list && copies.freshest_kind() == trusted::Copies::Kind::Fetched && copies.freshest()->listed(kNewHash));
        CHECK(!copies.approving());

        // The opt-in's fetch approves too.
        const std::shared_ptr<const trusted::List> before = copies.freshest();
        r = copies.offer_fetched(fixture(), trusted::Copies::Consent::OptIn);
        CHECK(copies.approving() && copies.approving()->listed(kNewHash) && copies.freshest() == copies.approving());
        CHECK(before->listed(kNewHash));  // a copy handed out stays valid

        // A later fetch that fails replaces nothing; a later release-check one is the freshest, and the
        // opt-in's stays the one that approves.
        copies.offer_fetched("not json", trusted::Copies::Consent::ReleaseCheck);
        CHECK(copies.freshest() == copies.approving());
        const std::string later = changed("\"blocked\": [", "\"blocked\": [\n    {\"game\": \"eu4\", \"id\": \"x\", \"hash\": \"" +
                                                                 kOtherHash + "\", \"date\": \"2026-12-03\", \"reason\": \"r\"},");
        CHECK(copies.offer_fetched(later, trusted::Copies::Consent::ReleaseCheck).list);
        CHECK(copies.freshest()->blocked_hash(kOtherHash) != nullptr && copies.approving()->blocked_hash(kOtherHash) == nullptr);

        // Readers on other threads while a fetch lands.
        std::atomic<int> missed = 0;
        std::vector<std::thread> readers;
        for (int i = 0; i < 4; ++i) {
            readers.emplace_back([&] {
                for (int j = 0; j < 200; ++j) {
                    if (!copies.freshest()->listed(kNewHash)) ++missed;
                }
            });
        }
        for (int j = 0; j < 20; ++j) copies.offer_fetched(fixture(), trusted::Copies::Consent::OptIn);
        for (std::thread& t : readers) t.join();
        CHECK(missed == 0);
    });

    run("trust.toml: by = \"list\" is read and written back; the player's approvals have none", [] {
        const std::string hash(64, 'a');
        const std::string entry = "[[plugin]]\nid = \"p\"\nversion = \"1.0.0\"\nmod = \"mod/p.mod\"\nmod_name = \"P\"\n"
                                  "workshop_id = \"\"\nhash = \"" + hash + "\"\napproved = 2026-12-02T10:00:00Z\n";
        TrustFile file = parse_trust_text(entry);
        CHECK(file.error.empty() && file.entries.size() == 1 && file.entries[0].by.empty());
        file = parse_trust_text(entry + "by = \"list\"\n");
        CHECK(file.error.empty() && file.entries.size() == 1 && file.entries[0].by == "list");
        CHECK(parse_trust_text(trust_text(file.entries)).entries[0].by == "list");
        CHECK(trust_text(parse_trust_text(entry).entries).find("\nby =") == std::string::npos);
        file = parse_trust_text(entry + "by = \"player\"\n");
        CHECK(!file.error.empty() && file.error.find("by must be") != std::string::npos && file.entries.empty());
        CHECK(!parse_trust_text(entry + "by = true\n").error.empty());
    });

    run("trust.toml: format 1 or none is read; a later format says update Anvil, not damage", [] {
        const std::string hash(64, 'a');
        const std::string entry = "[[plugin]]\nid = \"p\"\nversion = \"1.0.0\"\nmod = \"mod/p.mod\"\nmod_name = \"P\"\n"
                                  "workshop_id = \"\"\nhash = \"" + hash + "\"\napproved = 2026-12-02T10:00:00Z\n";
        TrustFile file = parse_trust_text("format = 1\n\n" + entry);
        CHECK(file.error.empty() && file.entries.size() == 1);
        // Format 1 is written without the key, as before, so an older Anvil reads it.
        CHECK(trust_text(file.entries).find("format") == std::string::npos);
        // A later format with a key this Anvil does not know: the format is the error.
        file = parse_trust_text("format = 2\nmirror = \"x\"\n\n" + entry + "signed = true\n");
        CHECK(file.error == "format 2 is newer than this Anvil reads (1): update Anvil" && file.line == 1 &&
              file.entries.empty());
        CHECK(parse_trust_text("format = 0\n").error == "format must be a positive whole number");
        CHECK(parse_trust_text("format = \"1\"\n").error == "format must be a positive whole number");
        // Without a format, an unknown key is still the error it was.
        CHECK(parse_trust_text("mirror = \"x\"\n").error == "unknown key 'mirror'");
        // write_trust does not replace a file of a later format.
        const fs::path dir = fs::temp_directory_path() / ("anvil_trust_format_" + std::to_string(GetCurrentProcessId()));
        fs::create_directories(dir);
        const std::string later = "format = 2\n";
        std::ofstream(dir / "trust.toml", std::ios::binary) << later;
        std::string error;
        CHECK(!write_trust(dir / "trust.toml", parse_trust_text(entry).entries, error) &&
              error.find("update Anvil") != std::string::npos);
        std::ifstream in(dir / "trust.toml", std::ios::binary);
        CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == later);
        in.close();
        fs::remove_all(dir);
    });

    run("trust.toml: [[held]] is read, written back, and kept by write_trust (ADR 0016 A2)", [] {
        const std::string hash(64, 'a');
        const std::string other(64, 'b');
        const std::string entry = "[[plugin]]\nid = \"p\"\nversion = \"1.0.0\"\nmod = \"mod/p.mod\"\nmod_name = \"P\"\n"
                                  "workshop_id = \"\"\nhash = \"" + hash + "\"\napproved = 2026-12-02T10:00:00Z\n";
        const std::string held = "[[held]]\nid = \"free-ducats\"\nhash = \"" + other +
                                 "\"\nsince = 2026-12-07T18:05:11Z\nwhy = \"blocked\"\n";
        TrustFile file = parse_trust_text(entry + "\n" + held);
        CHECK(file.error.empty() && file.entries.size() == 1 && file.holds.size() == 1);
        const Hold* h = file.hold(other);
        CHECK(h != nullptr && h->id == "free-ducats" && h->since == "2026-12-07T18:05:11Z" && h->why == "blocked");
        CHECK(h != nullptr && h->holds() && h->overruled.empty() && h->line == 10);
        CHECK(file.hold(hash) == nullptr && file.hold("") == nullptr && file.holds_id("free-ducats") && !file.holds_id("p"));
        file = parse_trust_text(held + "overruled = 2026-12-08T09:12:40Z\n");
        CHECK(file.error.empty() && file.holds.size() == 1 && file.holds[0].overruled == "2026-12-08T09:12:40Z" &&
              !file.holds[0].holds());

        // Written after the approvals, by id and hash; `overruled` only when set; no holds, no [[held]].
        const std::string text = trust_text(parse_trust_text(entry).entries,
                                            {file.holds[0], Hold{"a-first", hash, "2026-12-09T00:00:00Z", "withdrawn", ""}});
        const TrustFile back = parse_trust_text(text);
        CHECK(back.error.empty() && back.entries.size() == 1 && back.holds.size() == 2);
        CHECK(back.holds.size() == 2 && back.holds[0].id == "a-first" && back.holds[0].why == "withdrawn" &&
              back.holds[0].overruled.empty() && back.holds[1].overruled == "2026-12-08T09:12:40Z");
        CHECK(text.find("[[plugin]]") < text.find("[[held]]") && text.find("\noverruled = 2026-12-08T09:12:40Z\n") != std::string::npos);
        CHECK(trust_text(parse_trust_text(entry).entries).find("held") == std::string::npos);

        // The schema; a file that does not parse approves nothing and holds nothing.
        const auto changed = [&](const std::string& from, const std::string& to) {
            std::string t = entry + "\n" + held;
            t.replace(t.find(from), from.size(), to);
            return parse_trust_text(t);
        };
        const std::vector<std::pair<TrustFile, std::string>> cases = {
            {changed("why = \"blocked\"", "why = \"crash\""), "why must be \"blocked\" or \"withdrawn\""},
            {changed("since = 2026-12-07T18:05:11Z", "since = 2026-12-07T18:05:11"), "since must be in UTC (ending in Z)"},
            {changed("since = 2026-12-07T18:05:11Z", "since = \"2026-12-07\""), "since must be a date-time"},
            {changed("since = 2026-12-07T18:05:11Z\n", ""), "missing key 'since'"},
            {changed("why = \"blocked\"", "why = \"blocked\"\nby = \"list\""), "unknown key 'by'"},
            {changed(other, "B" + other.substr(1)), "held hash of 'free-ducats' is not 64 lower-case hex digits"},
            {changed("id = \"free-ducats\"", "id = \"Free Ducats\""), "held id 'Free Ducats' is not a plugin id"},
            {changed("why = \"blocked\"", "why = \"blocked\"\noverruled = \"yes\""), "overruled must be a date-time"},
            {parse_trust_text(entry + "\n" + held + "\n" + held), "the hash of 'free-ducats' is held twice"},
            {parse_trust_text("held = 1\n"), "held must be an array of [[held]] tables"},
        };
        for (const auto& [parsed, message] : cases) {
            CHECK(parsed.error == message && parsed.entries.empty() && parsed.holds.empty());
            if (parsed.error != message) std::printf("  got: %s\n", parsed.error.c_str());
        }

        // write_trust keeps the holds, write_holds keeps the approvals; neither writes over a file that does not parse.
        const fs::path dir = fs::temp_directory_path() / ("anvil_trust_held_" + std::to_string(GetCurrentProcessId()));
        fs::create_directories(dir);
        const fs::path f = dir / "trust.toml";
        std::string error;
        CHECK(write_holds(f, parse_trust_text(held).holds, error));
        CHECK(write_trust(f, parse_trust_text(entry).entries, error));
        TrustFile both = read_trust(f);
        CHECK(both.error.empty() && both.entries.size() == 1 && both.holds.size() == 1 && both.holds[0].id == "free-ducats");
        CHECK(write_holds(f, {}, error));
        both = read_trust(f);
        CHECK(both.error.empty() && both.entries.size() == 1 && both.holds.empty());
        CHECK(!write_holds(f, {Hold{"x", hash, "2026-12-07", "blocked", ""}}, error) &&
              error == "the hold of 'x' has a date that is not a UTC date-time");
        std::ofstream(f, std::ios::binary | std::ios::trunc) << "broken = [";
        CHECK(!write_holds(f, parse_trust_text(held).holds, error) && error.find("fix or remove it first") != std::string::npos);
        fs::remove_all(dir);
    });

    run("anvil.toml: trusted_list, off unless true", [] {
        const fs::path dir = fs::temp_directory_path() / ("anvil_trusted_list_tests_" + std::to_string(GetCurrentProcessId()));
        const fs::path file = dir / "anvil.toml";
        write(file, "enabled = true\n");
        CHECK(!read_anvil_settings(file).trusted_list);
        write(file, "trusted_list = true\n");
        AnvilSettings s = read_anvil_settings(file);
        CHECK(s.trusted_list && s.error.empty());
        write(file, "trusted_list = false\n");
        CHECK(!read_anvil_settings(file).trusted_list);
        // The loader reads this file too: a wrong type turns nothing off.
        write(file, "trusted_list = \"yes\"\ndisabled_plugins = [\"a\"]\n");
        s = read_anvil_settings(file);
        CHECK(!s.trusted_list && s.error.empty() && s.disabled_plugins.size() == 1);
        std::error_code ec;
        fs::remove_all(dir, ec);
    });

    run("anvil check <plugin-dir>: a note when plugin.toml declares no source (#643)", [] {
        const fs::path dir = fs::temp_directory_path() / ("anvil_trusted_note_tests_" + std::to_string(GetCurrentProcessId()));
        const auto check = [&](const std::string& extra) {
            write(dir / "plugin.toml", plugin_toml("p", extra));
            write(dir / "p.dll", "MZ");
            cli::CheckOptions options;
            options.plugin_dir = dir;
            return cli::check_plugin(options);
        };
        cli::CheckReport r = check("");
        CHECK(r.exit_code == cli::kExitOk && r.problems.empty() && r.notes.size() == 1);
        CHECK(r.notes[0].message.find("names no repository") != std::string::npos &&
              r.notes[0].message.find("\"No source code\"") != std::string::npos);
        CHECK(r.notes[0].file.ends_with("plugin.toml") && r.notes[0].line == 0);
        const std::string text = cli::format_report(r, cli::Format::Text);
        CHECK(text.find("plugin.toml: note: plugin.toml names no repository") != std::string::npos && text.find(": OK") != std::string::npos);
        CHECK(cli::format_report(r, cli::Format::Github).find("::notice file=") != std::string::npos);
        const std::string json = cli::format_report(r, cli::Format::Json);
        CHECK(json.find("\"notes\": [\n    {\"file\": ") != std::string::npos && json.find("\"result\": \"ok\"") != std::string::npos);

        r = check("repository = \"http://example.org/p\"\n");
        CHECK(r.exit_code == cli::kExitOk && r.notes.size() == 1 && r.notes[0].message.find("not an https:// address") != std::string::npos);
        r = check("repository = \"https://example.org/p\"\n");
        CHECK(r.exit_code == cli::kExitOk && r.notes.empty());
        CHECK(cli::format_report(r, cli::Format::Json).find("\"notes\"") == std::string::npos);
        std::error_code ec;
        fs::remove_all(dir, ec);
    });

    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
