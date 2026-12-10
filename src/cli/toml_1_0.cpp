#include "cli/toml_1_0.hpp"

namespace anvil::cli {

std::optional<Toml11Use> first_toml_1_1(std::string_view text) {
    size_t i = 0;
    uint32_t line = 1;
    std::string open;    // the brackets around `i`
    bool comma = false;  // the last token was a comma
    const auto at = [&](size_t n) { return i + n < text.size() ? text[i + n] : '\0'; };
    const auto digit = [&](size_t n) { return at(n) >= '0' && at(n) <= '9'; };
    while (i < text.size()) {
        const char c = text[i];
        if (c == '\n') {
            if (!open.empty() && open.back() == '{') return Toml11Use{line, "a line break in an inline table"};
            ++line;
            ++i;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') {
            ++i;
            continue;
        }
        if (c == '#') {
            while (i < text.size() && text[i] != '\n') ++i;
            continue;
        }
        const bool after_comma = comma;
        comma = c == ',';
        if (c == '"' || c == '\'') {
            const bool triple = at(1) == c && at(2) == c;
            i += triple ? 3 : 1;
            while (i < text.size() && !(text[i] == c && (!triple || (at(1) == c && at(2) == c)))) {
                if (c == '"' && text[i] == '\\') {
                    if (at(1) == 'e') return Toml11Use{line, "the escape \\e"};
                    if (at(1) == 'x') return Toml11Use{line, "the escape \\x"};
                    ++i;
                }
                if (at(0) == '\n') ++line;
                ++i;
            }
            i += triple ? 3 : 1;
            while (triple && at(0) == c) ++i;  // quotes right before the closing three
            continue;
        }
        if (c == '[' || c == '{') open += c;
        if (c == ']' || c == '}') {
            if (c == '}' && after_comma) return Toml11Use{line, "a comma after an inline table's last value"};
            if (!open.empty()) open.pop_back();
        }
        // A time, not its offset: 07:32:00, not the 02:00 of +02:00.
        if (digit(0) && digit(1) && at(2) == ':' && digit(3) && digit(4) &&
            (i == 0 || (text[i - 1] != '+' && text[i - 1] != '-'))) {
            if (at(5) != ':') return Toml11Use{line, "a time without seconds"};
            i += 8;
            continue;
        }
        ++i;
    }
    return std::nullopt;
}

}  // namespace anvil::cli
