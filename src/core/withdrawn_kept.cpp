#include "withdrawn_kept.hpp"

#include <fstream>
#include <sstream>

namespace anvil {

namespace {

bool is_hash(std::string_view text) {
    if (text.size() != 64) return false;
    for (const char c : text) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::string_view trimmed(std::string_view line) {
    while (!line.empty() && (line.front() == ' ' || line.front() == '\t' || line.front() == '\r')) line.remove_prefix(1);
    while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r')) line.remove_suffix(1);
    return line;
}

}  // namespace

std::filesystem::path withdrawn_kept_file(const std::filesystem::path& anvil_dir) {
    return anvil_dir / "data" / "anvil" / "withdrawn-kept.txt";
}

std::set<std::string, std::less<>> parse_withdrawn_kept(std::string_view text) {
    std::set<std::string, std::less<>> out;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        const std::string_view line = trimmed(text.substr(0, end));
        if (is_hash(line)) out.insert(lower(line));
        if (end == std::string_view::npos) break;
        text.remove_prefix(end + 1);
    }
    return out;
}

std::string format_withdrawn_kept(const std::set<std::string, std::less<>>& hashes) {
    std::string out;
    for (const std::string& hash : hashes) out += hash + "\n";
    return out;
}

std::set<std::string, std::less<>> read_withdrawn_kept(const std::filesystem::path& anvil_dir) {
    std::ifstream in(withdrawn_kept_file(anvil_dir), std::ios::binary);
    if (!in) return {};
    std::ostringstream text;
    // A few lines; anything past 1 MB is not a file this program wrote.
    text << in.rdbuf();
    std::string bytes = std::move(text).str();
    if (bytes.size() > (1u << 20)) bytes.resize(1u << 20);
    return parse_withdrawn_kept(bytes);
}

}  // namespace anvil
