#include "i18n/catalog_file.hpp"

#include <toml++/toml.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace anvil::i18n {
namespace {

uint32_t line_of(const toml::source_region& source) { return static_cast<uint32_t>(source.begin.line); }

std::string shown(std::string_view text) {
    constexpr size_t kMax = 60;
    if (text.size() <= kMax) return "\"" + std::string(text) + "\"";
    size_t cut = kMax;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;  // a UTF-8 boundary
    return "\"" + std::string(text.substr(0, cut)) + "...\"";
}

std::optional<Review> review_named(const toml::node& node) {
    const auto* value = node.as_string();
    if (value == nullptr) return std::nullopt;
    if (value->get() == "draft") return Review::Draft;
    if (value->get() == "checked") return Review::Checked;
    return std::nullopt;
}

// A C++ string literal of `text`: UTF-8 as it is (the table compiles with
// /utf-8), quotes, backslashes and control characters escaped.
std::string literal(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        const auto b = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\t') {
            out += "\\t";
        } else if (b < 0x20 || b == 0x7F) {
            char octal[8];
            std::snprintf(octal, sizeof(octal), "\\%03o", b);  // three digits: the next character cannot extend it
            out += octal;
        } else {
            out += c;
        }
    }
    return out + "\"";
}

}  // namespace

CatalogFileResult parse_catalog_file(std::string_view text) {
    CatalogFileResult result;
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);  // saved by Notepad
    toml::table root;
    try {
        root = toml::parse(text);
    } catch (const toml::parse_error& e) {
        result.error = std::string(e.description());
        result.line = line_of(e.source());
        return result;
    }
    CatalogFile file;
    bool has_status = false;
    const toml::table* entries = nullptr;
    for (const auto& [key, node] : root) {
        const std::string_view name = key.str();
        if (name == "status") {
            const auto status = review_named(node);
            if (!status) {
                result.error = "status must be \"draft\" or \"checked\"";
                result.line = line_of(key.source());
                return result;
            }
            file.status = *status;
            has_status = true;
        } else if (name == "text") {
            entries = node.as_table();
            if (entries == nullptr) {
                result.error = "text must be a table of English texts and their translations";
                result.line = line_of(key.source());
                return result;
            }
        } else {
            result.error = "unknown key '" + std::string(name) + "' (status and [text] are allowed)";
            result.line = line_of(key.source());
            return result;
        }
    }
    if (!has_status) {
        result.error = "missing status (\"draft\" or \"checked\")";
        return result;
    }
    if (entries != nullptr) {
        for (const auto& [english, value] : *entries) {
            CatalogEntry entry{std::string(english.str()), {}, file.status, line_of(english.source())};
            const auto fail = [&](std::string error) {
                result.error = std::move(error);
                result.line = entry.line;
                return result;
            };
            if (const auto* words = value.as_string()) {
                entry.translated = words->get();
            } else if (const auto* table = value.as_table()) {
                for (const auto& [field, field_value] : *table) {
                    if (field.str() == "text" && field_value.as_string() != nullptr) {
                        entry.translated = field_value.as_string()->get();
                    } else if (field.str() == "status" && review_named(field_value)) {
                        entry.status = *review_named(field_value);
                    } else {
                        return fail("the entry of " + shown(entry.english) +
                                    " holds text = \"...\" and optionally status = \"draft\" or \"checked\"");
                    }
                }
                if (table->get("text") == nullptr) return fail("the entry of " + shown(entry.english) + " has no text");
            } else {
                return fail("the translation of " + shown(entry.english) + " is not a string");
            }
            if (entry.english.empty()) return fail("an empty English text");
            if (entry.translated.empty()) return fail("an empty translation of " + shown(entry.english));
            if (entry.english.find('\0') != std::string::npos || entry.translated.find('\0') != std::string::npos) {
                return fail("a NUL character in " + shown(entry.english));
            }
            file.entries.push_back(std::move(entry));
        }
    }
    std::sort(file.entries.begin(), file.entries.end(),
              [](const CatalogEntry& a, const CatalogEntry& b) { return a.english < b.english; });
    result.file = std::move(file);
    return result;
}

CatalogFileResult load_catalog_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        CatalogFileResult result;
        result.error = "cannot be read";
        return result;
    }
    std::ostringstream text;
    text << in.rdbuf();
    return parse_catalog_file(text.str());
}

CatalogCheck check_catalog(const CatalogFile& file, const std::set<std::string>& keys) {
    CatalogCheck check;
    std::set<std::string_view> have;
    for (const CatalogEntry& e : file.entries) {
        have.insert(e.english);
        if (!keys.contains(e.english)) check.stale.push_back(e.english);
    }
    for (const std::string& key : keys) {
        if (!have.contains(key)) check.missing.push_back(key);
    }
    return check;
}

std::string catalog_source(const CatalogFile& file, std::string_view symbol, std::string_view from) {
    std::string out;
    out += "// Generated by anvil_i18n_gen from ";
    out += from;
    out += "; edit that file, not this one.\n";
    out += "#include \"i18n/translate.hpp\"\n\nnamespace anvil::i18n {\n\n";
    out += "extern const Translation " + std::string(symbol) + "[] = {\n";
    for (const CatalogEntry& e : file.entries) out += "    {" + literal(e.english) + ", " + literal(e.translated) + "},\n";
    if (file.entries.empty()) out += "    {nullptr, nullptr},  // C++ has no empty array\n";
    out += "};\nextern const size_t " + std::string(symbol) + "Size = " + std::to_string(file.entries.size()) + ";\n\n";
    out += "}  // namespace anvil::i18n\n";
    return out;
}

}  // namespace anvil::i18n
