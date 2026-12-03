#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace anvil {

namespace json_detail {

inline std::optional<uint32_t> hex4(std::string_view text, size_t& at) {
    if (at + 4 > text.size()) return std::nullopt;
    uint32_t code = 0;
    for (int i = 0; i < 4; ++i) {
        const char h = text[at++];
        code <<= 4;
        if (h >= '0' && h <= '9') code |= h - '0';
        else if (h >= 'a' && h <= 'f') code |= h - 'a' + 10;
        else if (h >= 'A' && h <= 'F') code |= h - 'A' + 10;
        else return std::nullopt;
    }
    return code;
}

inline void append_utf8(std::string& out, uint32_t code) {
    if (code < 0x80) {
        out += static_cast<char>(code);
    } else if (code < 0x800) {
        out += static_cast<char>(0xC0 | (code >> 6));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else if (code < 0x10000) {
        out += static_cast<char>(0xE0 | (code >> 12));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (code >> 18));
        out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
}

}  // namespace json_detail

// The JSON string that starts at text[at] (its opening quote), as UTF-8:
// \uXXXX escapes (with surrogate pairs) are encoded, a lone surrogate is an
// error. On success `at` is past the closing quote; otherwise nullopt, and
// `why` (when given) says what is wrong. The one string reader of Anvil's JSON
// readers: JsonScanner and parse_json (json.hpp).
inline std::optional<std::string> read_json_string(std::string_view text, size_t& at, const char** why = nullptr) {
    const auto bad = [&](const char* reason) -> std::optional<std::string> {
        if (why != nullptr) *why = reason;
        return std::nullopt;
    };
    if (at >= text.size() || text[at] != '"') return bad("expected a string");
    ++at;
    std::string out;
    while (at < text.size()) {
        const char c = text[at++];
        if (c == '"') return out;
        if (static_cast<unsigned char>(c) < 0x20) break;
        if (c != '\\') {
            out += c;
            continue;
        }
        if (at >= text.size()) break;
        const char e = text[at++];
        switch (e) {
        case '"': case '\\': case '/': out += e; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'u': {
            auto code = json_detail::hex4(text, at);
            if (!code || (*code >= 0xDC00 && *code <= 0xDFFF)) return bad("a bad \\u escape");
            if (*code >= 0xD800 && *code <= 0xDBFF) {
                if (at + 2 > text.size() || text[at] != '\\' || text[at + 1] != 'u') return bad("a lone surrogate");
                at += 2;
                const auto low = json_detail::hex4(text, at);
                if (!low || *low < 0xDC00 || *low > 0xDFFF) return bad("a lone surrogate");
                *code = 0x10000 + ((*code - 0xD800) << 10) + (*low - 0xDC00);
            }
            json_detail::append_utf8(out, *code);
            break;
        }
        default: return bad("a bad escape");
        }
    }
    return bad("a string that does not end");
}

// A small reader for the JSON files Anvil looks into (the game's
// dlc_load.json, a GitHub release): strings in full, every other value only
// skipped. Not a validator; the callers check the shape they need.
class JsonScanner {
public:
    explicit JsonScanner(std::string_view text) : text_(text) {}

    void skip_space() {
        while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t' || text_[at_] == '\r' || text_[at_] == '\n')) ++at_;
    }
    bool eat(char c) {
        skip_space();
        if (at_ < text_.size() && text_[at_] == c) {
            ++at_;
            return true;
        }
        return false;
    }
    bool peek(char c) {
        skip_space();
        return at_ < text_.size() && text_[at_] == c;
    }

    // A string as UTF-8; \uXXXX escapes (with surrogate pairs) are encoded,
    // a lone surrogate is an error.
    std::optional<std::string> string() {
        skip_space();
        return read_json_string(text_, at_);
    }

    // Any value, skipped.
    bool skip_value(int depth = 0) {
        skip_space();
        if (at_ >= text_.size() || depth > 64) return false;
        const char c = text_[at_];
        if (c == '"') return string().has_value();
        if (c == '{' || c == '[') {
            const char close = c == '{' ? '}' : ']';
            ++at_;
            if (eat(close)) return true;
            do {
                if (c == '{' && (!string() || !eat(':'))) return false;
                if (!skip_value(depth + 1)) return false;
            } while (eat(','));
            return eat(close);
        }
        const size_t start = at_;
        while (at_ < text_.size() && std::string_view(",}] \t\r\n").find(text_[at_]) == std::string_view::npos) ++at_;
        return at_ > start;
    }

    bool at_end() {
        skip_space();
        return at_ == text_.size();
    }

private:
    std::string_view text_;
    size_t at_ = 0;
};

}  // namespace anvil
