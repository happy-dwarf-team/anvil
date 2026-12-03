#include "cli/fill.hpp"

#include "cli/text_edit.hpp"
#include "core/game_build.hpp"

#include <toml++/toml.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <optional>
#include <set>

namespace anvil::cli {
namespace {

std::string hex(uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof(text), "0x%llX", static_cast<unsigned long long>(value));
    return text;
}

// The byte offset on `line` of toml++'s 1-based column, which counts code points.
size_t byte_of(const std::string& line, size_t column) {
    size_t at = 0;
    for (size_t seen = 1; seen < column && at < line.size(); ++seen) {
        ++at;
        while (at < line.size() && (static_cast<unsigned char>(line[at]) & 0xC0) == 0x80) ++at;
    }
    return at;
}

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// A pattern as symbols.toml writes it: mask 0 at "??". nullopt for one the
// parser refuses, which the check then reports.
struct Pattern {
    std::vector<uint8_t> bytes;
    std::vector<uint8_t> mask;
};

std::optional<Pattern> pattern_of(std::string_view text) {
    std::string digits;
    for (char c : text) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') digits.push_back(c);
    }
    if (digits.empty() || digits.size() % 2 != 0) return std::nullopt;
    Pattern p;
    for (size_t i = 0; i < digits.size(); i += 2) {
        if (digits[i] == '?' && digits[i + 1] == '?') {
            p.bytes.push_back(0);
            p.mask.push_back(0);
            continue;
        }
        const int high = hex_digit(digits[i]), low = hex_digit(digits[i + 1]);
        if (high < 0 || low < 0) return std::nullopt;
        p.bytes.push_back(static_cast<uint8_t>(high * 16 + low));
        p.mask.push_back(0xFF);
    }
    if (std::none_of(p.mask.begin(), p.mask.end(), [](uint8_t m) { return m != 0; })) return std::nullopt;
    return p;
}

// SHA-256 of the bytes with the `any` offsets read as 0 (ADR 0003).
std::string digest_of(const Pattern& p) {
    std::vector<uint8_t> masked(p.bytes.size());
    for (size_t i = 0; i < masked.size(); ++i) masked[i] = p.bytes[i] & p.mask[i];
    return sha256_bytes(masked.data(), masked.size());
}

bool same_digest(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::toupper(static_cast<unsigned char>(x)) == std::toupper(static_cast<unsigned char>(y));
           });
}

std::string any_list(const Pattern& p) {
    std::string out;
    for (size_t i = 0; i < p.mask.size(); ++i) {
        if (p.mask[i] == 0) out += (out.empty() ? "" : ", ") + std::to_string(i);
    }
    return out.empty() ? out : "[" + out + "]";
}

// A key as written, and the table it is in.
struct Key {
    const toml::key* key = nullptr;
    const toml::node* node = nullptr;
    const toml::table* table = nullptr;
    uint32_t line() const { return static_cast<uint32_t>(key->source().begin.line); }
};

std::optional<Key> key_in(const toml::table* table, std::string_view name) {
    if (table == nullptr) return std::nullopt;
    for (const auto& [key, node] : *table) {
        if (key.str() == name) return Key{&key, &node, table};
    }
    return std::nullopt;
}

// One build's placement keys: its build."<id>" table's, else the symbol's own.
struct Placement {
    std::string build;
    const toml::table* own = nullptr;  // build."<id>", if the symbol has it
    std::optional<Key> rva, bytes, sha256, size, any;
    std::optional<uint32_t> rva_value;
    // The bytes the fill knows in this build: the pattern, or what eu4.exe holds.
    std::optional<Pattern> known;
};

std::optional<uint32_t> u32_of(const toml::node* node) {
    const auto* value = node != nullptr ? node->as_integer() : nullptr;
    if (value == nullptr || value->get() < 0 || value->get() > 0xFFFFFFFFll) return std::nullopt;
    return static_cast<uint32_t>(value->get());
}

// Text replaced on the input's lines: [first_byte of first_line, last_byte of
// last_line), applied right to left so every offset still holds.
struct Span {
    uint32_t first_line = 0;
    size_t first_byte = 0;
    uint32_t last_line = 0;
    size_t last_byte = 0;
    std::string text;
};

class Filler {
public:
    Filler(const std::string& text, const std::string& file, const FillGame* game, FillResult& out)
        : edit_(text), file_(file), game_(game), out_(out) {}

    void symbol(const std::string& name, const toml::table& table, const std::vector<std::string>& builds);
    bool edited() const { return !spans_.empty() || inserted_; }
    std::string text();

    void note(uint32_t line, const std::string& message) { out_.notes.push_back({file_, line, message}); }
    void problem(uint32_t line, const std::string& message) { out_.problems.push_back({file_, line, message}); }

private:
    // The text before `key` on its line: indentation and the dotted keys before it.
    std::string lead(const Key& key) {
        const auto& begin = key.key->source().begin;
        const std::string& line = edit_.line(static_cast<uint32_t>(begin.line));
        return line.substr(0, byte_of(line, begin.column));
    }
    void insert_after(uint32_t line, const std::string& text) {
        edit_.insert_after(line, text);
        inserted_ = true;
    }
    void add_key(const toml::table& table, const std::string& key_value);
    void add_before(const Key& key, const std::string& key_value);
    void replace_bytes(const std::string& symbol, const Key& bytes, const Pattern& pattern);
    std::optional<Pattern> read_game(uint32_t rva, size_t size, const toml::node* any);
    void fill_from_game(const std::string& symbol, Placement& p, size_t placements);
    void fill_values(const std::string& symbol, const toml::table& table, std::vector<Placement>& placements);

    TextEdit edit_;
    const std::string& file_;
    const FillGame* game_;
    FillResult& out_;
    std::vector<Span> spans_;
    bool inserted_ = false;
    std::set<const toml::node*> replaced_;  // a shared bytes is replaced once
};

// `key_value` as the table's last key: inside an inline table's braces, else
// on a line of its own after the table's last key.
void Filler::add_key(const toml::table& table, const std::string& key_value) {
    if (table.is_inline()) {
        const auto& end = table.source().end;
        const auto number = static_cast<uint32_t>(end.line);
        const std::string& line = edit_.line(number);
        const size_t close = line.rfind('}', byte_of(line, end.column));
        if (close == std::string::npos || close == 0) return;
        const size_t before = line.find_last_not_of(" \t", close - 1);
        const bool empty = line[before] == '{';
        spans_.push_back({number, before + 1, number, close, (empty ? " " : ", ") + key_value + " "});
        return;
    }
    std::optional<Key> last;
    for (const auto& [key, node] : table) {
        if (node.is_table() && !node.as_table()->is_inline()) continue;  // a table of its own, elsewhere
        const Key k{&key, &node, &table};
        if (!last || k.line() > last->line()) last = k;
    }
    if (last) {
        insert_after(static_cast<uint32_t>(last->node->source().end.line), lead(*last) + key_value);
    } else {
        insert_after(static_cast<uint32_t>(table.source().begin.line), key_value);
    }
}

// `key_value` in front of `key`, in its table.
void Filler::add_before(const Key& key, const std::string& key_value) {
    const auto& begin = key.key->source().begin;
    const auto number = static_cast<uint32_t>(begin.line);
    if (key.table->is_inline()) {
        const size_t at = byte_of(edit_.line(number), begin.column);
        spans_.push_back({number, at, number, at, key_value + ", "});
    } else {
        insert_after(number - 1, lead(key) + key_value);
    }
}

void Filler::replace_bytes(const std::string& symbol, const Key& bytes, const Pattern& pattern) {
    if (!replaced_.insert(bytes.node).second) return;
    const auto& begin = bytes.key->source().begin;
    const auto& end = bytes.node->source().end;
    const auto first = static_cast<uint32_t>(begin.line), last = static_cast<uint32_t>(end.line);
    const std::string sha256 = "sha256 = \"" + digest_of(pattern) + "\"";
    const std::string size = "size = " + std::to_string(pattern.bytes.size());
    const std::string any = any_list(pattern);
    std::string text = sha256;
    if (bytes.table->is_inline()) {
        text += ", " + size + (any.empty() ? "" : ", any = " + any);
    } else {
        const std::string before = lead(bytes);
        insert_after(first, before + size);
        if (!any.empty()) insert_after(first, before + "any = " + any);
    }
    spans_.push_back({first, byte_of(edit_.line(first), begin.column), last, byte_of(edit_.line(last), end.column), text});
    note(bytes.line(), "symbol " + symbol + ": bytes written as sha256" + (any.empty() ? " and size" : ", size and any"));
}

// `size` bytes of eu4.exe at `rva`, with the offsets `any` lists as "??";
// nullopt when they lie outside the image or `any` is not a list of offsets in them.
std::optional<Pattern> Filler::read_game(uint32_t rva, size_t size, const toml::node* any) {
    Pattern p;
    p.bytes.resize(size);
    p.mask.assign(size, 0xFF);
    if (size == 0 || !game_->reader->read(rva, p.bytes.data(), size)) return std::nullopt;
    if (any == nullptr) return p;
    const auto* list = any->as_array();
    if (list == nullptr) return std::nullopt;
    for (const auto& item : *list) {
        const auto offset = item.value_exact<int64_t>();
        if (!offset || *offset < 0 || *offset >= static_cast<int64_t>(size)) return std::nullopt;
        p.mask[static_cast<size_t>(*offset)] = 0;
    }
    return p;
}

// The exe's build: a placement with rva and size but neither bytes nor
// sha256 gets the sha256 of eu4.exe's bytes; one with sha256 has its bytes
// read for the values when they match it.
void Filler::fill_from_game(const std::string& symbol, Placement& p, size_t placements) {
    if (!p.rva_value || !p.size || p.bytes) return;
    const auto size = u32_of(p.size->node);
    if (!size || *size == 0 || *size > 65536) return;  // the check reports it
    const std::optional<Pattern> read = read_game(*p.rva_value, *size, p.any ? p.any->node : nullptr);
    const std::string where = "symbol " + symbol + (placements > 1 ? " (build " + p.build + ")" : "");
    if (p.sha256) {
        const auto* given = p.sha256->node->as_string();
        if (read && given != nullptr && same_digest(given->get(), digest_of(*read))) p.known = read;
        return;
    }
    if (!read) {
        problem(p.size->line(), where + ": " + std::to_string(*size) + " bytes at rva " + hex(*p.rva_value) +
                                    " lie outside " + game_->exe_name + ", or any is not a list of offsets in them");
        return;
    }
    const std::string sha256 = "sha256 = \"" + digest_of(*read) + "\"";
    if (p.size->table == p.own || placements == 1) {
        add_before(*p.size, sha256);
    } else if (p.own != nullptr) {
        add_key(*p.own, sha256);
    } else {
        problem(p.size->line(), where + ": size is given for every build, so the sha256 of " + p.build +
                                    " alone has no place; give size in build.\"" + p.build + "\"");
        return;
    }
    p.known = read;
    note(p.size->line(), where + ": sha256 of " + std::to_string(*size) + " bytes at rva " + hex(*p.rva_value) + " read from " +
                             game_->exe_name);
}

void Filler::fill_values(const std::string& symbol, const toml::table& table, std::vector<Placement>& placements) {
    const auto* values = table.get_as<toml::table>("values");
    if (values == nullptr) return;
    for (const auto& [name, node] : *values) {
        const auto* value = node.as_table();
        if (value == nullptr || value->contains("is")) continue;
        const auto at = u32_of(value->get("at"));
        const auto size = u32_of(value->get("size"));
        const auto rip = u32_of(value->get("rip_relative"));
        if (!at || size.has_value() == rip.has_value()) continue;
        const uint32_t span = rip ? 4 : *size;
        if (span != 1 && span != 2 && span != 4 && span != 8) continue;
        std::optional<uint64_t> number;
        bool known = true;
        for (const Placement& p : placements) {
            if (!p.known || *at > p.known->bytes.size() || span > p.known->bytes.size() - *at) {
                known = false;
                break;
            }
            uint64_t raw = 0;
            for (uint32_t i = 0; i < span; ++i) {
                if (p.known->mask[*at + i] == 0) known = false;
                raw |= static_cast<uint64_t>(p.known->bytes[*at + i]) << (8 * i);
            }
            if (!known) break;
            uint64_t here = raw;
            if (rip) {
                if (!p.rva_value) {
                    known = false;
                    break;
                }
                const int64_t target = static_cast<int64_t>(*p.rva_value) + *rip + static_cast<int32_t>(static_cast<uint32_t>(raw));
                if (target < 0 || target > 0xFFFFFFFFll) {
                    known = false;
                    break;
                }
                here = static_cast<uint64_t>(target);
            }
            if (number && *number != here) {
                known = false;
                break;
            }
            number = here;
        }
        if (!known || !number) continue;
        // TOML integers are signed 64-bit: 2^63 or more is a string (anvil#545).
        const std::string text = *number < (1ull << 63) ? hex(*number) : "\"" + hex(*number) + "\"";
        add_key(*value, "is = " + text);
        note(static_cast<uint32_t>(name.source().begin.line),
             "symbol " + symbol + ": values." + std::string(name.str()) + ".is = " + text +
                 (placements.size() > 1 ? ", the same in every build" : ""));
    }
}

void Filler::symbol(const std::string& name, const toml::table& table, const std::vector<std::string>& builds) {
    std::set<std::string> absent;
    if (const auto* list = table.get_as<toml::array>("absent")) {
        for (const auto& item : *list) {
            if (const auto* id = item.as_string()) absent.insert(id->get());
        }
    }
    const auto* per_build = table.get_as<toml::table>("build");
    std::vector<Placement> placements;
    for (const std::string& id : builds) {
        if (absent.contains(id)) continue;
        Placement p;
        p.build = id;
        p.own = per_build != nullptr ? per_build->get_as<toml::table>(id) : nullptr;
        const auto pick = [&](std::string_view key) {
            auto own = key_in(p.own, key);
            return own ? own : key_in(&table, key);
        };
        p.rva = pick("rva");
        p.bytes = pick("bytes");
        p.sha256 = pick("sha256");
        p.size = pick("size");
        p.any = pick("any");
        if (p.rva) p.rva_value = u32_of(p.rva->node);
        placements.push_back(std::move(p));
    }
    const bool reads_game = game_ != nullptr && game_->reader != nullptr;
    for (Placement& p : placements) {
        const bool exe_build = reads_game && p.build == game_->build;
        if (p.bytes) {
            const auto* text = p.bytes->node->as_string();
            std::optional<Pattern> pattern = text != nullptr ? pattern_of(text->get()) : std::nullopt;
            if (!pattern || p.sha256 || p.size || p.any) continue;  // the check reports it
            if (exe_build && p.rva_value) {
                Pattern read;
                read.bytes.resize(pattern->bytes.size());
                if (!game_->reader->read(*p.rva_value, read.bytes.data(), read.bytes.size())) {
                    problem(p.bytes->line(), "symbol " + name + ": its bytes at rva " + hex(*p.rva_value) + " lie outside " +
                                                 game_->exe_name);
                    continue;
                }
                for (size_t i = 0; i < read.bytes.size(); ++i) {
                    if ((read.bytes[i] & pattern->mask[i]) == pattern->bytes[i]) continue;
                    problem(p.bytes->line(), "symbol " + name + ": bytes differ from " + game_->exe_name + " at rva " +
                                                 hex(*p.rva_value) + " +" + hex(i) +
                                                 ", so they stay as they are; fix the bytes or the rva");
                    pattern.reset();
                    break;
                }
                if (!pattern) continue;
            }
            replace_bytes(name, *p.bytes, *pattern);
            p.known = std::move(pattern);
        } else if (exe_build) {
            fill_from_game(name, p, placements.size());
        } else if (p.size && !p.sha256) {
            note(p.size->line(), "symbol " + name + (placements.size() > 1 ? " (build " + p.build + ")" : "") +
                                     ": size without sha256 stays; --fill reads the sha256 with --exe and that build's eu4.exe");
        }
    }
    fill_values(name, table, placements);
}

std::string Filler::text() {
    std::sort(spans_.begin(), spans_.end(), [](const Span& a, const Span& b) {
        return a.first_line != b.first_line ? a.first_line > b.first_line : a.first_byte > b.first_byte;
    });
    for (const Span& s : spans_) {
        std::string& first = edit_.line(s.first_line);
        const std::string rest = edit_.line(s.last_line).substr(std::min(s.last_byte, edit_.line(s.last_line).size()));
        first = first.substr(0, s.first_byte) + s.text + rest;
        for (uint32_t number = s.first_line + 1; number <= s.last_line; ++number) edit_.drop(number);
    }
    return edit_.text();
}

}  // namespace

FillResult fill_symbols(const std::string& text, const std::string& file, const FillGame* game) {
    FillResult out;
    out.text = text;
    toml::table root;
    try {
        root = toml::parse(text);
    } catch (const toml::parse_error&) {
        return out;  // the check reports it
    }
    std::vector<std::string> builds;
    if (const auto* build = root.get_as<std::string>("build")) {
        builds.push_back(build->get());
    } else if (const auto* list = root.get_as<toml::array>("builds")) {
        for (const auto& item : *list) {
            if (const auto* id = item.as_string()) builds.push_back(id->get());
        }
    }
    const auto* symbols = root.get_as<toml::table>("symbol");
    if (builds.empty() || symbols == nullptr) return out;
    if (game != nullptr && std::find(builds.begin(), builds.end(), game->build) == builds.end()) {
        out.notes.push_back({file, 0, "declares no build " + game->build + " (" + game->exe_name + "): nothing is read from it"});
        game = nullptr;
    }
    Filler filler(text, file, game, out);
    // In file order, so the notes read from the top.
    std::vector<std::pair<const toml::key*, const toml::table*>> ordered;
    for (const auto& [name, node] : *symbols) {
        if (const auto* table = node.as_table()) ordered.emplace_back(&name, table);
    }
    std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) {
        const auto& x = a.first->source().begin;
        const auto& y = b.first->source().begin;
        return x.line != y.line ? x.line < y.line : x.column < y.column;
    });
    for (const auto& [name, table] : ordered) filler.symbol(std::string(name->str()), *table, builds);
    if (!out.problems.empty()) {
        out.notes.clear();
        return out;
    }
    if (!filler.edited()) return out;
    out.text = filler.text();
    out.changed = out.text != text;
    return out;
}

}  // namespace anvil::cli
