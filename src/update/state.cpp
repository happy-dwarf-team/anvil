#include "update/state.hpp"

#include "update/files.hpp"

#include <array>
#include <utility>

namespace anvil::update {
namespace {

namespace fs = std::filesystem;

using Field = std::pair<const char*, std::string UpdateState::*>;
constexpr std::array<Field, 7> kFields = {{
    {"last_check", &UpdateState::last_check},
    {"latest", &UpdateState::latest},
    {"staged", &UpdateState::staged},
    {"loader_waiting", &UpdateState::loader_waiting},
    {"error", &UpdateState::error},
    {"declined", &UpdateState::declined},
    {"previous_before_switch", &UpdateState::previous_before_switch},
}};

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

// A TOML basic string as format_update_state writes it, followed only by a
// comment; nullopt otherwise.
std::optional<std::string> parse_string(std::string_view value) {
    if (value.empty() || value.front() != '"') return std::nullopt;
    std::string out;
    size_t i = 1;
    for (; i < value.size() && value[i] != '"'; ++i) {
        char c = value[i];
        if (c != '\\') {
            out += c;
            continue;
        }
        if (++i >= value.size()) return std::nullopt;
        switch (value[i]) {
        case '"': c = '"'; break;
        case '\\': c = '\\'; break;
        case 'n': c = '\n'; break;
        case 't': c = '\t'; break;
        case 'r': c = '\r'; break;
        case 'u': {
            if (i + 4 >= value.size()) return std::nullopt;
            unsigned code = 0;
            for (size_t j = 1; j <= 4; ++j) {
                const char h = value[i + j];
                code <<= 4;
                if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
                else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
                else return std::nullopt;
            }
            i += 4;
            if (code >= 0x80) return std::nullopt;  // the writer escapes control characters only
            c = static_cast<char>(code);
            break;
        }
        default: return std::nullopt;
        }
        out += c;
    }
    if (i >= value.size()) return std::nullopt;
    const std::string_view rest = trim(value.substr(i + 1));
    if (!rest.empty() && rest.front() != '#') return std::nullopt;
    return out;
}

std::string quote(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\t': out += "\\t"; break;
        case '\r': out += "\\r"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) {
                static constexpr char kHex[] = "0123456789ABCDEF";
                out += "\\u00";
                out += kHex[(c >> 4) & 0xf];
                out += kHex[c & 0xf];
            } else {
                out += c;
            }
        }
    }
    return out + "\"";
}

}  // namespace

fs::path update_state_file(const fs::path& anvil_dir) { return anvil_dir / "data" / "anvil" / "update-state.toml"; }

UpdateState parse_update_state(std::string_view text) {
    UpdateState state;
    bool schema_ok = false;
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    while (!text.empty()) {
        const size_t end = text.find('\n');
        const std::string_view line = trim(text.substr(0, end));
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (line.empty() || line.front() == '#') continue;
        const size_t equals = line.find('=');
        if (equals == std::string_view::npos) continue;
        const std::string_view key = trim(line.substr(0, equals));
        const std::string_view value = trim(line.substr(equals + 1));
        if (key == "schema") {
            schema_ok = trim(value.substr(0, value.find('#'))) == std::to_string(kUpdateStateSchema);
            continue;
        }
        for (const auto& [name, field] : kFields) {
            if (key != name) continue;
            if (const std::optional<std::string> parsed = parse_string(value)) state.*field = *parsed;
        }
    }
    return schema_ok ? state : UpdateState{};
}

std::string format_update_state(const UpdateState& state) {
    std::string out = "# Anvil's updater (ADR 0026): what it last saw and did. Written by Anvil.\n";
    out += "schema = " + std::to_string(kUpdateStateSchema) + "\n";
    for (const auto& [name, field] : kFields) out += std::string(name) + " = " + quote(state.*field) + "\n";
    return out;
}

UpdateState read_update_state(const fs::path& anvil_dir) {
    const std::optional<std::string> text = detail::read_file(update_state_file(anvil_dir), 64u << 10);
    return text ? parse_update_state(*text) : UpdateState{};
}

bool write_update_state(const fs::path& anvil_dir, const UpdateState& state, std::string& error) {
    const fs::path file = update_state_file(anvil_dir);
    if (const DWORD code = detail::write_file_atomic(file, format_update_state(state)); code != 0) {
        error = detail::with_code("cannot write " + detail::utf8(file), code);
        return false;
    }
    return true;
}

}  // namespace anvil::update
