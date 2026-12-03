#include "ui/team_list.hpp"

#include "i18n/translate.hpp"

#include <cstdio>
#include <utility>

namespace anvil::ui {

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

TeamListTaken take_team_list(const TeamListFetch& fetch, TeamListConsent consent, trusted::Copies& copies, std::int64_t seen) {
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
    } else if (const trusted::ParseResult parsed = copies.offer_download(
                   // Only the opt-in's list approves; the release check's shows and warns.
                   *fetch.body, approves(consent) ? trusted::Copies::Consent::OptIn : trusted::Copies::Consent::ReleaseCheck, seen);
               !parsed.list) {
        out.error = parsed.error;
        out.signature_refused = parsed.signature != trusted::Refusal::None;
        out.level = ANVIL_LOG_WARNING;
        line += "200, " + (out.signature_refused ? parsed.signature_log : "refused: " + parsed.error) + "; the copy in use stays";
    } else {
        out.sequence = parsed.sequence;
        std::size_t versions = 0;
        for (const trusted::ListedPlugin& plugin : parsed.list->plugins) versions += plugin.versions.size();
        out.replaced = true;
        line += "200, " + std::to_string(versions) + " versions of " + std::to_string(parsed.list->plugins.size()) +
                " plugins, " + std::to_string(parsed.list->blocked.size()) + " blocked; " +
                (approves(consent) ? "it approves listed versions" : "it shows and warns, approves nothing") + "; " +
                parsed.signature_log;
    }
    out.log = std::move(line);
    out.approved_nothing = approves(consent) && copies.approving() == nullptr;
    return out;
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

bool TeamListRequests::begin(TeamListConsent consent) {
    if (out) return false;
    out = consent;
    return true;
}

TeamListTaken TeamListRequests::finish(const TeamListFetch& fetch, trusted::Copies& copies, const LocalTime& now,
                                       std::int64_t seen) {
    const TeamListConsent consent = out.value_or(TeamListConsent::OptIn);
    out.reset();
    return take(fetch, consent, copies, now, seen);
}

TeamListTaken TeamListRequests::take(const TeamListFetch& fetch, TeamListConsent consent, trusted::Copies& copies,
                                     const LocalTime& now, std::int64_t seen) {
    TeamListTaken taken = take_team_list(fetch, consent, copies, seen);
    state.signature_refused = taken.signature_refused;
    if (taken.replaced) {
        state.error.clear();
        state.fetched_at = now;
    } else {
        state.error = taken.error;
    }
    if (approves(consent)) {
        // Offline, or a list that does not validate: plugins wait for the player (ADR 0016 point 18).
        optin_error = taken.approved_nothing ? (state.error.empty() ? fetch.error : state.error) : std::string();
    }
    return taken;
}

}  // namespace anvil::ui
