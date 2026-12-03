#include "symbol_fingerprint.hpp"

#include "game_build.hpp"

#include <charconv>
#include <cstdio>
#include <cstring>

namespace anvil {
namespace {

constexpr std::string_view kPrefix = "anvil-symbols-1:";

std::string hex(uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof(text), "0x%llX", static_cast<unsigned long long>(value));
    return text;
}

// The constant of a value in one build: `is` for a digest, else from the
// declared bytes (values lie on fixed bytes, the parser makes sure).
std::optional<uint64_t> constant_in(const std::optional<uint32_t>& rva, const std::vector<uint8_t>& bytes,
                                    const std::string& sha256, const SymbolValue& v, std::string* error) {
    if (!sha256.empty()) return v.is;  // the bytes are only in the game: `is` states what they give
    const uint32_t width = v.rip_relative != 0 ? 4 : v.size;
    if (width == 0 || width > 8 || static_cast<size_t>(v.at) + width > bytes.size()) return std::nullopt;
    uint64_t raw = 0;
    std::memcpy(&raw, bytes.data() + v.at, width);
    if (v.rip_relative == 0) return raw;
    if (!rva) return std::nullopt;
    const int64_t target = static_cast<int64_t>(*rva) + v.rip_relative + static_cast<int32_t>(static_cast<uint32_t>(raw));
    if (target < 0 || target > 0xFFFFFFFFll) {
        if (error != nullptr) *error = "value " + v.name + " addresses rva " + std::to_string(target) + ", outside any image";
        return std::nullopt;
    }
    return static_cast<uint64_t>(target);
}

// Fixed words, so that renaming a kind in messages never changes a fingerprint.
const char* kind_word(SymbolKind kind) {
    switch (kind) {
    case SymbolKind::Function: return "function";
    case SymbolKind::Slot: return "slot";
    case SymbolKind::Data: return "data";
    case SymbolKind::Site: return "site";
    }
    return "site";
}

std::string short_text(std::string_view fingerprint) {
    // "anvil-symbols-1:<count>:<first 12 hex digits>…" for messages.
    const size_t last = fingerprint.rfind(':');
    if (last == std::string_view::npos || fingerprint.size() - last - 1 <= 12) return std::string(fingerprint);
    return std::string(fingerprint.substr(0, last + 13)) + "...";
}

}  // namespace

std::optional<uint64_t> value_constant(const Symbol& s, const SymbolValue& v, std::string* error) {
    if (s.placements.empty()) return constant_in(s.rva, s.bytes, s.sha256, v, error);
    std::optional<uint64_t> out;
    for (const auto& p : s.placements) {
        if (p.absent) continue;
        const auto c = constant_in(p.rva, p.bytes, p.sha256, v, error);
        if (!c || (out && *out != *c)) return std::nullopt;
        out = c;
    }
    return out;
}

std::string symbols_fingerprint(const std::vector<const Symbol*>& symbols) {
    // One line per symbol and per value, in declaration order. Names hold
    // [a-z0-9_] only, so the lines cannot run into each other.
    std::string text = "anvil-symbols 1\n";
    for (const Symbol* s : symbols) {
        text += "symbol " + s->name + " " + kind_word(s->kind) + "\n";
        for (const SymbolValue& v : s->values) {
            const auto constant = value_constant(*s, v);
            text += "value " + v.name + " " + (constant ? hex(*constant) : std::string("-")) + "\n";
        }
    }
    return std::string(kPrefix) + std::to_string(symbols.size()) + ":" + sha256_bytes(text.data(), text.size());
}

std::string symbols_fingerprint(const SymbolFile& file) {
    std::vector<const Symbol*> symbols;
    symbols.reserve(file.symbols.size());
    for (const Symbol& s : file.symbols) symbols.push_back(&s);
    return symbols_fingerprint(symbols);
}

FingerprintRead read_symbols_fingerprint(const PeImage& dll) {
    FingerprintRead out;
    std::string error;
    const auto rva = dll.find_export(kSymbolsFingerprintExport, error);
    if (!rva) {
        if (!error.empty()) {
            out.found = true;
            out.error = error;
        }
        return out;
    }
    out.found = true;
    std::string text;
    for (size_t i = 0; i < kSymbolsFingerprintMax; ++i) {
        char c = 0;
        if (!dll.reader().read(*rva + static_cast<uint32_t>(i), &c, 1)) {
            out.error = std::string("its export ") + kSymbolsFingerprintExport + " runs past the end of the DLL";
            return out;
        }
        if (c == '\0') {
            out.text = std::move(text);
            return out;
        }
        text.push_back(c);
    }
    out.error = std::string("its export ") + kSymbolsFingerprintExport + " has no end within " +
                std::to_string(kSymbolsFingerprintMax) + " bytes";
    return out;
}

std::optional<uint32_t> fingerprint_count(std::string_view text) {
    if (!text.starts_with(kPrefix)) return std::nullopt;
    text.remove_prefix(kPrefix.size());
    uint32_t count = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), count);
    if (ec != std::errc() || end == text.data() || end == text.data() + text.size() || *end != ':') return std::nullopt;
    return count;
}

std::string fingerprint_mismatch(std::string_view dll, std::string_view expected) {
    const auto dll_count = fingerprint_count(dll);
    const auto expected_count = fingerprint_count(expected);
    std::string out = "its DLL was built from another symbols.toml (the DLL's list: ";
    out += dll_count ? std::to_string(*dll_count) + " symbol(s), " : std::string();
    out += short_text(dll) + "; symbols.toml: ";
    out += expected_count ? std::to_string(*expected_count) + " symbol(s), " : std::string();
    out += short_text(expected) + "). Authors: run anvil gen on this symbols.toml and rebuild the DLL. Players: update the plugin";
    return out;
}

}  // namespace anvil
