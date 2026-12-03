#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace anvil::cli {

// Line edits of symbols.toml (anvil port, anvil check --fill): everything they
// do not touch stays as it was, comments and layout included. Lines are
// 1-based, as toml++ counts them, and so are its columns, which count bytes on
// the ASCII lines that hold keys and values.
class TextEdit {
public:
    explicit TextEdit(const std::string& text) {
        eol_ = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
        size_t at = 0;
        while (at <= text.size()) {
            size_t end = text.find('\n', at);
            if (end == std::string::npos) end = text.size();
            std::string line = text.substr(at, end - at);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines_.push_back(std::move(line));
            at = end + 1;
        }
        after_.resize(lines_.size() + 1);
        dropped_.resize(lines_.size() + 1);
    }

    std::string& line(uint32_t number) { return lines_[number - 1]; }
    uint32_t lines() const { return static_cast<uint32_t>(lines_.size()); }
    void insert_after(uint32_t number, const std::string& text) { after_[number].push_back(text); }
    void drop(uint32_t number) { dropped_[number] = true; }
    const std::string& eol() const { return eol_; }

    // The last line of the table whose header is at `header`, before the next header.
    uint32_t end_of_table(uint32_t header) const {
        uint32_t last = header;
        for (uint32_t number = header + 1; number <= lines_.size(); ++number) {
            const std::string& text = lines_[number - 1];
            const size_t start = text.find_first_not_of(" \t");
            if (start == std::string::npos || text[start] == '#') continue;
            if (text[start] == '[') break;
            last = number;
        }
        return last;
    }

    std::string text() const {
        std::vector<std::string> out;
        for (uint32_t number = 1; number <= lines_.size(); ++number) {
            if (!dropped_[number]) out.push_back(lines_[number - 1]);
            out.insert(out.end(), after_[number].begin(), after_[number].end());
        }
        std::string joined;
        for (size_t i = 0; i < out.size(); ++i) joined += (i == 0 ? "" : eol_) + out[i];
        return joined;
    }

private:
    std::vector<std::string> lines_;
    std::vector<std::vector<std::string>> after_;
    std::vector<bool> dropped_;
    std::string eol_;
};

// Where a line's TOML ends, before its comment and trailing spaces; 0 when it has none.
inline size_t code_end(const std::string& line) {
    const std::string code = line.substr(0, line.find('#'));
    const size_t last = code.find_last_not_of(" \t");
    return last == std::string::npos ? 0 : last + 1;
}

}  // namespace anvil::cli
