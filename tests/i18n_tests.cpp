// The player's language (issue #158): messages by code, their English words,
// the language chosen from EU4's settings (and with Mei from Steam or Windows),
// and the catalogs, built from src/i18n/translations/<code>.toml. Their
// translations must keep the placeholders and use only characters their fonts
// have: the Latin font's, or for Chinese, Japanese and Korean those of the
// language's font in src/i18n/fonts, read with ImGui's own stb_truetype. A
// text the overlay and the Manager mark (tr, trf, trn, N_) that a language
// lacks, and an entry no source uses, are listed, not failed: the player sees
// English until the translation follows. The texts of Anvil's own plugins
// (their translations/ and the panels' tables of words) are drawn with the same
// fonts and checked against them too.
#include "anvil-inspector/src/texts.hpp"
#include "anvil-log-throttle/src/texts.hpp"
#include "anvil-model-reload/src/texts.hpp"
#include "anvil-script-profiler/src/texts.hpp"
#include "core/plugin_translation.hpp"
#include "core/settings.hpp"
#include "i18n/catalog_file.hpp"
#include "i18n/cjk_font.hpp"
#include "i18n/message.hpp"
#include "i18n/translate.hpp"
#include "test_support.hpp"

#include <windows.h>

#pragma warning(push, 0)
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include <imstb_truetype.h>
#pragma warning(pop)

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace anvil::i18n;
namespace fs = std::filesystem;

// {0}..{9} in a text, in order of appearance, without repeats.
std::set<std::string> placeholders(std::string_view text) {
    std::set<std::string> out;
    for (size_t i = 0; i + 2 < text.size(); ++i) {
        if (text[i] == '{' && text[i + 1] >= '0' && text[i + 1] <= '9' && text[i + 2] == '}') out.insert(std::string(text.substr(i, 3)));
    }
    return out;
}

// A count's forms, split at '|'.
std::vector<std::string_view> split_forms(std::string_view text) {
    std::vector<std::string_view> out;
    for (size_t start = 0;;) {
        const size_t bar = text.find('|', start);
        out.push_back(text.substr(start, bar == std::string_view::npos ? std::string_view::npos : bar - start));
        if (bar == std::string_view::npos) return out;
        start = bar + 1;
    }
}

// The code points of a UTF-8 text; 0xFFFFFFFF for a broken sequence.
std::vector<uint32_t> code_points(std::string_view text) {
    std::vector<uint32_t> out;
    for (size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        const size_t n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
        if (n == 0 || i + n > text.size()) {
            out.push_back(0xFFFFFFFF);
            break;
        }
        uint32_t cp = n == 1 ? c : n == 2 ? c & 0x1F : n == 3 ? c & 0x0F : c & 0x07;
        for (size_t k = 1; k < n; ++k) cp = (cp << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
        out.push_back(cp);
        i += n;
    }
    return out;
}

// What both fonts draw: the Manager's ranges (tools/manager/app/main.cpp)
// within the overlay's (plugins/anvil-overlay/src/ui.cpp).
bool in_fonts(uint32_t cp) {
    return (cp >= 0x20 && cp <= 0x7E) || (cp >= 0xA0 && cp <= 0x17F) || cp == 0x2013 || cp == 0x2014 ||
           (cp >= 0x2018 && cp <= 0x201E) || cp == 0x2022 || cp == 0x2026;
}

// The C string literals right after tr(, trf(, trn( and N_( in a source file,
// adjacent literals joined, escapes resolved.
std::vector<std::string> marked_texts(const std::string& source) {
    std::vector<std::string> out;
    for (const std::string_view call : {"tr(", "trf(", "trn(", "N_("}) {
        for (size_t at = source.find(call); at != std::string::npos; at = source.find(call, at + 1)) {
            if (at > 0) {
                const char before = source[at - 1];
                if (std::isalnum(static_cast<unsigned char>(before)) || before == '_') continue;
            }
            size_t i = at + call.size();
            std::string text;
            bool any = false;
            for (;;) {
                while (i < source.size() && std::isspace(static_cast<unsigned char>(source[i]))) ++i;
                if (i >= source.size() || source[i] != '"') break;
                any = true;
                for (++i; i < source.size() && source[i] != '"'; ++i) {
                    if (source[i] != '\\') {
                        text += source[i];
                        continue;
                    }
                    const char e = source[++i];
                    if (e == 'n') text += '\n';
                    else if (e == 't') text += '\t';
                    else if (e == 'x') {
                        unsigned value = 0;
                        while (i + 1 < source.size() && std::isxdigit(static_cast<unsigned char>(source[i + 1]))) {
                            value = value * 16 + static_cast<unsigned>(std::stoi(std::string(1, source[++i]), nullptr, 16));
                        }
                        text += static_cast<char>(value);
                    } else {
                        text += e;
                    }
                }
                ++i;
            }
            if (any) out.push_back(text);
        }
    }
    return out;
}

std::string read_file(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

// Every English text the catalogs must translate: the marked texts of the
// overlay's and the Manager's sources (and of anvil_net, which both use), and
// the patterns of every code.
std::set<std::string> catalog_keys(const fs::path& root) {
    std::set<std::string> keys;
    for (const fs::path dir : {root / "plugins" / "anvil-overlay" / "src", root / "tools" / "manager" / "app",
                               root / "tools" / "manager" / "src", root / "src" / "net",
                               root / "src" / "ui"}) {
        for (const auto& entry : fs::directory_iterator(dir)) {
            if (entry.path().extension() != ".cpp" && entry.path().extension() != ".hpp") continue;
            for (std::string& text : marked_texts(read_file(entry.path()))) keys.insert(std::move(text));
        }
    }
    for (const Pattern& p : patterns()) keys.insert(p.english);
    return keys;
}

const char* name_of(Language l) { return language_code(l); }

fs::path translations_file(const fs::path& root, Language l) {
    return root / "src" / "i18n" / "translations" / (std::string(language_code(l)) + ".toml");
}

// How far a language is: texts it translates of those the sources mark,
// how many a native speaker checked, and what is missing or stale.
struct Coverage {
    size_t translated = 0, checked = 0, missing = 0, stale = 0;
};
Coverage coverage(const CatalogFile& file, const std::set<std::string>& keys) {
    Coverage c;
    for (const CatalogEntry& e : file.entries) {
        if (!keys.contains(e.english)) continue;
        ++c.translated;
        if (e.status == Review::Checked) ++c.checked;
    }
    const CatalogCheck check = check_catalog(file, keys);
    c.missing = check.missing.size();
    c.stale = check.stale.size();
    return c;
}

// `anvil_i18n_tests --report [root]`: the state of each language as Markdown,
// for CI's job summary and for translators. Exits 0 whatever is missing.
int report(const fs::path& root, const std::set<std::string>& keys) {
    std::printf("### Translations\n\n%zu texts the sources mark. A missing text shows in English.\n\n", keys.size());
    std::printf("| Language | Translated | Checked by a native speaker | Missing | Stale |\n|---|---|---|---|---|\n");
    std::vector<std::pair<std::string, CatalogCheck>> details;
    for (const Language l : kLanguages) {
        if (l == Language::English) continue;
        const CatalogFileResult parsed = load_catalog_file(translations_file(root, l));
        if (!parsed.file) {
            std::printf("| %s | line %u: %s | | | |\n", name_of(l), parsed.line, parsed.error.c_str());
            continue;
        }
        const Coverage c = coverage(*parsed.file, keys);
        std::printf("| %s | %zu | %zu | %zu | %zu |\n", name_of(l), c.translated, c.checked, c.missing, c.stale);
        details.emplace_back(name_of(l), check_catalog(*parsed.file, keys));
    }
    for (const auto& [code, check] : details) {
        if (check.missing.empty() && check.stale.empty()) continue;
        std::printf("\n<details><summary>%s: %zu missing, %zu stale</summary>\n\n", code.c_str(), check.missing.size(),
                    check.stale.size());
        for (const std::string& key : check.missing) std::printf("- missing: `%s`\n", key.c_str());
        for (const std::string& key : check.stale) std::printf("- stale: `%s`\n", key.c_str());
        std::printf("\n</details>\n");
    }
    return 0;
}

// A font that stb_truetype, which ImGui uses, can read.
struct TrueType {
    stbtt_fontinfo info{};
    bool ok = false;
    explicit TrueType(const FontData& font) {
        const auto* data = static_cast<const unsigned char*>(font.data);
        ok = font.size > 0 && stbtt_InitFont(&info, data, stbtt_GetFontOffsetForIndex(data, 0)) != 0;
    }
    bool has(uint32_t cp) const { return ok && stbtt_FindGlyphIndex(&info, static_cast<int>(cp)) != 0; }
    // A name of the font (name table, Windows platform, English) as ASCII.
    std::string name(int id) const {
        int length = 0;
        const char* raw = stbtt_GetFontNameString(&info, &length, STBTT_PLATFORM_ID_MICROSOFT,
                                                  STBTT_MS_EID_UNICODE_BMP, STBTT_MS_LANG_ENGLISH, id);
        std::string out;
        for (int i = 1; raw != nullptr && i < length; i += 2) out += raw[i];  // UTF-16BE
        return out;
    }
};

}  // namespace

// The program as a helper process: its mode is on the command line.
int test_mode(int argc, char** argv) {
    // `anvil_i18n_tests --keys`: every text a catalog must translate, one per line, for translators.
    if (argc > 1 && std::string_view(argv[1]) == "--keys") {
        for (const std::string& key : catalog_keys(ANVIL_SOURCE_DIR)) std::printf("%s\n", key.c_str());
        return 0;
    }
    if (argc > 1 && std::string_view(argv[1]) == "--report") {
        const fs::path source = argc > 2 ? fs::path(argv[2]) : fs::path(ANVIL_SOURCE_DIR);
        return report(source, catalog_keys(source));
    }
    return -1;
}
ANVIL_TEST_MODE(test_mode);

anvil_test::Sequence main_sequence(int argc, char** argv) {
    const fs::path root = argc > 1 ? fs::path(argv[1]) : fs::path(ANVIL_SOURCE_DIR);

    co_yield "format: placeholders, a missing argument, braces";
    anvil_test::guarded([] {
        CHECK(format("{0} and {1}", {"a", "b"}) == "a and b");
        CHECK(format("{1} before {0}", {"a", "b"}) == "b before a");
        CHECK(format("{0} {0}", {"x"}) == "x x");
        CHECK(format("{2} stays", {"a"}) == "{2} stays");
        CHECK(format("{{0}} is {0}", {"x"}) == "{0}} is x");
        CHECK(format("no placeholder", {}) == "no placeholder");
        CHECK(format("{0}", {"{1}"}) == "{1}");  // an argument is not read again
    });

    co_yield "english: the words of a code, nested messages, literals";
    anvil_test::guarded([] {
        CHECK(english(Message("requires_missing", {"anvil-game", ">=1.2.0"})) ==
              "requires plugin 'anvil-game' (>=1.2.0), which is not loaded");
        CHECK(english(Message("from_mod", {"Mod X", Message("workshop_item", {"123"}), Message("waiting_approval", {"abcd1234"})})) ==
              "from mod 'Mod X' (Workshop 123): waiting for approval (hash abcd1234)");
        CHECK(english(Message("plugin.toml: line 3: bad")) == "plugin.toml: line 3: bad");
        CHECK(english(Message("no_such_code", {"a"})) == "no_such_code a");
        CHECK((english(Message()).empty() && Message().empty()));
        for (const Pattern& p : patterns()) CHECK(pattern_of(p.code) == p.english);
        std::set<std::string> codes;
        for (const Pattern& p : patterns()) CHECK(codes.insert(p.code).second);
    });

    co_yield "crash_message: the level and the plugins of a report";
    anvil_test::guarded([] {
        CHECK(english(crash_message("in_plugin_code", {"tongs"}, "")) == "in plugin tongs's code");
        CHECK(english(crash_message("in_plugin_change", {"tongs", "bellows", "x"}, "")) ==
              "in plugin tongs's change (also bellows, x)");
        CHECK(english(crash_message("plugin_on_stack", {"y"}, "")) == "plugin y on the stack");
        CHECK(english(crash_message("no_plugin", {}, "")) == "no plugin involved");
        CHECK(english(crash_message("later_level", {"z"}, "something new")) == "something new");
        CHECK(crash_message("in_plugin_code", {"tongs"}, "in plugin tongs's code").code == "crash_in_code");
        CHECK(crash_message("in_plugin_code", {"tongs"}, "in X") == Message("in X"));  // other words: as they are
    });

    co_yield "serialize and parse: codes, arguments, nesting, literals";
    anvil_test::guarded([] {
        const Message m("from_mod", {"Mod X", Message("local_mod", {}), Message("copy_failed", {"error 5"})});
        CHECK(parse(serialize(m)) == m);
        CHECK(parse(serialize(Message("safe mode"))) == Message("safe mode"));
        CHECK(parse("an English reason from an older core") == Message("an English reason from an older core"));
        CHECK(parse("").empty());
        // Control characters in a literal cannot break the frame.
        CHECK(english(parse(serialize(Message("cannot_read", {std::string("a\x1F") + "b\x03"})))) == "cannot read ab");
    });

    co_yield "language: EU4's settings.txt";
    anvil_test::guarded([] {
        CHECK(language_of_settings("gui_scale=1.0\nlanguage=\"l_french\"\n") == Language::French);
        CHECK(language_of_settings("\xEF\xBB\xBFlanguage=\"l_german\"\r\nx=1\r\n") == Language::German);
        CHECK(language_of_settings("  language = \"l_spanish\"") == Language::Spanish);
        CHECK(language_of_settings("language=\"l_english\"") == Language::English);
        CHECK(!language_of_settings("language=\"l_russian\""));  // EU4 or a mod may have more; Anvil speaks English
        CHECK(!language_of_settings("languages=\"l_french\"\nother=1"));
        CHECK(!language_of_settings(""));
        CHECK((language_named("de") == Language::German && language_named(" fr ") == Language::French && language_named("PL") == Language::Polish));
        CHECK((!language_named("l_polish") && !language_named("pl-PL")));
        CHECK((language_named("zh-Hans") == Language::SimplifiedChinese && language_named("ZH_HANT") == Language::TraditionalChinese));
        CHECK((language_named("ja") == Language::Japanese && language_named("ko") == Language::Korean && !language_named("zh")));
        for (const Language l : kLanguages) CHECK(language_named(language_code(l)) == l);
        CHECK((!is_cjk(Language::English) && !is_cjk(Language::Spanish) && is_cjk(Language::Japanese) &&
              is_cjk(Language::TraditionalChinese)));
    });

    co_yield "language: Steam's and Windows' Chinese, Japanese and Korean";
    anvil_test::guarded([] {
        CHECK(cjk_language_of_steam("schinese") == Language::SimplifiedChinese);
        CHECK(cjk_language_of_steam("tchinese") == Language::TraditionalChinese);
        CHECK(cjk_language_of_steam("japanese") == Language::Japanese);
        CHECK(cjk_language_of_steam("koreana") == Language::Korean);
        CHECK((!cjk_language_of_steam("english") && !cjk_language_of_steam("polish") && !cjk_language_of_steam("")));
        CHECK(cjk_language_of_locale("zh-CN") == Language::SimplifiedChinese);
        CHECK(cjk_language_of_locale("zh-SG") == Language::SimplifiedChinese);
        CHECK(cjk_language_of_locale("zh-Hans-HK") == Language::SimplifiedChinese);
        CHECK(cjk_language_of_locale("zh-TW") == Language::TraditionalChinese);
        CHECK(cjk_language_of_locale("zh-HK") == Language::TraditionalChinese);
        CHECK(cjk_language_of_locale("zh-MO") == Language::TraditionalChinese);
        CHECK(cjk_language_of_locale("zh-Hant-TW") == Language::TraditionalChinese);
        CHECK((cjk_language_of_locale("ja-JP") == Language::Japanese && cjk_language_of_locale("ko-KR") == Language::Korean));
        CHECK((!cjk_language_of_locale("pl-PL") && !cjk_language_of_locale("en-US") && !cjk_language_of_locale("jav") &&
              !cjk_language_of_locale("")));
    });

    co_yield "language: Steam's Polish";
    anvil_test::guarded([] {
        CHECK((language_of_steam("polish") == Language::Polish && language_of_steam(" polish ") == Language::Polish));
        CHECK((!language_of_steam("english") && !language_of_steam("schinese") && !language_of_steam("")));
        CHECK(!is_cjk(Language::Polish));
    });

    co_yield "language: the options of the overlay's setting";
    anvil_test::guarded([&] {
        const anvil::SettingsFileResult overlay = anvil::load_settings(root / "plugins" / "anvil-overlay" / "settings.toml");
        CHECK(overlay.file.has_value());
        if (overlay.file) {
            const anvil::Setting* setting = nullptr;
            for (const anvil::Setting& s : overlay.file->settings) if (s.name == "language") setting = &s;
            CHECK((setting != nullptr && setting->options.size() == std::size(kLanguageSettingOptions)));
            for (size_t i = 0; setting != nullptr && i < setting->options.size() && i < std::size(kLanguageSettingOptions); ++i) {
                CHECK(setting->options[i].name == kLanguageSettingOptions[i]);
            }
        }
        CHECK((!language_of_setting("game") && !language_of_setting("klingon") && !language_of_setting("zh-Hans")));
        CHECK((language_of_setting("zh_hans") == Language::SimplifiedChinese && language_of_setting("ko") == Language::Korean));
        for (const Language l : kLanguages) {
            bool offered = false;
            for (const std::string_view option : kLanguageSettingOptions) offered = offered || language_of_setting(option) == l;
            CHECK(offered);
        }
    });

    co_yield "choose_language: ANVIL_LANGUAGE, then settings.txt, then English";
    anvil_test::guarded([] {
        const fs::path dir = fs::temp_directory_path() / ("anvil-i18n-" + std::to_string(GetCurrentProcessId()));
        fs::create_directories(dir);
        SetEnvironmentVariableA("ANVIL_LANGUAGE", nullptr);
        // Without the system's languages: Steam on the machine may be Polish.
        CHECK((choose_language(dir, false, {}).language == Language::English && choose_language(dir, false, {}).source == "default"));
        std::ofstream(dir / "settings.txt") << "language=\"l_spanish\"\n";
        CHECK((choose_language(dir).language == Language::Spanish && choose_language(dir).source == "settings.txt"));
        SetEnvironmentVariableA("ANVIL_LANGUAGE", "de");
        CHECK((choose_language(dir).language == Language::German && choose_language(dir).source == "ANVIL_LANGUAGE"));
        SetEnvironmentVariableA("ANVIL_LANGUAGE", "klingon");
        CHECK(choose_language(dir).language == Language::Spanish);
        SetEnvironmentVariableA("ANVIL_LANGUAGE", "ja");
        CHECK((choose_language(dir).language == Language::Japanese && choose_language(dir).source == "ANVIL_LANGUAGE"));
        SetEnvironmentVariableA("ANVIL_LANGUAGE", nullptr);

        // Chinese, Japanese and Korean only with Mei: a translation mod
        // replaces EU4's English, so settings.txt says English.
        const SystemLanguages chinese_steam{"schinese", "en-US"};
        const SystemLanguages korean_windows{"english", "ko-KR"};
        CHECK(choose_language(dir, true, chinese_steam).language == Language::Spanish);  // EU4's own language first
        std::ofstream(dir / "settings.txt") << "language=\"l_english\"\n";
        CHECK(choose_language(dir, false, chinese_steam).language == Language::English);
        CHECK(choose_language(dir, false, chinese_steam).source == "settings.txt");
        CHECK(choose_language(dir, true, chinese_steam).language == Language::SimplifiedChinese);
        CHECK(choose_language(dir, true, chinese_steam).source == "Steam");
        CHECK(choose_language(dir, true, korean_windows).language == Language::Korean);
        CHECK(choose_language(dir, true, korean_windows).source == "Windows");
        CHECK(choose_language(dir, true, {"tchinese", "ja-JP"}).language == Language::TraditionalChinese);
        CHECK(choose_language(dir, true, {"english", "pl-PL"}).language == Language::English);
        CHECK(choose_language(dir, true, {"english", "pl-PL"}).source == "settings.txt");
        // Polish from Steam, with or without Mei: EU4 has no Polish, so settings.txt says English.
        CHECK(choose_language(dir, false, {"polish", "en-US"}).language == Language::Polish);
        CHECK(choose_language(dir, false, {"polish", "en-US"}).source == "Steam");
        CHECK(choose_language(dir, true, {"polish", "ja-JP"}).language == Language::Japanese);  // Mei's language first
        std::ofstream(dir / "settings.txt") << "language=\"l_german\"\n";
        CHECK(choose_language(dir, false, {"polish", "pl-PL"}).language == Language::German);  // EU4's own language first
        std::ofstream(dir / "settings.txt") << "language=\"l_english\"\n";
        // The Manager follows Steam and Windows without Mei (lab#93): it
        // installs Anvil before Mei is there.
        CHECK(choose_manager_language(dir, chinese_steam).language == Language::SimplifiedChinese);
        CHECK(choose_manager_language(dir, chinese_steam).source == "Steam");
        CHECK(choose_manager_language(dir, {"english", "zh-TW"}).language == Language::TraditionalChinese);
        CHECK(choose_manager_language(dir, {"english", "zh-TW"}).source == "Windows");
        CHECK(choose_manager_language(dir, {"english", "en-US"}).language == Language::English);
        CHECK(choose_manager_language(dir, {"polish", "pl-PL"}).language == Language::Polish);
        std::ofstream(dir / "settings.txt") << "language=\"l_french\"\n";
        CHECK(choose_manager_language(dir, chinese_steam).language == Language::French);  // EU4's own language first
        SetEnvironmentVariableA("ANVIL_LANGUAGE", "en");
        CHECK(choose_manager_language(dir, chinese_steam).language == Language::English);
        SetEnvironmentVariableA("ANVIL_LANGUAGE", nullptr);
        fs::remove(dir / "settings.txt");
        CHECK(choose_language(dir, true, {"", "ja-JP"}).language == Language::Japanese);
        SetEnvironmentVariableA("ANVIL_LANGUAGE", "de");
        CHECK(choose_language(dir, true, chinese_steam).language == Language::German);
        SetEnvironmentVariableA("ANVIL_LANGUAGE", nullptr);
        std::error_code ignored;
        fs::remove_all(dir, ignored);
    });

    co_yield "force_process_language: the Manager's --lang, not in the environment a started game inherits";
    anvil_test::guarded([] {
        const fs::path dir = fs::temp_directory_path() / ("anvil-i18n-lang-" + std::to_string(GetCurrentProcessId()));
        fs::create_directories(dir);
        std::ofstream(dir / "settings.txt") << "language=\"l_french\"\n";
        const auto environment = [] {
            char value[16] = {};
            const DWORD n = GetEnvironmentVariableA("ANVIL_LANGUAGE", value, sizeof(value));
            return n == 0 ? std::string("(unset)") : std::string(value, n);
        };
        SetEnvironmentVariableA("ANVIL_LANGUAGE", nullptr);
        force_process_language(Language::German);
        CHECK(forced_language() == Language::German);
        CHECK((choose_manager_language(dir, {}).language == Language::German && choose_manager_language(dir, {}).source == "--lang"));
        CHECK(environment() == "(unset)");
        // The player's own ANVIL_LANGUAGE stays for the game; --lang wins in this process.
        SetEnvironmentVariableA("ANVIL_LANGUAGE", "ja");
        CHECK(choose_manager_language(dir, {}).language == Language::German);
        CHECK(environment() == "ja");
        force_process_language(std::nullopt);
        CHECK((choose_manager_language(dir, {}).language == Language::Japanese && choose_manager_language(dir, {}).source == "ANVIL_LANGUAGE"));
        SetEnvironmentVariableA("ANVIL_LANGUAGE", nullptr);
        CHECK((!forced_language() && choose_manager_language(dir, {}).language == Language::French));
        std::error_code ignored;
        fs::remove_all(dir, ignored);
    });

    co_yield "tr and text: the player's language, English as the fallback";
    anvil_test::guarded([] {
        set_language(Language::English);
        CHECK(std::string(tr("Cancel")) == "Cancel");
        CHECK(text(Message("disabled", {})) == "disabled in anvil.toml");
        for (const Language l : kLanguages) {
            if (l == Language::English) continue;
            set_language(l);
            CHECK(std::string(tr("Cancel")) != "Cancel");
            CHECK(std::string(tr("a text no catalog has")) == "a text no catalog has");
            const std::string reason = text(Message("from_mod", {"Mod X", Message("local_mod", {}), Message("safe_mode", {})}));
            CHECK(reason.find("Mod X") != std::string::npos);
            CHECK((reason.find(tr("local mod")) != std::string::npos && reason.find(tr("safe mode")) != std::string::npos));
            CHECK(trf("{0} plugins were not loaded", {"3"}).find('3') != std::string::npos);
            CHECK(text(Message("unknown_code", {"a"})) == "unknown_code a");
            CHECK(text(Message("literal stays English")) == "literal stays English");
        }
        set_language(Language::English);
    });

    co_yield "plural forms follow each language's rules";
    anvil_test::guarded([] {
        CHECK((plural_form(Language::English, 1) == 0 && plural_form(Language::English, 0) == 1 && plural_form(Language::English, 2) == 1));
        CHECK((plural_form(Language::French, 0) == 0 && plural_form(Language::French, 1) == 0 && plural_form(Language::French, 2) == 1));
        for (const long long n : {1LL}) CHECK(plural_form(Language::Polish, n) == 0);
        for (const long long n : {2LL, 3LL, 4LL, 22LL, 104LL}) CHECK(plural_form(Language::Polish, n) == 1);
        for (const long long n : {0LL, 5LL, 11LL, 12LL, 14LL, 21LL, 112LL}) CHECK(plural_form(Language::Polish, n) == 2);
        CHECK((plural_form(Language::Japanese, 1) == 0 && plural_form(Language::Japanese, 7) == 0));
        CHECK(trn(Language::English, "{0} setting|{0} settings", 1) == "1 setting");
        CHECK(trn(Language::English, "{0} setting|{0} settings", 3) == "3 settings");
        CHECK(trn(Language::English, "{0} change in {1}|{0} changes in {1}", 2, {"x"}) == "2 changes in x");
        // A text no catalog has stays English, with the English rule.
        CHECK(trn(Language::Polish, "{0} zork|{0} zorks", 3) == "3 zorks");
    });

    // The Catalog page shows the plugin catalog's summaries and notes in the
    // player's language: the CJK fonts carry their characters too
    // (tools/i18n/cjk-fonts.py), so they are not drawn with Windows' fallback font.
    co_yield "CJK fonts: the plugin catalog's texts";
    anvil_test::guarded([&] {
        const std::string json = read_file(root / "catalog" / "plugins.json");
        CHECK(!json.empty());
        for (const Language l : kLanguages) {
            if (!is_cjk(l)) continue;
            const TrueType font(cjk_font(l));
            const std::string key = "\"" + std::string(language_code(l)) + "\": {";
            size_t blocks = 0;
            for (size_t at = json.find(key); at != std::string::npos; at = json.find(key, at + 1)) {
                ++blocks;
                const size_t end = json.find('}', at);
                for (const uint32_t cp : code_points(std::string_view(json).substr(at, end - at))) {
                    if (cp >= 0x80 && !in_fonts(cp) && !font.has(cp)) {
                        std::printf("  %s: U+%04X of catalog/plugins.json is not in the font\n", name_of(l), cp);
                        CHECK(false);
                    }
                }
            }
            CHECK(blocks > 0);
        }
    });

    // The panel's What's new tab and its notice draw the lines of Anvil's own
    // plugins' whats-new.json (anvil-overlay's holds Anvil's) in the player's
    // language: tools/i18n/cjk-fonts.py takes their characters too.
    co_yield "CJK fonts: the What's new lines of Anvil's own plugins";
    anvil_test::guarded([&] {
        size_t files = 0;
        for (const auto& entry : fs::directory_iterator(root / "plugins")) {
            const fs::path file = entry.path() / "whats-new.json";
            if (!fs::is_regular_file(file)) continue;
            ++files;
            const std::string json = read_file(file);
            for (const Language l : kLanguages) {
                if (!is_cjk(l)) continue;
                const TrueType font(cjk_font(l));
                const std::string key = "\"" + std::string(language_code(l)) + "\": [";
                for (size_t at = json.find(key); at != std::string::npos; at = json.find(key, at + 1)) {
                    const size_t end = json.find(']', at);
                    for (const uint32_t cp : code_points(std::string_view(json).substr(at, end - at))) {
                        if (cp >= 0x80 && !in_fonts(cp) && !font.has(cp)) {
                            std::printf("  %s: U+%04X of %s is not in the font\n", name_of(l), cp,
                                        file.lexically_relative(root).generic_string().c_str());
                            CHECK(false);
                        }
                    }
                }
            }
        }
        CHECK(files > 0);
    });

    // The overlay and the Manager draw Anvil's own plugins in the player's
    // language with the same fonts: their descriptions and settings
    // (plugins/<id>/translations/<code>.toml) and the words of their panels
    // (plugins/<id>/src/texts.cpp). tools/i18n/cjk-fonts.py takes their
    // characters too, so none of them is drawn as a missing glyph.
    co_yield "fonts: the texts of Anvil's own plugins, translations/ and the panels' words";
    anvil_test::guarded([&] {
        // The panels' tables, by plugin folder; a column per language but English.
        std::map<std::string, std::vector<std::vector<const char*>>> tables;
        const auto add = [&](const char* plugin, const auto* entries, size_t count) {
            auto& rows = tables[plugin];
            for (size_t i = 0; i < count; ++i) {
                rows.emplace_back(std::begin(entries[i].translated), std::end(entries[i].translated));
            }
        };
        size_t count = 0;
        const auto* inspector_words = anvil_inspector::text_entries(count);
        add("anvil-inspector", inspector_words, count);
        const auto* throttle_words = script_errors::text_entries(count);
        add("anvil-log-throttle", throttle_words, count);
        const auto* reload_words = model_reload::text_entries(count);
        add("anvil-model-reload", reload_words, count);
        const auto* profiler_words = script_profiler::text_entries(count);
        add("anvil-script-profiler", profiler_words, count);
        // A plugin with a table of its own is checked here too.
        for (const auto& folder : fs::directory_iterator(root / "plugins")) {
            const std::string id = folder.path().filename().string();
            if (fs::exists(folder.path() / "src" / "texts.cpp") && !tables.contains(id)) {
                std::printf("  %s/src/texts.cpp: link it into anvil_i18n_tests and add its table here\n", id.c_str());
                CHECK(false);
            }
        }
        // The column order of every table (TextEntry::translated).
        const std::vector<std::string_view> columns = {"fr", "de", "es", "zh-Hans", "zh-Hant", "ja", "ko", "pl"};
        size_t checked = 0;
        for (const Language l : kLanguages) {
            if (l == Language::English) continue;
            const TrueType font(cjk_font(l));
            const auto check_text = [&](const std::string& where, std::string_view text) {
                ++checked;
                for (const uint32_t cp : code_points(text)) {
                    if (cp >= 0x20 && !in_fonts(cp) && !font.has(cp)) {
                        std::printf("  %s: U+%04X of %s is not in the fonts: %.*s\n", name_of(l), cp, where.c_str(),
                                    static_cast<int>(text.size()), text.data());
                        CHECK(false);
                        break;
                    }
                }
            };
            const std::string_view code = language_code(l);
            const size_t column = static_cast<size_t>(std::find(columns.begin(), columns.end(), code) - columns.begin());
            CHECK(column < columns.size());
            for (const auto& [plugin, rows] : tables) {
                for (const auto& row : rows) {
                    if (column < row.size() && row[column] != nullptr) check_text(plugin + "/src/texts.cpp", row[column]);
                }
            }
            for (const auto& folder : fs::directory_iterator(root / "plugins")) {
                const anvil::PluginTranslationResult loaded = anvil::load_plugin_translation(folder.path(), code);
                if (!loaded.error.empty()) {
                    std::printf("  %s: %s\n", folder.path().filename().string().c_str(), loaded.error.c_str());
                    CHECK(false);
                }
                if (!loaded.translation) continue;
                const std::string where =
                    folder.path().filename().string() + "/translations/" + std::string(code) + ".toml";
                for (const auto& [english, words] : loaded.translation->text) check_text(where, words);
            }
        }
        CHECK(checked > 1000);
    });

    // The Manager's About quotes the overlay's setting and its options in the
    // overlay's own words (plugins/anvil-overlay/translations), which differ from
    // the catalogs' "On" and "Off" in some languages.
    co_yield "About quotes the overlay's release setting in the overlay's words";
    anvil_test::guarded([&] {
        const char* sentence = "The game follows this answer unless the Anvil panel's setting \"Check for new Anvil releases\" says On or Off.";
        for (const Language l : kLanguages) {
            if (l == Language::English) continue;
            const std::string toml = read_file(root / "plugins" / "anvil-overlay" / "translations" / (std::string(language_code(l)) + ".toml"));
            const std::string translated = tr(l, sentence);
            for (const char* english : {"Check for new Anvil releases", "On", "Off"}) {
                const std::string key = "\n\"" + std::string(english) + "\" = \"";
                const size_t at = toml.find(key);
                CHECK(at != std::string::npos);
                if (at == std::string::npos) continue;
                const size_t begin = at + key.size();
                const std::string words = toml.substr(begin, toml.find('"', begin) - begin);
                if (translated.find(words) == std::string::npos) {
                    std::printf("  %s: About does not quote the overlay's \"%s\"\n", name_of(l), words.c_str());
                    CHECK(false);
                }
            }
        }
    });

    const std::set<std::string> keys = catalog_keys(root);
    co_yield "the sources mark their texts";
    anvil_test::guarded([&] {
        CHECK(keys.size() > 300);
        CHECK((keys.contains("Approve...") && keys.contains("Install a plugin from a zip...") &&
              keys.contains("{0} plugins were not loaded")));
    });

    co_yield "CJK fonts: in the resources, readable, without the Reserved Font Name";
    anvil_test::guarded([] {
        for (const Language l : kLanguages) {
            const FontData font = cjk_font(l);
            CHECK(is_cjk(l) == (font.size > 0));
            if (!is_cjk(l)) continue;
            const TrueType ttf(font);
            CHECK(ttf.ok);
            // OFL: a Modified Version of Source Han Sans may not be called "Source".
            for (const int id : {1, 4, 6}) {
                const std::string name = ttf.name(id);
                if (name.empty() || name.find("Source") != std::string::npos) {
                    std::printf("  %s: font name %d is '%s'\n", name_of(l), id, name.c_str());
                    CHECK(false);
                }
            }
            CHECK(!catalog_characters(l).empty());
            for (const uint32_t c : catalog_characters(l)) CHECK((c > 0x17F && c <= 0xFFFF));
        }
        CHECK(catalog_characters(Language::English).empty());
    });

    // A language's missing and stale texts are listed, never failures: a
    // feature pull request changes the English only, the player sees English
    // until the translation follows (CONTRIBUTING.md, "Translations"). One
    // exception, below: a CJK catalog behind the Latin-script ones.
    co_yield "catalog of each language: the build's table is the data file, missing and stale listed";
    anvil_test::guarded([&] {
        for (const Language l : kLanguages) {
            if (l == Language::English) continue;
            INFO("language: " << name_of(l));
            [&] {
                    const CatalogFileResult parsed = load_catalog_file(translations_file(root, l));
                    if (!parsed.file) std::printf("  %s: line %u: %s\n", name_of(l), parsed.line, parsed.error.c_str());
                    CHECK(parsed.file.has_value());
                    if (!parsed.file) return;
                    const Catalog c = catalog(l);
                    CHECK(c.size == parsed.file->entries.size());
                    for (size_t i = 0; i < c.size && i < parsed.file->entries.size(); ++i) {
                        CHECK(parsed.file->entries[i].english == c.entries[i].english);
                        CHECK(parsed.file->entries[i].translated == c.entries[i].translated);
                    }
                    const CatalogCheck check = check_catalog(*parsed.file, keys);
                    for (const std::string& key : check.missing) {
                        std::printf("  %s: missing (shows English): %s\n", name_of(l), key.c_str());
                        // The fallback: the player reads the English words.
                        CHECK(std::string_view(tr(l, key.c_str())).data() == key.c_str());
                    }
                    for (const std::string& key : check.stale) std::printf("  %s: stale (no source uses it): %s\n", name_of(l), key.c_str());
                }();
        }
    });
    co_yield "catalog of each language: same placeholders, plural forms, characters the fonts have";
    anvil_test::guarded([&] {
        for (const Language l : kLanguages) {
            if (l == Language::English) continue;
            INFO("language: " << name_of(l));
            [&] {
                    const TrueType cjk(cjk_font(l));
                    const Catalog c = catalog(l);
                    for (size_t i = 0; i < c.size; ++i) {
                        const std::string english = c.entries[i].english;
                        const std::string translated = c.entries[i].translated;
                        if (translated.empty()) {
                            std::printf("  %s: empty: %s\n", name_of(l), english.c_str());
                            CHECK(false);
                        }
                        // A count's forms: as many as the language has, each with the English placeholders.
                        // A text that is not a count has no forms to split.
                        if (english.find('|') != std::string::npos) {
                            const std::vector<std::string_view> forms = split_forms(translated);
                            if (forms.size() != static_cast<size_t>(plural_forms(l))) {
                                std::printf("  %s: %zu plural forms, not %d: %s\n", name_of(l), forms.size(), plural_forms(l), english.c_str());
                                CHECK(false);
                            }
                            const std::set<std::string> wanted = placeholders(english);
                            for (const std::string_view& english_form : split_forms(english)) {
                                if (placeholders(english_form) != wanted) {
                                    std::printf("  English forms differ in placeholders: %s\n", english.c_str());
                                    CHECK(false);
                                }
                            }
                            for (size_t f = 0; f < forms.size(); ++f) {
                                if (placeholders(forms[f]) != wanted) {
                                    std::printf("  %s: form %zu has other placeholders: %s\n", name_of(l), f + 1, english.c_str());
                                    CHECK(false);
                                }
                            }
                        } else if (translated.find('|') != std::string::npos) {
                            std::printf("  %s: '|' in a text that is not a count: %s\n", name_of(l), english.c_str());
                            CHECK(false);
                        }
                        if (placeholders(english) != placeholders(translated)) {
                            std::printf("  %s: placeholders differ: %s\n", name_of(l), english.c_str());
                            CHECK(false);
                        }
                        for (const uint32_t cp : code_points(translated)) {
                            if (!in_fonts(cp) && !cjk.has(cp)) {
                                std::printf("  %s: U+%04X is not in the fonts: %s\n", name_of(l), cp, translated.c_str());
                                CHECK(false);
                                break;
                            }
                        }
                    }
                }();
        }
    });

    // A missing text is not a failure, but a Chinese, Japanese or Korean catalog
    // may not leave out a text that French, German, Spanish and Polish all
    // translate: that is how a translation dodges the check above when its font
    // lacks a character (anvil#757 left out two in ja and zh-Hant). Write the
    // fonts again instead (src/i18n/fonts/README.md).
    co_yield "catalogs: Chinese, Japanese and Korean translate every text the Latin-script languages do";
    anvil_test::guarded([&] {
        const auto missing_in = [&](Language l) {
            const CatalogFileResult parsed = load_catalog_file(translations_file(root, l));
            const std::vector<std::string> missing = parsed.file ? check_catalog(*parsed.file, keys).missing
                                                                 : std::vector<std::string>{};
            return std::set<std::string>(missing.begin(), missing.end());
        };
        std::set<std::string> latin_missing;
        for (const Language l : {Language::French, Language::German, Language::Spanish, Language::Polish}) {
            const std::set<std::string> m = missing_in(l);
            latin_missing.insert(m.begin(), m.end());
        }
        for (const Language l : {Language::SimplifiedChinese, Language::TraditionalChinese, Language::Japanese,
                                 Language::Korean}) {
            for (const std::string& key : missing_in(l)) {
                if (latin_missing.count(key) != 0) continue;
                std::printf("  %s: missing while French, German, Spanish and Polish translate it (a character its font "
                            "lacks? write the fonts again): %s\n",
                            name_of(l), key.c_str());
                CHECK(false);
            }
        }
    });

    co_yield "check_catalog: missing and stale texts, sorted";
    anvil_test::guarded([] {
        CatalogFile file;
        file.entries = {{"Close", "Zamknij", Review::Checked, 1}, {"Old words", "Stare", Review::Draft, 2}};
        const CatalogCheck check = check_catalog(file, {"Close", "New words", "Another"});
        CHECK((check.missing == std::vector<std::string>{"Another", "New words"}));
        CHECK((check.stale == std::vector<std::string>{"Old words"}));
        CHECK(check_catalog(file, {"Close", "Old words"}).missing.empty());
    });

    std::printf("translations (missing and stale are not failures):\n");
    for (const Language l : kLanguages) {
        if (l == Language::English) continue;
        const CatalogFileResult parsed = load_catalog_file(translations_file(root, l));
        if (!parsed.file) continue;
        const Coverage c = coverage(*parsed.file, keys);
        std::printf("  %-8s %zu of %zu texts, %zu checked by a native speaker, %zu missing, %zu stale\n", name_of(l),
                    c.translated, keys.size(), c.checked, c.missing, c.stale);
    }
    co_return 0;
}

ANVIL_SEQUENCE(main_steps, main_sequence(anvil_test::argc(), anvil_test::argv()),
    "format: placeholders, a missing argument, braces",
    "english: the words of a code, nested messages, literals",
    "crash_message: the level and the plugins of a report",
    "serialize and parse: codes, arguments, nesting, literals",
    "language: EU4's settings.txt",
    "language: Steam's and Windows' Chinese, Japanese and Korean",
    "language: Steam's Polish",
    "language: the options of the overlay's setting",
    "choose_language: ANVIL_LANGUAGE, then settings.txt, then English",
    "force_process_language: the Manager's --lang, not in the environment a started game inherits",
    "tr and text: the player's language, English as the fallback",
    "plural forms follow each language's rules",
    "CJK fonts: the plugin catalog's texts",
    "CJK fonts: the What's new lines of Anvil's own plugins",
    "fonts: the texts of Anvil's own plugins, translations/ and the panels' words",
    "About quotes the overlay's release setting in the overlay's words",
    "the sources mark their texts",
    "CJK fonts: in the resources, readable, without the Reserved Font Name",
    "catalog of each language: the build's table is the data file, missing and stale listed",
    "catalog of each language: same placeholders, plural forms, characters the fonts have",
    "catalogs: Chinese, Japanese and Korean translate every text the Latin-script languages do",
    "check_catalog: missing and stale texts, sorted");
TEST_CASE("format: placeholders, a missing argument, braces", "[i18n_tests]") { main_steps.step("format: placeholders, a missing argument, braces"); }
TEST_CASE("english: the words of a code, nested messages, literals", "[i18n_tests]") { main_steps.step("english: the words of a code, nested messages, literals"); }
TEST_CASE("crash_message: the level and the plugins of a report", "[i18n_tests]") { main_steps.step("crash_message: the level and the plugins of a report"); }
TEST_CASE("serialize and parse: codes, arguments, nesting, literals", "[i18n_tests]") { main_steps.step("serialize and parse: codes, arguments, nesting, literals"); }
TEST_CASE("language: EU4's settings.txt", "[i18n_tests]") { main_steps.step("language: EU4's settings.txt"); }
TEST_CASE("language: Steam's and Windows' Chinese, Japanese and Korean", "[i18n_tests]") { main_steps.step("language: Steam's and Windows' Chinese, Japanese and Korean"); }
TEST_CASE("language: Steam's Polish", "[i18n_tests]") { main_steps.step("language: Steam's Polish"); }
TEST_CASE("language: the options of the overlay's setting", "[i18n_tests]") { main_steps.step("language: the options of the overlay's setting"); }
TEST_CASE("choose_language: ANVIL_LANGUAGE, then settings.txt, then English", "[i18n_tests]") { main_steps.step("choose_language: ANVIL_LANGUAGE, then settings.txt, then English"); }
TEST_CASE("force_process_language: the Manager's --lang, not in the environment a started game inherits", "[i18n_tests]") { main_steps.step("force_process_language: the Manager's --lang, not in the environment a started game inherits"); }
TEST_CASE("tr and text: the player's language, English as the fallback", "[i18n_tests]") { main_steps.step("tr and text: the player's language, English as the fallback"); }
TEST_CASE("plural forms follow each language's rules", "[i18n_tests]") { main_steps.step("plural forms follow each language's rules"); }
TEST_CASE("CJK fonts: the plugin catalog's texts", "[i18n_tests]") { main_steps.step("CJK fonts: the plugin catalog's texts"); }
TEST_CASE("CJK fonts: the What's new lines of Anvil's own plugins", "[i18n_tests]") { main_steps.step("CJK fonts: the What's new lines of Anvil's own plugins"); }
TEST_CASE("fonts: the texts of Anvil's own plugins, translations/ and the panels' words", "[i18n_tests]") { main_steps.step("fonts: the texts of Anvil's own plugins, translations/ and the panels' words"); }
TEST_CASE("About quotes the overlay's release setting in the overlay's words", "[i18n_tests]") { main_steps.step("About quotes the overlay's release setting in the overlay's words"); }
TEST_CASE("the sources mark their texts", "[i18n_tests]") { main_steps.step("the sources mark their texts"); }
TEST_CASE("CJK fonts: in the resources, readable, without the Reserved Font Name", "[i18n_tests]") { main_steps.step("CJK fonts: in the resources, readable, without the Reserved Font Name"); }
TEST_CASE("catalog of each language: the build's table is the data file, missing and stale listed", "[i18n_tests]") { main_steps.step("catalog of each language: the build's table is the data file, missing and stale listed"); }
TEST_CASE("catalog of each language: same placeholders, plural forms, characters the fonts have", "[i18n_tests]") { main_steps.step("catalog of each language: same placeholders, plural forms, characters the fonts have"); }
TEST_CASE("catalogs: Chinese, Japanese and Korean translate every text the Latin-script languages do", "[i18n_tests]") { main_steps.step("catalogs: Chinese, Japanese and Korean translate every text the Latin-script languages do"); }
TEST_CASE("check_catalog: missing and stale texts, sorted", "[i18n_tests]") { main_steps.step("check_catalog: missing and stale texts, sorted"); }

