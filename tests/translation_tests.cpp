// Plugin translations (design §5.4, ADR 0010): translations/<code>.toml, the
// texts a plugin has, the checks of anvil check and anvil.control's lookups.
#include "core/control.hpp"
#include "core/plugin_translation.hpp"
#include "core/settings.hpp"
#include "i18n/catalog_file.hpp"
#include "test_support.hpp"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using namespace anvil;
namespace fs = std::filesystem;

fs::path scratch(const char* name) {
    const auto dir = fs::temp_directory_path() / ("anvil_translation_tests_" + std::to_string(GetCurrentProcessId())) / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "translations");
    return dir;
}

void write(const fs::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary);
    out << text;
}

constexpr const char* kSettings = R"toml([setting.mode]
type = "enum"
values = [{ name = "off", label = "Off" }, { name = "on", label = "On" }]
default = "off"
label = "Mode"
description = "What the plugin does."
group = "General"

[setting.other]
type = "bool"
default = true
label = "Other"
group = "General"
)toml";

SettingsFile settings() { return *parse_settings_text(kSettings).file; }

size_t count(const std::vector<TranslationProblem>& problems, bool error) {
    size_t n = 0;
    for (const auto& p : problems) n += p.error == error ? 1 : 0;
    return n;
}

bool mentions(const std::vector<TranslationProblem>& problems, const std::string& file, const std::string& words) {
    for (const auto& p : problems) {
        if (p.file == file && p.message.find(words) != std::string::npos) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("translations: a file parses to its status and texts", "[translation_tests]") {
    const auto r = parse_plugin_translation(
        "\xEF\xBB\xBF# a comment\nstatus = \"checked\"\n[text]\n\"Mode\" = \"Modus\"\n\"Off\" = \"Aus\"\n");
    CHECK(r.translation.has_value());
    if (!r.translation) return;
    CHECK((r.translation->status == TranslationStatus::Checked && r.translation->text.size() == 2));
    CHECK((r.translation->translate("Mode") == "Modus" && r.translation->translate("On") == "On"));
    CHECK(r.translation->lines.at("Off") == 5);
    const auto draft = parse_plugin_translation("status = \"draft\"\n");
    CHECK((draft.translation && draft.translation->status == TranslationStatus::Draft && draft.translation->text.empty()));
}

TEST_CASE("translations: what does not parse", "[translation_tests]") {
    CHECK(parse_plugin_translation("[text]\n\"Mode\" = \"Modus\"\n").error.find("missing status") != std::string::npos);
    CHECK(parse_plugin_translation("status = \"done\"\n").line == 1);
    const auto unknown = parse_plugin_translation("status = \"draft\"\nlanguage = \"de\"\n");
    CHECK((unknown.error.find("unknown key 'language'") != std::string::npos && unknown.line == 2));
    CHECK(!parse_plugin_translation("status = \"draft\"\n[text]\n\"Mode\" = 1\n").translation);
    CHECK(parse_plugin_translation("status = \"draft\"\n[text]\n\"Mode\" = \"\"\n").error.find("empty") != std::string::npos);
    CHECK(!parse_plugin_translation("status = \"draft\"\n[text]\n\"Mode\" = \"a\\u0000b\"\n").translation);
    CHECK(!parse_plugin_translation("status = \"draft\"\ntext = \"x\"\n").translation);
    const auto broken = parse_plugin_translation("status = \"draft\"\n[text\n");
    CHECK((!broken.translation && broken.line == 2));
}

// Anvil's own translations (src/i18n/translations/<code>.toml) use the
// same format with a review status per entry (i18n/catalog_file.hpp).
TEST_CASE("translations: Anvil's own files, a status per entry", "[translation_tests]") {
    using namespace anvil::i18n;
    const auto r = parse_catalog_file(
        "\xEF\xBB\xBFstatus = \"checked\"\n[text]\n\"Off\" = \"Aus\"\n"
        "\"Mode\" = { text = \"Modus\", status = \"draft\" }\n\"Line\\nbreak\" = { text = \"Zeilen\\numbruch\" }\n");
    CHECK(r.file.has_value());
    if (!r.file) return;
    CHECK((r.file->status == Review::Checked && r.file->entries.size() == 3));
    if (r.file->entries.size() != 3) return;
    // Sorted by the English, the way the build's tables are.
    CHECK((r.file->entries[0].english == "Line\nbreak" && r.file->entries[0].translated == "Zeilen\numbruch"));
    CHECK(r.file->entries[0].status == Review::Checked);  // a table without status has the file's
    CHECK((r.file->entries[1].english == "Mode" && r.file->entries[1].status == Review::Draft && r.file->entries[1].line == 4));
    CHECK((r.file->entries[2].translated == "Aus" && r.file->entries[2].status == Review::Checked));
    // A plugin's translation file is one of these too.
    CHECK(parse_catalog_file("status = \"draft\"\n[text]\n\"Mode\" = \"Modus\"\n").file.has_value());
    CHECK(parse_catalog_file("status = \"draft\"\n").file->entries.empty());
}

TEST_CASE("translations: Anvil's own files, what does not parse", "[translation_tests]") {
    using namespace anvil::i18n;
    CHECK(parse_catalog_file("[text]\n\"Mode\" = \"Modus\"\n").error.find("missing status") != std::string::npos);
    CHECK(parse_catalog_file("status = \"done\"\n").line == 1);
    CHECK(parse_catalog_file("status = \"draft\"\nlanguage = \"de\"\n").error.find("unknown key 'language'") != std::string::npos);
    const auto bad_status = parse_catalog_file("status = \"draft\"\n[text]\n\"Mode\" = { text = \"Modus\", status = \"ok\" }\n");
    CHECK((!bad_status.file && bad_status.line == 3));
    CHECK(!parse_catalog_file("status = \"draft\"\n[text]\n\"Mode\" = { status = \"draft\" }\n").file);
    CHECK(!parse_catalog_file("status = \"draft\"\n[text]\n\"Mode\" = { text = \"M\", note = \"x\" }\n").file);
    CHECK(!parse_catalog_file("status = \"draft\"\n[text]\n\"Mode\" = 1\n").file);
    CHECK(parse_catalog_file("status = \"draft\"\n[text]\n\"Mode\" = \"\"\n").error.find("empty") != std::string::npos);
    CHECK(!parse_catalog_file("status = \"draft\"\n[text]\n\"Mode\" = \"a\\u0000b\"\n").file);
    CHECK(!parse_catalog_file("status = \"draft\"\n[text]\n\"Mode\" = \"a\"\n\"Mode\" = \"b\"\n").file);  // twice
}

TEST_CASE("translations: the build's table of Anvil's own file", "[translation_tests]") {
    using namespace anvil::i18n;
    const auto r = parse_catalog_file("status = \"draft\"\n[text]\n\"Say \\\"{0}\\\"\\n\" = \"\\u0001x\\\\y\"\n");
    CHECK(r.file.has_value());
    if (!r.file) return;
    const std::string source = catalog_source(*r.file, "kTest", "src/i18n/translations/xx.toml");
    CHECK(source.find("{\"Say \\\"{0}\\\"\\n\", \"\\001x\\\\y\"},") != std::string::npos);
    CHECK(source.find("extern const size_t kTestSize = 1;") != std::string::npos);
    const std::string empty = catalog_source(*parse_catalog_file("status = \"draft\"\n").file, "kTest", "x");
    CHECK((empty.find("{nullptr, nullptr}") != std::string::npos && empty.find("kTestSize = 0;") != std::string::npos));
}

TEST_CASE("translations: the texts of a plugin, each once", "[translation_tests]") {
    Manifest m;
    m.description = "A plugin.";
    const SettingsFile s = settings();
    const auto texts = plugin_texts(m, &s);
    const std::vector<std::string> expected = {"A plugin.", "Mode", "What the plugin does.", "General", "Off", "On", "Other"};
    CHECK(texts == expected);
    // A module's name, description and group, each once (ADR 0011, 0013).
    Module drill;
    drill.id = "drill";
    drill.name = "Drill";
    drill.description = "Drills armies.";
    drill.group = "General";
    Module look = drill;
    look.id = "look";
    look.name = "Look";
    look.description.clear();
    m.modules = {drill, look};
    const std::vector<std::string> with_modules = {"A plugin.", "Drill", "Drills armies.", "General", "Look",
                                                   "Mode", "What the plugin does.", "Off", "On", "Other"};
    CHECK(plugin_texts(m, &s) == with_modules);
    m.modules.clear();
    m.description.clear();
    CHECK(plugin_texts(m, nullptr).empty());
    // ADR 0015: a profile selector's Automatic and Custom are Anvil's to translate, its profiles' labels the plugin's.
    const auto profiled = parse_settings_text("[setting.profile]\ntype = \"profile\"\nlabel = \"Profile\"\n"
                                              "[profile.default]\nlabel = \"Default\"\n"
                                              "[profile.mt]\nlabel = \"M&T\"\nmatch = [{ workshop_id = \"1\" }]\n");
    CHECK((profiled.file && plugin_texts(m, &*profiled.file) == (std::vector<std::string>{"Profile", "Default", "M&T"})));
}

TEST_CASE("translations: loading by language code", "[translation_tests]") {
    const fs::path dir = scratch("load");
    write(dir / "translations" / "de.toml", "status = \"draft\"\n[text]\n\"Mode\" = \"Modus\"\n");
    write(dir / "translations" / "fr.toml", "status = \"draft\"\n[text\n");
    const auto de = load_plugin_translation(dir, "de");
    CHECK((de.translation && de.translation->translate("Mode") == "Modus"));
    const auto fr = load_plugin_translation(dir, "fr");
    CHECK((!fr.translation && !fr.error.empty()));
    const auto es = load_plugin_translation(dir, "es");  // no file
    CHECK((!es.translation && es.error.empty()));
    CHECK((!load_plugin_translation(dir, "en").translation && load_plugin_translation(dir, "en").error.empty()));
    CHECK(!load_plugin_translation(dir, "../x").translation);
}

TEST_CASE("translations: anvil check's errors and warnings", "[translation_tests]") {
    Manifest m;
    m.description = "A plugin.";
    const SettingsFile s = settings();
    const auto texts = plugin_texts(m, &s);

    const fs::path none = scratch("none");
    fs::remove_all(none / "translations");
    auto problems = check_plugin_translations(none, texts, false);
    CHECK((problems.size() == 1 && count(problems, false) == 1));
    CHECK((check_plugin_translations(none, texts, true).size() == 1 && count(check_plugin_translations(none, texts, true), true) == 1));
    CHECK(check_plugin_translations(none, {}, true).empty());

    const fs::path dir = scratch("check");
    std::string all = "status = \"draft\"\n[text]\n";
    for (const auto& t : texts) all += "\"" + t + "\" = \"x " + t + "\"\n";
    for (const auto& code : translation_codes()) write(dir / "translations" / (code + ".toml"), all);
    CHECK(check_plugin_translations(dir, texts, true).empty());

    write(dir / "translations" / "de.toml", all + "\"Old label\" = \"Alt\"\n");                 // stale
    write(dir / "translations" / "fr.toml", "status = \"draft\"\n[text]\n\"Mode\" = \"Mode\"\n");  // incomplete
    write(dir / "translations" / "pl.toml", "status = \"maybe\"\n");                            // broken
    write(dir / "translations" / "pt-BR.toml", all);                                            // unknown language
    write(dir / "translations" / "notes.txt", "");
    fs::remove(dir / "translations" / "ko.toml");                                                // missing
    problems = check_plugin_translations(dir, texts, false);
    CHECK(mentions(problems, "translations/de.toml", "\"Old label\" is not a text of this plugin"));
    CHECK(mentions(problems, "translations/fr.toml", "no translation of \"Off\""));
    CHECK(mentions(problems, "translations/pl.toml", "status must be"));
    CHECK(mentions(problems, "translations/pt-BR.toml", "not a language Anvil shows"));
    CHECK(mentions(problems, "translations/notes.txt", "not a language Anvil shows"));
    CHECK(mentions(problems, "translations/ko.toml", "missing"));
    // Errors: stale, broken, two unknown files; warnings: six texts of fr, ko.
    CHECK((count(problems, true) == 4 && count(problems, false) == 7));
    problems = check_plugin_translations(dir, texts, true);
    CHECK((count(problems, true) == 11 && count(problems, false) == 0));
}

TEST_CASE("translations: anvil.control's plugin_text and mod_plugin_text", "[translation_tests]") {
    ControlSources sources;
    PluginTranslation t;
    t.text = {{"Mode", "Modus"}, {"A plugin.", "Ein Plugin."}};
    sources.translations.emplace("hello", t);
    sources.mod_translations.emplace(0u, t);
    sources.language = "de";
    Control control(sources);
    const AnvilControlService& svc = *control.service();
    CHECK(svc.size >= offsetof(AnvilControlService, mod_plugin_text) + sizeof(void*));
    const char* english = "Mode";
    CHECK(std::string(svc.plugin_text("hello", english)) == "Modus");
    CHECK(svc.plugin_text("other", english) == english);
    CHECK(svc.plugin_text("hello", "Other") == std::string("Other"));
    CHECK((svc.plugin_text("hello", nullptr) == nullptr && svc.plugin_text(nullptr, english) == english));
    CHECK(std::string(svc.mod_plugin_text(0, "A plugin.")) == "Ein Plugin.");
    CHECK(svc.mod_plugin_text(1, english) == english);
    // The result lives as long as the service: the same pointer every time.
    CHECK(svc.plugin_text("hello", english) == svc.plugin_text("hello", "Mode"));
}

TEST_CASE("translations: plugin_text_in reads another language on its first call (F2)", "[translation_tests]") {
    const fs::path hello = scratch("in_hello"), in_mod = scratch("in_mod"), broken = scratch("in_broken");
    write(hello / "translations" / "de.toml", "status = \"draft\"\n[text]\n\"Mode\" = \"Modus\"\n");
    write(hello / "translations" / "pl.toml", "status = \"draft\"\n[text]\n\"Mode\" = \"Tryb\"\n");
    write(in_mod / "translations" / "pl.toml", "status = \"draft\"\n[text]\n\"A plugin.\" = \"Wtyczka.\"\n");
    write(broken / "translations" / "pl.toml", "status = \"maybe\"\n");
    // As the runtime fills them: the folders, and the player's language read at start.
    ControlSources sources;
    sources.language = "de";
    sources.translation_folders = {{"hello", hello}, {"broken", broken}};
    sources.mod_translation_folders.emplace(0u, TranslationFolder{"in-mod", in_mod});
    for (const TranslationFolder& f : sources.translation_folders) {
        if (auto t = read_plugin_translation(f, "de")) sources.translations.emplace(f.id, std::move(*t));
    }
    Control control(sources);
    const AnvilControlService& svc = *control.service();
    CHECK(svc.size >= offsetof(AnvilControlService, mod_plugin_text_in) + sizeof(void*));
    const char* english = "Mode";
    // The player's language, and null, are plugin_text's.
    CHECK(std::string(svc.plugin_text_in("hello", english, "de")) == "Modus");
    CHECK(svc.plugin_text_in("hello", english, nullptr) == svc.plugin_text("hello", english));
    // Another language: its files are read on the first call, and the words stay.
    const char* polish = svc.plugin_text_in("hello", english, "pl");
    CHECK(std::string(polish) == "Tryb");
    CHECK(svc.plugin_text_in("hello", "Mode", "pl") == polish);
    CHECK(std::string(svc.mod_plugin_text_in(0, "A plugin.", "pl")) == "Wtyczka.");
    CHECK(std::string(svc.mod_plugin_text_in(0, "A plugin.", nullptr)) == "A plugin.");  // it has no German file
    // English, a language without files, a code Anvil does not show, a file
    // that does not parse, an unknown plugin or mod plugin: the English words.
    CHECK(svc.plugin_text_in("hello", english, "en") == english);
    CHECK(svc.plugin_text_in("hello", english, "fr") == english);
    CHECK(svc.plugin_text_in("hello", english, "pt-BR") == english);
    CHECK(svc.plugin_text_in("broken", english, "pl") == english);
    CHECK(svc.plugin_text_in("other", english, "pl") == english);
    CHECK(svc.mod_plugin_text_in(1, english, "pl") == english);
    CHECK((svc.plugin_text_in("hello", nullptr, "pl") == nullptr && svc.plugin_text_in(nullptr, english, "pl") == english));

    // A core in English reads no translation at start, and still gives another.
    ControlSources in_english;
    in_english.translation_folders = {{"hello", hello}};
    Control english_core(in_english);
    const AnvilControlService& en = *english_core.service();
    CHECK(en.plugin_text("hello", english) == english);
    CHECK(std::string(en.plugin_text_in("hello", english, "pl")) == "Tryb");
}

