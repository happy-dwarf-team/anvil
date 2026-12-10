#include "updates.hpp"

#include "i18n/translate.hpp"
#include "net/release_check.hpp"

#include <cstdio>

namespace overlay {

using anvil::i18n::tr;
using anvil::i18n::trf;
using anvil::update::Updates;

namespace {

std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) text.remove_suffix(1);
    return text;
}

// "12.3" below 10 MB, else whole megabytes.
std::string megabytes(uint64_t bytes) {
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    char text[32];
    std::snprintf(text, sizeof text, mb < 10.0 ? "%.1f" : "%.0f", mb);
    return text;
}

// The player's five steps (the Manager's card, design §15): the core's seven,
// with staging, the loader and the switch as one.
constexpr int kSteps = 5;
int step_index(uint32_t step) { return step >= ANVIL_UPDATE_STEP_STAGE ? 4 : static_cast<int>(step); }

std::string step_name(uint32_t step, const std::string& version) {
    switch (step) {
    case ANVIL_UPDATE_STEP_DOWNLOAD: return tr("Download");
    case ANVIL_UPDATE_STEP_VERIFY: return tr("Check the download");
    case ANVIL_UPDATE_STEP_UNPACK: return tr("Unpack");
    case ANVIL_UPDATE_STEP_VERIFY_MANIFEST: return tr("Check every file");
    default: return trf("Switch to {0} for the next start", {version});
    }
}

// The loader and the switch run to their end once started (anvil::update::run).
bool can_cancel(uint32_t step) { return step < ANVIL_UPDATE_STEP_LOADER; }

NoticeAction action(NoticeAction::Type type, std::string label) { return {type, {}, std::move(label), {}}; }

void add_notes(Notice& n, const std::vector<std::string>& notes) {
    for (const std::string& line : notes) n.lines.push_back("\xE2\x80\xA2 " + line);  // "• "
}

Notice failed_notice(const AnvilUpdateStatus& s) {
    Notice n;
    n.id = "update";
    n.kind = NoticeKind::Warning;
    const std::string version = s.latest;
    switch (s.error) {
    case ANVIL_UPDATE_ERROR_OFFLINE:
    case ANVIL_UPDATE_ERROR_DOWNLOAD_FAILED:
        n.title = tr("Can't reach the download");
        n.lines.push_back(tr("Check your connection, then try again."));
        n.actions.push_back(action(NoticeAction::Type::UpdateNow, tr("Try again")));
        break;
    case ANVIL_UPDATE_ERROR_HASH_MISMATCH:
    case ANVIL_UPDATE_ERROR_ZIP_REFUSED:
    case ANVIL_UPDATE_ERROR_MANIFEST_MISMATCH:
        n.title = tr("The download didn't match");
        n.lines.push_back(tr("It differs from the file the Anvil team checked, so Anvil deleted it."));
        n.actions.push_back(action(NoticeAction::Type::UpdateNow, tr("Try again")));
        break;
    case ANVIL_UPDATE_ERROR_PIN_INVALID:
    case ANVIL_UPDATE_ERROR_PIN_UNSIGNED:
        n.title = tr("The Anvil team's release list can't be read");
        n.lines.push_back(tr("It failed its checks, so nothing was downloaded."));
        break;
    case ANVIL_UPDATE_ERROR_WRITE_DENIED:
        // Nothing is elevated in the game (ADR 0026 point 16): the Manager asks Windows.
        n.title = trf("Anvil {0} couldn't be installed", {version});
        n.lines.push_back(tr("Windows didn't let Anvil write to the game folder"));
        n.lines.push_back(tr("The game is in a protected folder, such as Program Files."));
        n.weak_lines.push_back(tr("It asks for administrator rights to finish."));
        n.actions.push_back(action(NoticeAction::Type::OpenManager, tr("Open Anvil Manager")));
        n.actions.push_back(action(NoticeAction::Type::Close, tr("Not now")));
        n.until_closed = true;
        return n;
    case ANVIL_UPDATE_ERROR_CANCELLED:
        n.kind = NoticeKind::Info;
        n.title = tr("Update cancelled");
        n.lines.push_back(trf("Nothing changed. The game starts with Anvil {0}.", {s.installed}));
        if (s.latest[0] != '\0') n.actions.push_back(action(NoticeAction::Type::UpdateNow, tr("Update now")));
        return n;
    case ANVIL_UPDATE_ERROR_DISK_FULL:
        n.title = trf("Anvil {0} couldn't be installed", {version});
        n.lines.push_back(tr("The disk of the game folder is full."));
        n.lines.push_back(tr("Nothing changed."));
        n.actions.push_back(action(NoticeAction::Type::UpdateNow, tr("Try again")));
        break;
    default:
        n.title = trf("Anvil {0} couldn't be installed", {version});
        n.lines.push_back(tr("Nothing changed."));
        break;
    }
    // What Anvil saw, in English, for an issue (the log has it too).
    if (s.message[0] != '\0') n.actions.push_back({NoticeAction::Type::CopyLink, {}, tr("Copy a problem report"), s.message});
    return n;
}

}  // namespace

Notice plugin_update_notice(const AnvilUpdatePlugin& p) {
    Notice n;
    n.id = std::string("plugin-update:") + p.id;
    n.kind = NoticeKind::Info;
    const std::string name = p.name[0] != '\0' ? p.name : p.id;
    const std::string version = p.version;
    NoticeAction stage{NoticeAction::Type::StagePlugin, p.id, tr("Update at the next start"), {}};
    switch (p.state) {
    case ANVIL_UPDATE_PLUGIN_STAGING:
        n.title = trf("Downloading {0} {1}", {name, version});
        n.lines.push_back(trf("{0} of {1} MB", {megabytes(p.done), megabytes(p.total)}));
        if (p.total > 0) n.progress = static_cast<float>(static_cast<double>(p.done) / static_cast<double>(p.total));
        n.actions.push_back(action(NoticeAction::Type::UpdateCancel, tr("Cancel")));
        n.until_closed = true;
        return n;
    case ANVIL_UPDATE_PLUGIN_STAGED:
        n.title = trf("{0} {1} comes in at the next start", {name, version});
        n.lines.push_back(tr("This game keeps the version it loaded."));
        return n;
    case ANVIL_UPDATE_PLUGIN_FAILED:
        n.kind = NoticeKind::Warning;
        n.title = trf("{0} {1} couldn't be downloaded", {name, version});
        switch (p.error) {
        case ANVIL_UPDATE_ERROR_OFFLINE:
        case ANVIL_UPDATE_ERROR_DOWNLOAD_FAILED: n.lines.push_back(tr("Check your connection, then try again.")); break;
        case ANVIL_UPDATE_ERROR_HASH_MISMATCH:
        case ANVIL_UPDATE_ERROR_ZIP_REFUSED:
        case ANVIL_UPDATE_ERROR_MANIFEST_MISMATCH:
            n.lines.push_back(tr("It differs from the file the Anvil team checked, so Anvil deleted it."));
            break;
        case ANVIL_UPDATE_ERROR_WRITE_DENIED: n.lines.push_back(tr("Windows didn't let Anvil write to the game folder")); break;
        case ANVIL_UPDATE_ERROR_DISK_FULL: n.lines.push_back(tr("The disk of the game folder is full.")); break;
        default: n.lines.push_back(tr("Nothing changed.")); break;
        }
        stage.label = tr("Try again");
        n.actions.push_back(std::move(stage));
        if (p.message[0] != '\0') n.actions.push_back({NoticeAction::Type::CopyLink, {}, tr("Copy a problem report"), p.message});
        return n;
    default:
        break;
    }
    n.title = trf("{0} {1} is out", {name, version});
    n.lines.push_back(trf("You have {0}. The update comes in at the next start; this game keeps the version it loaded.",
                          {p.installed}));
    if (p.affects_gameplay != 0) {
        n.lines.push_back(tr("It changes the game: everyone in a multiplayer game needs the same version."));
    }
    n.actions.push_back(std::move(stage));
    n.actions.push_back(action(NoticeAction::Type::Close, tr("Not now")));
    n.until_closed = true;
    return n;
}

std::optional<Updates> toml_updates(std::string_view text) {
    while (!text.empty()) {
        const size_t end = text.find('\n');
        const std::string_view line = trim(text.substr(0, end));
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (!line.empty() && line.front() == '[') break;  // a table: past the top-level keys
        const size_t equals = line.find('=');
        if (equals == std::string_view::npos || trim(line.substr(0, equals)) != "updates") continue;
        std::string_view value = trim(line.substr(equals + 1));
        if (value.size() < 2 || value.front() != '"') return std::nullopt;
        value.remove_prefix(1);
        const size_t quote = value.find('"');
        if (quote == std::string_view::npos) return std::nullopt;
        return anvil::update::parse_updates(value.substr(0, quote));
    }
    return std::nullopt;
}

Updates effective_updates(UpdatesOption updates, std::string_view release_check, std::string_view manager_toml) {
    switch (updates) {
    case UpdatesOption::Off: return Updates::Off;
    case UpdatesOption::Notify: return Updates::Notify;
    case UpdatesOption::Auto: return Updates::Auto;
    case UpdatesOption::Ask: break;
    }
    // The Manager's own `updates` counts once neither of the overlay's options says.
    std::optional<std::string_view> manager;
    const std::optional<Updates> manager_value = toml_updates(manager_toml);
    if (manager_value && *manager_value != Updates::Ask) manager = anvil::update::updates_name(*manager_value);
    const Updates overlay = anvil::update::read_updates(std::nullopt, release_check, std::nullopt);
    if (overlay != Updates::Ask) return overlay;
    return anvil::update::read_updates(manager, std::nullopt, anvil::net::manager_release_answer(manager_toml));
}

Notice updates_question(bool auto_available) {
    Notice n;
    n.id = "update-question";
    n.kind = NoticeKind::Info;
    n.until_closed = true;
    n.title = tr("How should Anvil update?");
    const auto option = [&n](NoticeAction::Type type, std::string label, std::string sentence) {
        NoticeRow row;
        row.icon = NoticeRow::Icon::None;
        row.strong = label;
        row.weak = std::move(sentence);
        n.rows.push_back(std::move(row));
        n.actions.push_back(action(type, std::move(label)));
    };
    if (auto_available) {
        option(NoticeAction::Type::UpdatesAuto, tr("Update automatically"),
               tr("Anvil downloads and installs updates by itself and tells you. They start at the next game start."));
    }
    option(NoticeAction::Type::UpdatesNotify, tr("Only tell me"),
           tr("Anvil checks once per start and tells you. It downloads only when you click."));
    option(NoticeAction::Type::UpdatesOff, tr("Never check"), tr("Anvil never checks. Nothing goes online for updates."));
    n.weak_lines.push_back(tr("One choice counts for the game and Anvil Manager."));
    n.weak_lines.push_back(tr("You can change it later in the settings."));
    return n;
}

Notice update_cancelled_notice(const AnvilUpdateStatus& status) {
    AnvilUpdateStatus cancelled = status;
    cancelled.error = ANVIL_UPDATE_ERROR_CANCELLED;
    return failed_notice(cancelled);
}

std::optional<float> update_progress(const AnvilUpdateStatus& s) {
    if (s.phase != ANVIL_UPDATE_RUNNING) return std::nullopt;
    float within = 0.0f;
    if (s.step == ANVIL_UPDATE_STEP_DOWNLOAD || s.step == ANVIL_UPDATE_STEP_UNPACK) {
        if (s.total > 0) within = static_cast<float>(static_cast<double>(s.done < s.total ? s.done : s.total) / static_cast<double>(s.total));
    }
    return (static_cast<float>(step_index(s.step)) + within) / static_cast<float>(kSteps);
}

std::optional<Notice> update_notice(const AnvilUpdateStatus& s, const std::vector<std::string>& notes, bool offer_closed) {
    const std::string latest = s.latest;
    // A version the player tries again after a rollback has the rollback's notice.
    if (s.rolled_back_from[0] != '\0' && std::string_view(s.staged) == s.rolled_back_from) return std::nullopt;
    Notice n;
    n.id = "update";
    n.kind = NoticeKind::Info;
    switch (s.phase) {
    case ANVIL_UPDATE_NEWER:
        if (offer_closed) return std::nullopt;
        n.title = trf("Anvil {0} is out", {latest});
        n.lines.push_back(s.pin_signed != 0 ? trf("You have {0}. The Anvil team checked and signed this release.", {s.running})
                                            : trf("You have {0}.", {s.running}));
        add_notes(n, notes);
        n.weak_lines.push_back(trf("It starts with the next game start. This game keeps {0}.", {s.running}));
        n.weak_lines.push_back(tr("In multiplayer, every player needs the same Anvil and plugins."));
        n.actions.push_back(action(NoticeAction::Type::UpdateNow, tr("Update now")));
        n.actions.push_back(action(NoticeAction::Type::Close, tr("Not now")));
        // Offering `auto` (ADR 0026 point 15): only while it can work, a signed pin in a build that knows the key.
        if (s.mode == ANVIL_UPDATE_MODE_NOTIFY && s.auto_available != 0 && s.pin_signed != 0) {
            n.actions.push_back(action(NoticeAction::Type::UpdatesAuto, tr("Update automatically from now on")));
        }
        return n;
    case ANVIL_UPDATE_RUNNING: {
        n.title = trf("Downloading Anvil {0}", {latest});
        const std::string step = trf("Step {0} of {1}", {std::to_string(step_index(s.step) + 1), std::to_string(kSteps)});
        std::string line = step + " \xC2\xB7 " + step_name(s.step, latest);  // " · "
        if (s.step == ANVIL_UPDATE_STEP_DOWNLOAD && s.total > 0) {
            line += " \xC2\xB7 " + trf("{0} of {1} MB", {megabytes(s.done), megabytes(s.total)});
        }
        n.lines.push_back(std::move(line));
        n.progress = update_progress(s);
        n.until_closed = true;
        if (can_cancel(s.step)) {
            n.weak_lines.push_back(tr("You can keep playing."));
            n.actions.push_back(action(NoticeAction::Type::UpdateCancel, tr("Cancel")));
        } else {
            n.weak_lines.push_back(tr("Finishing. It can't be cancelled now."));
        }
        return n;
    }
    case ANVIL_UPDATE_STAGED:
        n.title = trf("Anvil {0} is ready", {s.staged});
        n.lines.push_back(trf("It starts with the next game start. This game keeps {0}.", {s.running}));
        add_notes(n, notes);
        n.weak_lines.push_back(tr("In multiplayer, every player needs the same Anvil and plugins."));
        return n;
    case ANVIL_UPDATE_FAILED:
        // A check that found nothing to update fails quietly: anvil.log has it.
        if (s.latest[0] == '\0' && s.error != ANVIL_UPDATE_ERROR_PIN_INVALID && s.error != ANVIL_UPDATE_ERROR_PIN_UNSIGNED) {
            return std::nullopt;
        }
        return failed_notice(s);
    default: return std::nullopt;
    }
}

std::optional<Notice> rollback_notice(const AnvilUpdateStatus& s, std::string_view from_view, bool confirming) {
    const std::string from(from_view);
    if (from.empty()) return std::nullopt;
    Notice n;
    n.id = "rollback";
    n.until_closed = true;
    if (std::string_view(s.staged) == from) {
        // current.toml names `from` again, with the version this game runs as `previous`.
        n.kind = NoticeKind::Info;
        n.until_closed = false;
        n.title = trf("{0} at the next start", {"Anvil " + from});
        n.lines.push_back(trf("If it stops twice again, Anvil goes back to {0}.", {s.previous[0] != '\0' ? s.previous : s.running}));
        return n;
    }
    if (s.rolled_back_withdrawn != 0 && from == s.rolled_back_from) {
        // The team withdrew it (ADR 0026 point 17): not to be tried again.
        n.kind = NoticeKind::Warning;
        n.title = trf("Anvil went back to {0}", {s.installed});
        n.lines.push_back(trf("The Anvil team withdrew Anvil {0}, so Anvil {1} stays the one that starts.", {from, s.installed}));
        n.weak_lines.push_back(trf("{0} isn't offered again until a newer version is out.", {from}));
        return n;
    }
    if (confirming) {
        n.kind = NoticeKind::Info;
        n.title = trf("Try {0} at the next start?", {from});
        n.lines.push_back(trf("If it stops twice again, Anvil goes back to {0}.", {s.installed}));
        n.actions.push_back(action(NoticeAction::Type::RollbackRetry, tr("Try at the next start")));
        n.actions.push_back(action(NoticeAction::Type::RollbackBack, tr("Cancel")));
        return n;
    }
    n.kind = NoticeKind::Warning;
    n.title = trf("Anvil went back to {0}", {s.installed});
    n.lines.push_back(trf("{0} stopped twice before the main menu.", {from}));
    n.weak_lines.push_back(trf("{0} isn't offered again until a newer version is out.", {from}));
    n.actions.push_back(action(NoticeAction::Type::RollbackAsk, trf("Try {0} again", {from})));
    n.actions.push_back(action(NoticeAction::Type::OpenPanel, tr("Open the crash report")));
    return n;
}

std::optional<Notice> rollback_off_notice(const AnvilUpdateStatus& s) {
    if (s.rollback_off == 0 || s.previous[0] == '\0' || s.installed[0] == '\0') return std::nullopt;
    Notice n;
    n.id = "rollback-off";
    n.kind = NoticeKind::Info;
    n.title = tr("Anvil can't go back on its own here");
    n.lines.push_back(trf("Only an administrator can change this game folder, so if Anvil {0} fails to start twice, "
                          "Anvil doesn't go back to {1} by itself.",
                          {s.installed, s.previous}));
    n.weak_lines.push_back(trf("To go back, quit the game: Anvil Manager can then go back to {0} (Overview, Installation, "
                               "\"Go back to {0}\"), with administrator rights.",
                               {s.previous}));
    return n;
}

std::string updates_sentence(UpdatesOption option) {
    switch (option) {
    case UpdatesOption::Off: return tr("Anvil never checks. Nothing goes online for updates.");
    case UpdatesOption::Notify: return tr("Anvil checks once per start and tells you. It downloads only when you click.");
    case UpdatesOption::Auto:
        return tr("Anvil downloads and installs updates by itself and tells you. They start at the next game start.");
    case UpdatesOption::Ask: break;
    }
    return tr("Not chosen yet. Anvil asks at the next start.");
}

}  // namespace overlay
