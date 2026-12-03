#include "team_list.hpp"

#include "core/log_line.hpp"
#include "i18n/translate.hpp"

#include <windows.h>

#include <cstdio>
#include <string>

namespace anvil::manager {

namespace fs = std::filesystem;
using i18n::tr;
using i18n::trf;

namespace {

const char* consent_words(TeamListConsent consent) {
    switch (consent) {
    case TeamListConsent::ReleaseCheck: return "release check";
    case TeamListConsent::GetCurrentList: return "Get the current list";
    case TeamListConsent::OptIn: return "Approve from the team's list";
    case TeamListConsent::TurnOn: return "Approve from the team's list, turned on";
    }
    return "?";
}

std::string two(int n) {
    char text[8];
    std::snprintf(text, sizeof(text), "%02d", n);
    return text;
}

std::string clock_text(const LocalTime& t) { return two(t.hour) + ":" + two(t.minute); }

}  // namespace

bool approves(TeamListConsent consent) { return consent == TeamListConsent::OptIn || consent == TeamListConsent::TurnOn; }

TeamListTaken take_team_list(const TeamListFetch& fetch, TeamListConsent consent, trusted::Copies& copies, int64_t seen) {
    TeamListTaken out;
    std::string line = "team's list: GET ";
    line += trusted::catalog_fetch_url(trusted::CatalogFile::Trusted);
    line += " (";
    line += consent_words(consent);
    line += ") -> ";
    if (!fetch.body) {
        out.error = fetch.error;
        out.level = ANVIL_LOG_WARNING;
        line += "no list (" + (fetch.english_error.empty() ? fetch.error : fetch.english_error) +
                "); the copy in use stays";
        out.log = std::move(line);
        return out;
    }
    // Only the opt-in's list approves; the release check's shows and warns.
    const trusted::ParseResult parsed = copies.offer_download(
        *fetch.body, approves(consent) ? trusted::Copies::Consent::OptIn : trusted::Copies::Consent::ReleaseCheck, seen);
    if (!parsed.list) {
        out.error = parsed.error;
        out.signature_refused = parsed.signature != trusted::Refusal::None;
        out.level = ANVIL_LOG_WARNING;
        line += "200, " + (out.signature_refused ? parsed.signature_log : "refused: " + parsed.error) +
                "; the copy in use stays";
        out.log = std::move(line);
        return out;
    }
    out.sequence = parsed.sequence;
    size_t versions = 0;
    for (const trusted::ListedPlugin& plugin : parsed.list->plugins) versions += plugin.versions.size();
    out.replaced = true;
    line += "200, " + std::to_string(versions) + " versions of " + std::to_string(parsed.list->plugins.size()) +
            " plugins, " + std::to_string(parsed.list->blocked.size()) + " blocked; " +
            (approves(consent) ? "it approves listed versions" : "it shows and warns, approves nothing") + "; " +
            parsed.signature_log;
    out.log = std::move(line);
    return out;
}

std::string team_list_not_requested_log(std::string_view manager_version) {
    std::string line = "team's list: not requested at start (the release check is off); using the copy that came with "
                       "Anvil Manager ";
    line += manager_version;
    return line;
}

TeamListLine team_list_line(const TeamListState& state, const LocalTime& now, std::string_view anvil_version) {
    TeamListLine out;
    if (state.signature_refused) {
        out.text = tr("The team's list didn't pass Anvil's signature check, so it approved nothing.");
        out.warning = true;
        return out;
    }
    if (state.fetched_at) {
        const LocalTime& at = *state.fetched_at;
        if (at.year == now.year && at.month == now.month && at.day == now.day) {
            out.text = trf("The team's list: from GitHub, today {0}.", {clock_text(at)});
        } else {
            const std::string when = std::to_string(at.year) + "-" + two(at.month) + "-" + two(at.day) + " " + clock_text(at);
            out.text = trf("The team's list: from GitHub, {0}.", {when});
        }
        return out;
    }
    if (!state.error.empty()) {
        out.text = trf("The team's list: couldn't download it ({0}). Using the copy from Anvil {1}.", {state.error, anvil_version});
        out.warning = true;
        return out;
    }
    out.text = trf("The team's list: the copy that came with Anvil {0}.", {anvil_version});
    return out;
}

std::string manager_log_line(AnvilLogLevel level, double ms, std::string_view message) {
    char prefix[64];
    std::snprintf(prefix, sizeof(prefix), "[%9.1f ms] %s [manager] ", ms, log_level_word(level));
    std::string line = prefix;
    line += message;
    line += "\r\n";
    return line;
}

void FolderLog::add(std::string line) {
    if (held_.size() >= kMaxHeld) held_.erase(held_.begin());
    held_.push_back(std::move(line));
}

void FolderLog::flush(const fs::path& game, bool hold) {
    if (held_.empty() || hold || game.empty()) return;
    std::error_code ec;
    if (!fs::is_directory(game / "anvil", ec)) {
        held_.clear();  // no install: nothing to log to, and the folder is not created
        return;
    }
    const fs::path file = game / "anvil" / "anvil.log";
    size_t written = 0;
    for (const std::string& line : held_) {
        // Open, append, close: the game's core owns the file, and rotates it at its start.
        const HANDLE handle = CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                          nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) break;
        DWORD done = 0;
        const BOOL ok = WriteFile(handle, line.data(), static_cast<DWORD>(line.size()), &done, nullptr);
        CloseHandle(handle);
        if (!ok || done != line.size()) break;
        ++written;
    }
    held_.erase(held_.begin(), held_.begin() + static_cast<std::ptrdiff_t>(written));
}

std::optional<trusted::Withdrawal> withdrawn_pin(std::string_view id, std::string_view version, std::string_view zip_sha256,
                                                 const trusted::List& list) {
    for (const trusted::ListedPlugin& p : list.plugins) {
        if (p.game != trusted::kGame) continue;
        for (const trusted::ListedVersion& v : p.versions) {
            if (!v.withdrawn) continue;
            const bool same_zip = !zip_sha256.empty() && v.zip_sha256 == zip_sha256;
            if (same_zip || (p.id == id && v.version == version)) return v.withdrawn;
        }
    }
    return std::nullopt;
}

std::string withdrawn_pin_text(trusted::WithdrawalKind kind) {
    switch (kind) {
    case trusted::WithdrawalKind::Security:
        return tr("The Anvil team withdrew this version (security problem). A newer list probably has a fixed one.");
    case trusted::WithdrawalKind::Crash:
        return tr("The Anvil team withdrew this version (crashes the game). A newer list probably has a fixed one.");
    case trusted::WithdrawalKind::Gameplay:
        return tr("The Anvil team withdrew this version (breaks the game). A newer list probably has a fixed one.");
    case trusted::WithdrawalKind::Other: break;
    }
    return tr("The Anvil team withdrew this version. A newer list probably has a fixed one.");
}

std::string pinned_hash_refusal(std::string_view folder_hash, const trusted::List& list) {
    if (folder_hash.empty()) return {};
    if (list.blocked_hash(folder_hash) != nullptr) return tr("The Anvil team knows this plugin to be harmful.");
    if (const trusted::Withdrawal* w = list.withdrawn(folder_hash)) return withdrawn_pin_text(w->kind);
    return {};
}

}  // namespace anvil::manager
