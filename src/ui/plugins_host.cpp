#include "ui/plugins_host.hpp"

#include "i18n/translate.hpp"
#include "ui/list_origin.hpp"

#include <utility>

namespace anvil::ui {

using i18n::tr;
using i18n::trf;

std::string mod_state_text(const ModEntry& m, bool in_game) {
    if (in_game) {
        if (m.approved_next) return tr("approved for the next start");
        if (m.revoked_next) return tr("revoked from the next start");
        switch (m.state) {
        case ModState::Approved: return m.loads ? tr("approved, loaded") : tr("approved");
        case ModState::UpdatePending:
            return m.loads ? trf("An update to {0} waits for your approval; the approved {1} loads.", {m.version, m.approved_version})
                           : std::string(tr("update waits"));
        case ModState::Pending: return tr("waits for approval");
        case ModState::Conflict: return tr("conflict");
        case ModState::Shadowed: return tr("a local plugin wins");
        case ModState::Invalid: break;
        }
        return tr("cannot be approved");
    }
    switch (m.state) {
    case ModState::Approved: return m.not_loading.empty() ? std::string(tr("approved: loads")) : trf("approved, but {0}", {m.not_loading});
    case ModState::UpdatePending:
        return trf("An update to {0} waits for your approval; the approved {1} loads.", {m.version, m.approved_version});
    case ModState::Pending: return tr("waits for approval: does not load");
    case ModState::Conflict: return tr("conflict: does not load");
    case ModState::Shadowed: return tr("a plugin in anvil/plugins has this id and loads instead");
    case ModState::Invalid: break;
    }
    return tr("cannot be approved: does not load");
}

ModApproval mod_approval(const ModEntry& m, const PluginSnap& plugin, bool read_only, bool in_game) {
    const bool update = m.state == ModState::UpdatePending;
    const bool waits = (m.state == ModState::Pending || update) && !m.approved_next;
    ModApproval a;
    a.shown = !((m.state == ModState::Approved && m.loads) || m.approved_next);
    a.tone = waits || m.state == ModState::Conflict ? Tone::Warn : Tone::Bad;
    a.state = waits ? waits_text(update ? m.version : std::string(), m.approved_version) : mod_state_text(m, in_game);
    // Waiting: the state says what the reason would (the version that waits, the one that loads).
    if (a.shown && !waits && !m.reason.empty()) a.details.push_back(m.reason);
    if (!m.others.empty()) a.details.push_back(trf("Other mods with this id: {0}", {m.others}));
    for (const std::string& problem : m.problems) a.details.push_back(problem);
    a.can_approve = m.can_approve && !m.approved_next;
    // A warned plugin's Revoke... is the danger button under its origin card (draw_warning).
    a.can_revoke = m.can_revoke && warned_origin(plugin) == nullptr;
    a.disabled = read_only;
    return a;
}

std::optional<ApprovalLine> mod_approval_line(const ModEntry& m, const PluginSnap& plugin) {
    if (m.approved_next) return ApprovalLine{std::string(), true, plugin.approved_by_list};
    if (!m.approval || m.state == ModState::Pending) return std::nullopt;
    // "loads at the next start" only when it does: a hold keeps an approved copy out (ADR 0016 A2).
    const bool held = plugin.next.why == LoadState::Why::Held;
    return ApprovalLine{m.approved_date.substr(0, 10), !held && (plugin.approved != plugin.approved_in_effect || m.copy_missing),
                        plugin.approved_by_list};
}

std::string imitation_text(const std::string& listed_id, bool local_mod) {
    if (local_mod) {
        return trf("It has the name of {0}, which is on the Anvil team's list, but it isn't a version the team listed. "
                   "Approve it only if it's your own build or a copy from a place you trust.",
                   {listed_id});
    }
    return trf("It presents itself as {0}, but it is not the Workshop item the team's list names for {0}. "
               "Its name, authors and repository are what the mod says: Anvil cannot check them.",
               {listed_id});
}

Confirm approve_confirm(const ModEntry& m, const std::string& name, const OriginFacts& origin) {
    const bool update = m.state == ModState::UpdatePending;
    PluginPrompt prompt;
    prompt.place = OriginPlace::Prompt;
    prompt.name = name;
    prompt.version = m.version;
    if (update) prompt.old_version = m.approved_version;
    prompt.byline = prompt_byline(m.authors, m.mod);
    prompt.origin = origin;
    prompt.changes_game = m.changes_game;
    prompt.modules = m.modules;
    prompt.hooks = m.hooks;
    prompt.details = {{tr("ID"), m.id}, {tr("Mod"), mod_detail(m.mod, m.workshop_id)}, {tr("Files hash"), m.hash}};
    Confirm c;
    c.title = update ? tr("Plugin update from a mod") : tr("New plugin from a mod");
    c.button = tr("Approve");
    c.prompt = std::move(prompt);
    if (!m.imitates.empty()) c.lines.push_back(imitation_text(m.imitates, m.workshop_id.empty()));
    return c;
}

bool offers_list(bool list_on, const OriginFacts& origin) { return !list_on && list_would_approve(origin); }

RevokeQuestion revoke_question_of(const Snapshot& model, std::size_t plugin, bool list_on) {
    const PluginSnap& p = model.plugins[plugin];
    RevokeQuestion q;
    q.declined = warned_origin(p) == nullptr;
    q.confirm.title = trf("Revoke {0}?", {p.name});
    q.confirm.button = tr("Revoke");
    q.confirm.style = ActStyle::Danger;
    q.confirm.lines = {revoke_question(model, view(model, p).needed_by)};
    if (q.declined && list_on) q.confirm.notes = {tr("The team's list won't approve it again until you do.")};
    return q;
}

void ModsHost::draw_facts(std::size_t i) {
    const PluginSnap& p = model().plugins[i];
    const std::optional<ModEntry> m = mod_entry(i);
    if (!m) {
        // Who made it; the id for authors and bug reports.
        const LocalFacts local = local_facts(i);
        if (!local.shown) return;
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        text_wrapped(local.authors.empty() ? trf("id {0}", {p.id}) : trf("id {0}, by {1}", {p.id, local.authors}));
        ImGui::PopStyleColor();
        return;
    }
    // "by {authors} · from the mod {mod}", then the approval line (design §15, "The detail").
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    text_wrapped(prompt_byline(m->authors, m->mod));
    ImGui::PopStyleColor();
    if (const std::optional<ApprovalLine> line = mod_approval_line(*m, p)) approval_line(line->date, line->next_start, line->by_list);
}

void ModsHost::draw_approval(std::size_t i) {
    const std::optional<ModEntry> m = mod_entry(i);
    if (!m) return;
    const PluginSnap& p = model().plugins[i];
    switch (draw_mod_approval(mod_approval(*m, p, read_only(), in_game()))) {
    case ModAction::Approve:
        ask_approve(i, *m, approve_confirm(*m, p.name, p.source), has_list_switch() && offers_list(list_on(), p.source));
        break;
    case ModAction::Revoke: ask_revoke(i); break;
    case ModAction::None: break;
    }
}

bool ModsHost::can_revoke(std::size_t i) const {
    const std::optional<ModEntry> m = mod_entry(i);
    return m && m->can_revoke;
}

void ModsHost::ask_revoke(std::size_t i) {
    if (!mod_entry(i)) return;
    RevokeQuestion q = revoke_question_of(model(), i, list_on());
    q.confirm.action = revoke_action(i, q.declined);
    tab().ask(std::move(q.confirm));
}

void ModsHost::draw_revoked(std::size_t i) {
    const PluginSnap& p = model().plugins[i];
    // The offer after the player approved a listed version with the opt-in off (design §14).
    if (std::string& offer = offer_id(); !offer.empty() && offer == p.id && p.origin == Origin::FromMod) {
        switch (draw_approved_offer(p.name, offer_version(), p.name, in_game())) {
        case OfferAnswer::TurnOn:
            offer.clear();
            tab().ask(list_on_confirm());
            break;
        case OfferAnswer::NotNow: offer.clear(); break;
        case OfferAnswer::None: break;
        }
    }
    draw_revoked_result(i);
}

}  // namespace anvil::ui
