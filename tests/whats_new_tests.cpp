// "What's new" after an update (src/ui/whats_new.hpp, design §15): the notes
// file, the record of what the player was told and what changed since.
#include "ui/whats_new.hpp"

#include "test_support.hpp"

#include <string>
#include <vector>

using namespace anvil::ui;

namespace {

const char* kFile = R"({
  "schema": 1,
  "releases": [
    {"version": "1.31.0", "notes": ["Thirty-one."], "translations": {"pl": ["Trzydzieści jeden."]}},
    {"version": "1.30.0", "notes": ["Thirty, first.", "Thirty, second."]},
    {"version": "1.29.0", "notes": ["Twenty-nine."]},
    {"version": "not a version", "notes": ["Never."]},
    {"version": "1.28.0", "notes": []}
  ]
})";

std::vector<ReleaseNotes> releases(const char* language = "en") {
    std::string error;
    std::vector<ReleaseNotes> out = parse_whats_new(kFile, language, error);
    CHECK(error.empty());
    return out;
}

InstalledPlugin installed(const std::string& id, const std::string& version, std::vector<ReleaseNotes> notes = {}) {
    return {id, id + " name", version, std::move(notes)};
}

}  // namespace

TEST_CASE("whats-new.json: releases with a version and lines, the player's language when there", "[ui_model_tests]") {
    const std::vector<ReleaseNotes> en = releases();
    REQUIRE(en.size() == 3);
    CHECK(en[0].version == "1.31.0");
    CHECK(en[0].notes == std::vector<std::string>{"Thirty-one."});
    CHECK(en[1].notes.size() == 2);
    const std::vector<ReleaseNotes> pl = releases("pl");
    REQUIRE(pl.size() == 3);
    CHECK(pl[0].notes == std::vector<std::string>{"Trzydzieści jeden."});
    CHECK(pl[1].notes == en[1].notes);  // no translation: English
}

TEST_CASE("whats-new.json: what does not parse gives none and says why", "[ui_model_tests]") {
    std::string error;
    CHECK(parse_whats_new("{", "en", error).empty());
    CHECK_FALSE(error.empty());
    CHECK(parse_whats_new(R"({"schema": 2, "releases": []})", "en", error).empty());
    CHECK_FALSE(error.empty());
    CHECK(parse_whats_new(R"({"schema": 1})", "en", error).empty());
    CHECK_FALSE(error.empty());
}

TEST_CASE("whats-new.json: the pin's limits, 20 lines of 300 characters, one line each", "[ui_model_tests]") {
    std::string notes;
    for (int i = 0; i < 25; ++i) notes += std::string(i ? "," : "") + "\"line " + std::to_string(i) + "\"";
    const std::string long_line(310, 'x');
    const std::string polish_line = std::string(299, 'a') + "\xC5\x82";  // 300 characters, the last one of two bytes
    std::string error;
    const auto many = parse_whats_new(R"({"schema":1,"releases":[{"version":"1.0.0","notes":[)" + notes + "]}]}", "en", error);
    REQUIRE(many.size() == 1);
    CHECK(many[0].notes.size() == kMaxNotes);
    const auto cut = parse_whats_new(R"({"schema":1,"releases":[{"version":"1.0.0","notes":[")" + long_line + "\",\"" +
                                         polish_line + R"(","two\nlines","a\tb","c)" + "\xE2\x80\xA8" + R"(d","  "]}]})",
                                     "en", error);
    REQUIRE(cut.size() == 1);
    REQUIRE(cut[0].notes.size() == 5);
    CHECK(cut[0].notes[0] == std::string(299, 'x') + "\xE2\x80\xA6");
    CHECK(cut[0].notes[1] == polish_line);  // exactly at the limit: whole
    CHECK(cut[0].notes[2] == "two lines");
    CHECK(cut[0].notes[3] == "a b");  // a tab
    CHECK(cut[0].notes[4] == "c d");  // U+2028, the line separator
}

TEST_CASE("notes_between: the releases after the last one told, newest first", "[ui_model_tests]") {
    const std::vector<ReleaseNotes> r = releases();
    CHECK(notes_between(r, "1.29.0", "1.31.0") == std::vector<std::string>{"Thirty-one.", "Thirty, first.", "Thirty, second."});
    CHECK(notes_between(r, "1.30.0", "1.30.0").empty());
    CHECK(notes_between(r, "", "1.30.0") == std::vector<std::string>{"Thirty, first.", "Thirty, second."});
    CHECK(notes_between(r, "1.30.0", "1.29.0").empty());  // back to an earlier version
    CHECK(notes_between(r, "1.29.0", "1.32.0") == std::vector<std::string>{"Thirty-one.", "Thirty, first.", "Thirty, second."});
}

TEST_CASE("the record of what the player was told reads back", "[ui_model_tests]") {
    SeenVersions seen{"1.30.0", {{"bellows", "3.0.0"}, {"tongs", "0.9.0"}}};
    CHECK(parse_seen(seen_text(seen)) == seen);
    CHECK_FALSE(parse_seen("not json").has_value());
    CHECK_FALSE(parse_seen(R"({"schema": 2, "anvil": "1.0.0"})").has_value());
}

TEST_CASE("whats_new: Anvil and the plugins that changed since the record", "[ui_model_tests]") {
    const std::vector<ReleaseNotes> r = releases();
    const std::vector<ReleaseNotes> bellows_notes = {{"3.0.0", {"Faster months."}}};
    const SeenVersions seen{"1.29.0", {{"bellows", "2.2.0"}, {"tongs", "0.9.0"}}};
    const std::vector<InstalledPlugin> plugins = {installed("bellows", "3.0.0", bellows_notes), installed("tongs", "0.9.0"),
                                                  installed("fresh", "1.0.0")};
    const WhatsNew change = whats_new(seen, false, "1.31.0", r, plugins);
    CHECK(change.anvil_from == "1.29.0");
    CHECK(change.anvil_to == "1.31.0");
    CHECK(change.anvil_notes.size() == 3);
    REQUIRE(change.plugins.size() == 1);  // tongs did not change, fresh is new
    CHECK(change.plugins[0].from == "2.2.0");
    CHECK(change.plugins[0].to == "3.0.0");
    CHECK(change.plugins[0].notes == std::vector<std::string>{"Faster months."});

    // Told already: nothing.
    CHECK(whats_new(seen_now(seen, "1.31.0", plugins), false, "1.31.0", r, plugins).empty());
    // Only a plugin.
    const WhatsNew plugin_only = whats_new(SeenVersions{"1.31.0", seen.plugins}, false, "1.31.0", r, plugins);
    CHECK(plugin_only.anvil_to.empty());
    CHECK(plugin_only.plugins.size() == 1);
}

TEST_CASE("whats_new: going back to an older version is no news, and the record follows it", "[ui_model_tests]") {
    const std::vector<ReleaseNotes> r = releases();
    const SeenVersions seen{"1.31.0", {{"bellows", "3.0.0"}}};
    const std::vector<InstalledPlugin> plugins = {installed("bellows", "2.2.0")};
    CHECK(whats_new(seen, false, "1.30.0", r, plugins).empty());
    const SeenVersions after = seen_now(seen, "1.30.0", plugins);
    CHECK(after.anvil == "1.30.0");
    CHECK(after.plugins.at("bellows") == "2.2.0");
    // Forward again from there is news again.
    CHECK(whats_new(after, false, "1.31.0", r, plugins).anvil_to == "1.31.0");
    // A version that does not parse counts as changed.
    CHECK(whats_new(SeenVersions{"dev", {}}, false, "1.30.0", r, plugins).anvil_to == "1.30.0");
}

TEST_CASE("whats_new: without a record, an update from an unknown version, or a new install", "[ui_model_tests]") {
    const std::vector<ReleaseNotes> r = releases();
    const std::vector<InstalledPlugin> plugins = {installed("bellows", "3.0.0")};
    const WhatsNew update = whats_new(std::nullopt, true, "1.30.0", r, plugins);
    CHECK(update.anvil_from.empty());
    CHECK(update.anvil_to == "1.30.0");
    CHECK(update.anvil_notes == std::vector<std::string>{"Thirty, first.", "Thirty, second."});
    CHECK(update.plugins.empty());  // their earlier versions are not known
    CHECK(whats_new(std::nullopt, false, "1.30.0", r, plugins).empty());
}

TEST_CASE("seen_now: the running versions, and the plugins taken out kept", "[ui_model_tests]") {
    const SeenVersions before{"1.29.0", {{"bellows", "2.2.0"}, {"gone", "1.0.0"}}};
    const SeenVersions after = seen_now(before, "1.30.0", {installed("bellows", "3.0.0"), installed("new", "0.1.0")});
    CHECK(after.anvil == "1.30.0");
    CHECK(after.plugins == std::map<std::string, std::string, std::less<>>{{"bellows", "3.0.0"}, {"gone", "1.0.0"}, {"new", "0.1.0"}});
    CHECK(seen_now(std::nullopt, "1.30.0", {}).plugins.empty());
}

TEST_CASE("the start journal shows an earlier start with two starts in it", "[ui_model_tests]") {
    const char* header = "# Anvil's start journal (docs/design.md, section 10): the last starts, oldest first.\n";
    CHECK_FALSE(journal_has_earlier_start(""));
    CHECK_FALSE(journal_has_earlier_start(std::string(header) + "start 12-01DB stage menu end running safe none\n"));
    CHECK(journal_has_earlier_start(std::string(header) + "start 11-01DA stage in_game end clean safe none\r\n"
                                                          "start 12-01DB stage menu end running safe none\n"));
}

TEST_CASE("an update from an Anvil without a start journal is news, a new install is not", "[ui_model_tests]") {
    // The first start of 1.29.0: its own line in the journal, and no record of what the player was told.
    const char* journal = "# Anvil's start journal\nstart 12-01DB stage started end running safe none\n";
    // 1.28.0 ran before: it left last-start.txt and no journal.
    CHECK(has_earlier_start(journal, true));
    CHECK(has_earlier_start("", true));
    CHECK(whats_new(std::nullopt, has_earlier_start(journal, true), "1.29.0", releases(), {}).anvil_notes ==
          std::vector<std::string>{"Twenty-nine."});
    // Nothing ran before.
    CHECK_FALSE(has_earlier_start(journal, false));
    CHECK(whats_new(std::nullopt, has_earlier_start(journal, false), "1.29.0", releases(), {}).empty());
    // 1.29.0 ran before: the journal alone says so.
    CHECK(has_earlier_start(std::string(journal) + "start 13-01DC stage menu end running safe none\n", false));
}
