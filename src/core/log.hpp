#pragma once

#include <anvil/anvil_plugin.h>

#include "core/log_line.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace anvil {

// Process-wide log. Lines are buffered in memory until open() is called with
// the log path (the previous log is rotated to *.prev.log); afterwards every
// line is appended and flushed. Thread-safe.
class Log {
public:
    static Log& instance();

    void open(const std::filesystem::path& file);
    void write(AnvilLogLevel level, std::string_view source, std::string_view message);
    // The same without waiting: false when another thread holds the log (at
    // process exit that thread may have been killed holding it).
    bool try_write(AnvilLogLevel level, std::string_view source, std::string_view message);
    void set_min_level(AnvilLogLevel level);
    bool is_open() const;
    // Every warning and error written so far (whatever the minimum level),
    // as "[source] message", at most kMaxWarnings: what the overlay lists as
    // the warnings of the start (design §15).
    static constexpr size_t kMaxWarnings = 256;
    std::vector<std::string> warnings() const;
    size_t warning_count() const;
    // warnings()[index] alone, without copying the others.
    std::optional<std::string> warning(size_t index) const;

private:
    Log() = default;
};

void log_info(std::string_view message);
void log_warning(std::string_view message);
void log_error(std::string_view message);
void log_debug(std::string_view message);

// A log message as it is written: UTF-8 as it came, and text that is not
// UTF-8 (the host's log asks for it, but a plugin may pass the game's own
// Windows-1252 text) read as Windows-1252, so that anvil.log and what the
// overlay and the Manager show of it are always UTF-8.
std::string log_text(std::string_view text);

std::string narrow(const std::wstring& text);
std::wstring widen(std::string_view text);

}  // namespace anvil
