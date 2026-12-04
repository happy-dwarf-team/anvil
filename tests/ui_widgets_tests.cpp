// The shared widgets of the Plugins tab (src/ui/plugin_widgets.hpp,
// src/ui/forge_widgets.hpp) and the tab itself (src/ui/plugins_view.cpp),
// drawn in a Dear ImGui context without a window or renderer: the mouse is
// posted and the frame's windows are read back. This test's Dear ImGui is
// built with the test engine's hooks (CMakeLists.txt), which report every
// item's rectangle and label as it is drawn. It also ends a frame an
// exception left half drawn (src/ui/frame_recovery.hpp).
#include "i18n/translate.hpp"
#include "ui/forge_widgets.hpp"
#include "ui/frame_recovery.hpp"
#include "ui/origin_view.hpp"
#include "ui/plugin_widgets.hpp"
#include "ui/plugins_view.hpp"
#include "ui/setting_field.hpp"

#include "test_support.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <new>
#include <string>
#include <vector>

// The items of the frame being drawn: their rectangle by id, and the label of
// those that name one (buttons, invisible buttons).
namespace {
std::map<ImGuiID, ImRect> g_item_rects;
std::map<ImGuiID, std::string> g_item_labels;
}  // namespace

void ImGuiTestEngineHook_ItemAdd(ImGuiContext*, ImGuiID id, const ImRect& bb, const ImGuiLastItemData*) {
    if (id != 0) g_item_rects[id] = bb;
}
void ImGuiTestEngineHook_ItemInfo(ImGuiContext*, ImGuiID id, const char* label, ImGuiItemStatusFlags) {
    if (id != 0 && label != nullptr) g_item_labels[id] = label;
}
void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}
const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) { return nullptr; }

namespace {

// One frame with the mouse at `mouse`, `body` drawn in a fixed window of `size`.
void frame(ImVec2 mouse, const std::function<void()>& body, ImVec2 size = ImVec2(400, 200)) {
    ImGuiIO& io = ImGui::GetIO();
    io.DeltaTime = 1.0f / 60.0f;
    io.AddMousePosEvent(mouse.x, mouse.y);
    g_item_rects.clear();
    g_item_labels.clear();
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(size);
    ImGui::Begin("widgets", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
    body();
    ImGui::End();
    ImGui::Render();
}

// The tooltip of the last frame, or "" without one.
std::string shown_tooltip() {
    for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) {
        if (w->Active && std::strncmp(w->Name, "##Tooltip_", 10) == 0 && w->DrawList->VtxBuffer.Size > 0) return w->Name;
    }
    return {};
}

// The rectangles of the last frame's items labelled `label`.
std::vector<ImRect> items(const char* label) {
    std::vector<ImRect> out;
    for (const auto& [id, name] : g_item_labels) {
        if (name == label && g_item_rects.count(id) != 0) out.push_back(g_item_rects[id]);
    }
    return out;
}

bool overlap(const ImRect& a, const ImRect& b) {
    return a.Min.x < b.Max.x && b.Min.x < a.Max.x && a.Min.y < b.Max.y && b.Min.y < a.Max.y;
}

// A plugin of the player's with a changed setting, so its header has "Reset to
// defaults...", and the Manager's "Remove..." from the host.
struct Host final : anvil::ui::PluginsHost {
    std::vector<std::vector<anvil::ui::Edit>> applied;
    bool read_only() const override { return false; }
    void apply(const std::vector<anvil::ui::Edit>& edits, anvil::ui::OnRefusal) override { applied.push_back(edits); }
    bool known(std::size_t) const override { return true; }
    void draw_setting_control(std::size_t, std::size_t, bool) override { ImGui::TextUnformatted("control"); }
    std::string shown_value(std::size_t, std::size_t, const std::string& value) const override { return value; }
    bool has_header_buttons(std::size_t) const override { return true; }
    float header_buttons_width(std::size_t) const override { return anvil::ui::button_width("Remove..."); }
    void draw_header_buttons(std::size_t) override { ImGui::Button("Remove..."); }
};

// A host that records the links its detail's origin card opens.
struct LinkHost final : anvil::ui::PluginsHost {
    std::vector<std::string> opened;
    bool read_only() const override { return false; }
    void apply(const std::vector<anvil::ui::Edit>&, anvil::ui::OnRefusal) override {}
    bool known(std::size_t) const override { return true; }
    void draw_setting_control(std::size_t, std::size_t, bool) override {}
    std::string shown_value(std::size_t, std::size_t, const std::string& value) const override { return value; }
    void open_link(const std::string& url) override { opened.push_back(url); }
};

// A click: the mouse moves there, goes down and up, then leaves.
void click(ImVec2 at, const std::function<void()>& body, ImVec2 size = ImVec2(400, 200)) {
    frame(at, body, size);
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    frame(at, body, size);
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    frame(at, body, size);
    frame(ImVec2(-100, -100), body, size);
}

// A host with the From mods section page (#661): the switch's state and what was written.
struct OptInHost final : anvil::ui::PluginsHost {
    anvil::ui::ListOptIn state;
    std::vector<bool> written;
    bool read_only() const override { return false; }
    void apply(const std::vector<anvil::ui::Edit>&, anvil::ui::OnRefusal) override {}
    bool known(std::size_t) const override { return true; }
    void draw_setting_control(std::size_t, std::size_t, bool) override {}
    std::string shown_value(std::size_t, std::size_t, const std::string& value) const override { return value; }
    std::optional<anvil::ui::ListOptIn> list_opt_in() const override { return state; }
    void set_list_opt_in(bool on) override { written.push_back(on); }
};

const char* kRepository = "https://github.com/example/fixture-plugin";
const char* kCommit = "3f9c2a71d04be5c8a6e1f0b2d9c7e4a5b6c8d0e1";

anvil::ui::OriginFacts listed(anvil::ui::ListBasis basis = anvil::ui::ListBasis::Reviewed) {
    anvil::ui::OriginFacts o;
    o.level = anvil::ui::SourceLevel::Verified;
    o.repository = kRepository;
    o.commit = kCommit;
    o.basis = basis;
    return o;
}

anvil::ui::OriginFacts withdrawn(anvil::ui::WithdrawalKind kind, bool kept = false) {
    anvil::ui::OriginFacts o = listed();
    o.withdrawn = anvil::ui::Withdrawal{"2026-12-05", kind, "Crashes on load.", kept};
    return o;
}

anvil::ui::OriginFacts blocked() {
    anvil::ui::OriginFacts o;
    o.blocked = anvil::ui::Blocked{"2026-12-07", "Sends files away."};
    return o;
}

// The text of a card's line, links and all.
std::string line_text(const anvil::ui::OriginCard& c) {
    std::string out;
    for (const anvil::ui::Run& r : c.line) out += r.text;
    return out;
}

std::size_t link_count(const anvil::ui::OriginCard& c) {
    std::size_t n = 0;
    for (const anvil::ui::Run& r : c.line) n += r.url.empty() ? 0 : 1;
    return n;
}

anvil::ui::Snapshot header_snapshot() {
    anvil::ui::PluginSnap p;
    p.id = "tuning";
    p.name = "Tuning";
    p.version = "2.1.0";
    p.next.loads = true;
    anvil::ui::SettingSnap s;
    s.name = "budget";
    s.label = "Budget";
    s.default_value = "1";
    s.saved = "2";
    s.in_effect = "2";
    p.settings.push_back(s);
    anvil::ui::Snapshot snapshot;
    snapshot.plugins.push_back(p);
    return snapshot;
}

}  // namespace

int main() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800, 600);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;  // no renderer: the atlas is never uploaded
    io.Fonts->AddFontDefault();
    ImGui::GetCurrentContext()->TestEngineHookItems = true;

    run("toggle: the refusal shows over the track and the word, also disabled", [] {
        const char* tip = "The overlay needs it, so it stays on here.";
        ImVec2 cell, word_min, word_max;
        float frame_h = 0;
        bool with_tip = true;
        const auto body = [&] {
            ImGui::SetCursorScreenPos(ImVec2(20, 20));
            cell = ImGui::GetCursorScreenPos();
            frame_h = ImGui::GetFrameHeight();
            anvil::ui::toggle("##on", true, "On", true, false, with_tip ? tip : nullptr);
            word_min = ImGui::GetItemRectMin();
            word_max = ImGui::GetItemRectMax();
        };
        // Two frames at each point: the first moves the mouse, the second sees the window under it.
        const auto at = [&](ImVec2 mouse) {
            frame(mouse, body);
            frame(mouse, body);
            return !shown_tooltip().empty();
        };
        CHECK(!at(ImVec2(300, 150)));
        const float track_w = frame_h * 1.9f;
        CHECK(word_min.x > cell.x + track_w);  // the word is the last item, right of the track
        CHECK(at(ImVec2(cell.x + track_w * 0.5f, cell.y + frame_h * 0.5f)));          // the track
        CHECK(at(ImVec2((word_min.x + word_max.x) * 0.5f, cell.y + frame_h * 0.5f)));  // the word
        CHECK(!at(ImVec2(word_max.x + 30, cell.y + frame_h * 0.5f)));                  // right of the word
        CHECK(!at(ImVec2(cell.x + track_w * 0.5f, cell.y + frame_h + 20)));            // under the track
        with_tip = false;
        CHECK(!at(ImVec2(cell.x + track_w * 0.5f, cell.y + frame_h * 0.5f)));
    });

    run("toggle: without a word the tip shows over the track", [] {
        ImVec2 cell;
        float frame_h = 0;
        const auto body = [&] {
            ImGui::SetCursorScreenPos(ImVec2(20, 60));
            cell = ImGui::GetCursorScreenPos();
            frame_h = ImGui::GetFrameHeight();
            anvil::ui::toggle("##bool", false, nullptr, true, true, "why");
        };
        frame(ImVec2(300, 150), body);
        const ImVec2 track(cell.x + std::round(ImGui::GetFontSize()) * 0.95f, cell.y + frame_h * 0.5f);
        frame(track, body);
        frame(track, body);
        CHECK(!shown_tooltip().empty());
    });

    run("strong_wrapped: a notice's title wraps short of its close button", [] {
        // Latin, German and Japanese titles: each line ends before the "x" at 150.
        const char* titles[] = {
            "A plugin is kept out of this ironman game because you did not allow it there",
            "Ein Plugin bleibt aus diesem Ironman-Spiel heraus, weil du es dort nicht erlaubt hast",
            "\xE3\x81\x93\xE3\x81\xAE\xE3\x83\x97\xE3\x83\xA9\xE3\x82\xB0\xE3\x82\xA4\xE3\x83\xB3\xE3\x81\xAF"
            "\xE3\x81\x93\xE3\x81\xAE\xE3\x82\xA2\xE3\x82\xA4\xE3\x82\xA2\xE3\x83\xB3\xE3\x83\x9E\xE3\x83\xB3"
            "\xE3\x81\xAE\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0\xE3\x81\x8B\xE3\x82\x89\xE5\xA4\x96\xE3\x81\x95"
            "\xE3\x82\x8C\xE3\x81\xA6\xE3\x81\x84\xE3\x81\xBE\xE3\x81\x99"};
        for (const char* text : titles) {
            ImVec2 min, max;
            frame(ImVec2(-100, -100), [&] {
                ImGui::SetCursorPosX(20);
                anvil::ui::strong_wrapped(text, 150);
                min = ImGui::GetItemRectMin();
                max = ImGui::GetItemRectMax();
            });
            CHECK(max.x <= 150.5f);
            CHECK(max.y - min.y > ImGui::GetTextLineHeight() * 1.5f);  // it did wrap
        }
    });

    run("plugin header: the switch never lies over Reset or Remove, at any pane width", [] {
        Host host;
        const anvil::ui::Snapshot snapshot = header_snapshot();
        for (const anvil::i18n::Language language : {anvil::i18n::Language::English, anvil::i18n::Language::German}) {
            anvil::i18n::set_language(language);
            const char* reset_label = anvil::i18n::tr("Reset to defaults...");
            for (float width = 260; width <= 780; width += 20) {
                anvil::ui::PluginsTab tab;
                const auto body = [&] {
                    tab.draw_panes(snapshot, host);
                    tab.draw_confirm(host);
                };
                frame(ImVec2(-100, -100), body, ImVec2(width, 400));
                frame(ImVec2(-100, -100), body, ImVec2(width, 400));
                const std::vector<ImRect> toggle = items("##on"), reset = items(reset_label), remove = items("Remove...");
                CHECK(toggle.size() == 1 && reset.size() == 1 && remove.size() == 1);
                if (toggle.size() != 1 || reset.size() != 1 || remove.size() != 1) {
                    std::printf("  at %g: %zu switches, %zu resets, %zu removes\n", width, toggle.size(), reset.size(), remove.size());
                    continue;
                }
                const bool ok = !overlap(toggle[0], reset[0]) && !overlap(toggle[0], remove[0]) && !overlap(reset[0], remove[0]);
                CHECK(ok);
                if (!ok) std::printf("  overlap at a window %g wide\n", width);
                // A click on the switch turns the plugin off; it opens no confirmation.
                const ImVec2 at = toggle[0].GetCenter();
                host.applied.clear();
                frame(at, body, ImVec2(width, 400));
                ImGui::GetIO().AddMouseButtonEvent(0, true);
                frame(at, body, ImVec2(width, 400));
                ImGui::GetIO().AddMouseButtonEvent(0, false);
                frame(at, body, ImVec2(width, 400));
                frame(ImVec2(-100, -100), body, ImVec2(width, 400));
                if (host.applied.size() != 1) std::printf("  at %g: %zu applies\n", width, host.applied.size());
                CHECK(host.applied.size() == 1 && host.applied[0].size() == 1 && host.applied[0][0].key() == "tuning" &&
                      !host.applied[0][0].on);
                CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
            }
        }
        anvil::i18n::set_language(anvil::i18n::Language::English);
    });

    run("origin card: each case's title, line, links and checkbox", [] {
        using anvil::ui::OriginCase;
        using anvil::ui::OriginPlace;
        using anvil::ui::origin_card;
        using anvil::ui::WithdrawalKind;
        const auto reviewed = origin_card(listed(), OriginPlace::Detail);
        CHECK(reviewed.which == OriginCase::Listed && reviewed.title == "On the Anvil team's list");
        CHECK(line_text(reviewed) == "The team read the code of this exact version. Code: example/fixture-plugin @3f9c2a7");
        CHECK(link_count(reviewed) == 2 && reviewed.line[1].url == kRepository &&
              reviewed.line[3].url == std::string(kRepository) + "/tree/" + kCommit);
        const auto baseline = origin_card(listed(anvil::ui::ListBasis::Baseline), OriginPlace::Prompt);
        CHECK(line_text(baseline) == "One of the team's own plugins. Code: example/fixture-plugin @3f9c2a7");
        const auto declared = origin_card(anvil::ui::declared_origin(kRepository), OriginPlace::Prompt);
        CHECK(declared.which == OriginCase::Declared && declared.title == "Not on the team's list");
        CHECK(line_text(declared) == "The author links to github.com/example/fixture-plugin, but nobody has checked it.");
        CHECK(link_count(declared) == 1 && declared.checkbox.empty());
        const auto none_prompt = origin_card(anvil::ui::declared_origin(""), OriginPlace::Prompt);
        const auto none_install = origin_card(anvil::ui::declared_origin(""), OriginPlace::Install);
        const auto none_detail = origin_card(anvil::ui::declared_origin(""), OriginPlace::Detail);
        CHECK(none_prompt.title == "No source code" && link_count(none_prompt) == 0);
        CHECK(line_text(none_prompt) == "Nobody can check what this plugin does. Only approve it if you trust where you got it.");
        CHECK(line_text(none_install) == "Nobody can check what this plugin does. Only install it if you trust where you got it.");
        CHECK(line_text(none_detail) == "Nobody can check what this plugin does.");
        const auto security = origin_card(withdrawn(WithdrawalKind::Security), OriginPlace::Prompt);
        CHECK(security.which == OriginCase::Withdrawn && security.title == "Withdrawn from the team's list · security problem");
        CHECK(line_text(security) == "The Anvil team pulled this version on 2026-12-05. We don't recommend approving it.");
        CHECK(security.reason == "Crashes on load." && security.checkbox.empty());
        CHECK(origin_card(withdrawn(WithdrawalKind::Crash), OriginPlace::Install).title == "Withdrawn from the team's list · crashes the game");
        CHECK(line_text(origin_card(withdrawn(WithdrawalKind::Crash), OriginPlace::Install)) ==
              "The Anvil team pulled this version on 2026-12-05. We don't recommend installing it.");
        CHECK(origin_card(withdrawn(WithdrawalKind::Gameplay), OriginPlace::Detail).title == "Withdrawn from the team's list · breaks the game");
        CHECK(origin_card(withdrawn(WithdrawalKind::Other), OriginPlace::Detail).title == "Withdrawn from the team's list");
        CHECK(line_text(origin_card(withdrawn(WithdrawalKind::Other), OriginPlace::Detail)) == "The Anvil team pulled this version on 2026-12-05.");
        const auto kept = origin_card(withdrawn(WithdrawalKind::Crash, true), OriginPlace::Detail);
        CHECK(kept.which == OriginCase::WithdrawnKept && kept.title == "Withdrawn · crashes the game · you kept it");
        CHECK(line_text(kept) == "No more reminders at start.");
        CHECK(origin_card(withdrawn(WithdrawalKind::Other, true), OriginPlace::Detail).title == "Withdrawn · you kept it");
        const auto harmful = origin_card(blocked(), OriginPlace::Prompt);
        CHECK(harmful.which == OriginCase::Blocked && harmful.title == "Known to be harmful");
        CHECK(line_text(harmful) == "Never on the Anvil team's list. Flagged on 2026-12-07." && harmful.reason == "Sends files away.");
        CHECK(harmful.checkbox == "I know it's harmful and want to approve it anyway");
        CHECK(origin_card(blocked(), OriginPlace::Install).checkbox == "I know it's harmful and want to install it anyway");
        CHECK(origin_card(blocked(), OriginPlace::Detail).checkbox.empty());
        anvil::ui::OriginFacts update = anvil::ui::declared_origin(kRepository);
        update.update_not_listed = "2.2.0";
        update.keeps_running = "2.1.0";
        const auto waiting = origin_card(update, OriginPlace::Detail);
        CHECK(waiting.title == "Not on the team's list yet");
        CHECK(line_text(waiting) == "2.1.0 keeps running until the team lists 2.2.0, or until you approve it yourself.");
        const auto standard = origin_card(anvil::ui::declared_origin("", true), OriginPlace::Detail);
        CHECK(standard.title == "Part of Anvil" && line_text(standard) == "Comes with Anvil itself.");
    });

    run("runs_of: the placeholders become the links, in the translation's order", [] {
        const std::vector<anvil::ui::Run> links{{"repo", "https://a"}, {"@abc", "https://b"}};
        const std::vector<anvil::ui::Run> runs = anvil::ui::runs_of("{1} at {0}.", links);
        CHECK(runs.size() == 4 && runs[0].url == "https://b" && runs[1].text == " at " && runs[2].url == "https://a" &&
              runs[3].text == "." && runs[3].url.empty());
        // A link without text (no commit) leaves nothing; an unknown placeholder stays text.
        const std::vector<anvil::ui::Run> none = anvil::ui::runs_of("Code: {0} {1} {2}", {{"repo", "https://a"}, {}});
        CHECK(none.size() == 3 && none[1].url == "https://a" && none[2].text == "  {2}");
        CHECK(anvil::ui::shown_url("https://github.com/example/x/") == "github.com/example/x");
    });

    run("dialog row: Cancel first, the action last, both at the right edge", [] {
        for (const anvil::ui::ActStyle style : {anvil::ui::ActStyle::Primary, anvil::ui::ActStyle::Danger}) {
            anvil::ui::DialogAnswer answer = anvil::ui::DialogAnswer::None;
            float right = 0;
            const auto body = [&] {
                right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
                const anvil::ui::DialogAnswer a = anvil::ui::dialog_row("Cancel", "Approve anyway", style);
                if (a != anvil::ui::DialogAnswer::None) answer = a;
            };
            frame(ImVec2(-100, -100), body);
            const std::vector<ImRect> cancel = items("Cancel"), act = items("Approve anyway");
            CHECK(cancel.size() == 1 && act.size() == 1);
            if (cancel.size() != 1 || act.size() != 1) continue;
            CHECK(cancel[0].Max.x <= act[0].Min.x);
            CHECK(std::fabs(act[0].Max.x - right) < 1.5f);
            CHECK(std::fabs(cancel[0].Min.y - act[0].Min.y) < 0.5f);
            click(act[0].GetCenter(), body);
            CHECK(answer == anvil::ui::DialogAnswer::Act);
            answer = anvil::ui::DialogAnswer::None;
            click(cancel[0].GetCenter(), body);
            CHECK(answer == anvil::ui::DialogAnswer::Cancel);
        }
    });

    run("prompt buttons: Approve, a danger Approve anyway, and a blocked hash waits for its checkbox", [] {
        anvil::ui::PluginPrompt prompt;
        prompt.origin = anvil::ui::declared_origin(kRepository);
        bool ack = false;
        anvil::ui::DialogAnswer answer = anvil::ui::DialogAnswer::None;
        const auto body = [&] {
            const anvil::ui::DialogAnswer a = anvil::ui::prompt_buttons(prompt, ack, true);
            if (a != anvil::ui::DialogAnswer::None) answer = a;
        };
        frame(ImVec2(-100, -100), body);
        CHECK(items("Approve").size() == 1 && items("Approve anyway").empty());
        prompt.place = anvil::ui::OriginPlace::Install;
        frame(ImVec2(-100, -100), body);
        CHECK(items("Install").size() == 1);
        prompt.origin = withdrawn(anvil::ui::WithdrawalKind::Crash);
        frame(ImVec2(-100, -100), body);
        CHECK(items("Install anyway").size() == 1);
        prompt.place = anvil::ui::OriginPlace::Prompt;
        prompt.origin = blocked();
        frame(ImVec2(-100, -100), body);
        const std::vector<ImRect> act = items("Approve anyway");
        CHECK(act.size() == 1);
        if (act.size() != 1) return;
        click(act[0].GetCenter(), body);
        CHECK(answer == anvil::ui::DialogAnswer::None);  // disabled until the box is ticked
        ack = true;
        click(act[0].GetCenter(), body);
        CHECK(answer == anvil::ui::DialogAnswer::Act);
    });

    run("prompt chips: changes the game, modules and hooks, counted", [] {
        anvil::ui::PluginPrompt prompt;
        prompt.origin.level = anvil::ui::SourceLevel::Verified;  // on the team's list
        prompt.changes_game = true;
        prompt.modules = 3;
        prompt.hooks = 1;
        const std::vector<anvil::ui::FactChip> chips = anvil::ui::prompt_chips(prompt);
        CHECK(chips.size() == 3 && chips[0].text == "Changes the game" && chips[0].warn);
        CHECK(chips.size() == 3 && chips[1].text == "3 modules" && chips[2].text == "1 game hook");
        prompt.changes_game = false;
        prompt.modules = 0;
        prompt.hooks = 0;
        const std::vector<anvil::ui::FactChip> calm = anvil::ui::prompt_chips(prompt);
        CHECK(calm.size() == 1 && calm[0].text == "Doesn't change the game" && !calm[0].warn);
        CHECK(anvil::ui::prompt_byline("Fixture", "Hello") == "by Fixture · from the mod Hello");
        CHECK(anvil::ui::prompt_byline("Fixture", "") == "by Fixture · from a zip");
        CHECK(anvil::ui::prompt_byline("", "Hello") == "from the mod Hello");
        CHECK(anvil::ui::mod_detail("Hello", "3290499798") == "Hello (Workshop 3290499798)");
        CHECK(anvil::ui::mod_detail("Hello", "") == "Hello (local mod)");
    });

    run("prompt chips: a declaration is the team's statement only on its list or from Anvil", [] {
        using anvil::ui::OriginFacts;
        const auto chip = [](const OriginFacts& origin, bool changes_game) {
            anvil::ui::PluginPrompt prompt;
            prompt.origin = origin;
            prompt.changes_game = changes_game;
            return anvil::ui::prompt_chips(prompt).at(0);
        };
        OriginFacts listed;
        listed.level = anvil::ui::SourceLevel::Verified;
        OriginFacts baseline = listed;
        baseline.basis = anvil::ui::ListBasis::Baseline;
        OriginFacts standard;
        standard.standard = true;
        for (const OriginFacts& backed : {listed, baseline, standard}) {
            CHECK(anvil::ui::team_backs_claims(backed));
            CHECK(chip(backed, false).text == "Doesn't change the game" && chip(backed, false).tip.empty());
            CHECK(chip(backed, true).text == "Changes the game" && chip(backed, true).warn);
        }
        // Nobody stands behind it: an unlisted version, a declared or no source, an
        // update not listed yet, a version the team withdrew (kept or not) and a
        // hash it knows to be harmful.
        OriginFacts declared = anvil::ui::declared_origin("https://github.com/example/hello");
        OriginFacts none;
        OriginFacts update = declared;
        update.update_not_listed = "2.2.0";
        update.keeps_running = "2.1.0";
        OriginFacts withdrawn = listed;
        withdrawn.withdrawn = anvil::ui::Withdrawal{};
        OriginFacts kept = withdrawn;
        kept.withdrawn->kept = true;
        OriginFacts blocked;
        blocked.blocked = anvil::ui::Blocked{"2026-12-07", "Uploads saves."};
        for (const OriginFacts& own : {declared, none, update, withdrawn, kept, blocked}) {
            CHECK(!anvil::ui::team_backs_claims(own));
            const anvil::ui::FactChip calm = chip(own, false);
            CHECK(calm.text == "Its own claim: doesn't change the game" && !calm.warn);
            CHECK(calm.tip == "Nobody has checked this. Anvil doesn't keep it out of ironman and multiplayer.");
            const anvil::ui::FactChip changes = chip(own, true);
            CHECK(changes.text == "Its own claim: changes the game" && changes.warn);
            CHECK(changes.tip == "Kept out of ironman and multiplayer unless you allow it there.");
        }
    });

    run("needs a look: a pill selects its plugin", [] {
        anvil::ui::Snapshot snapshot;
        anvil::ui::PluginSnap fine;
        fine.id = "fine";
        fine.name = "Fine";
        fine.next.loads = true;
        anvil::ui::PluginSnap waits = fine;
        waits.id = "hello";
        waits.name = "Hello";
        waits.version = "1.0.0";
        waits.origin = anvil::ui::Origin::FromMod;
        waits.next.loads = false;
        waits.next.why = anvil::ui::LoadState::Why::WaitsForApproval;
        snapshot.plugins = {fine, waits};
        anvil::ui::PluginsTab tab;
        const auto body = [&] { tab.draw_needs_look(snapshot); };
        frame(ImVec2(-100, -100), body);
        const std::vector<ImRect> pills = items("pill");
        CHECK(pills.size() == 1);
        if (pills.size() != 1) return;
        click(pills[0].GetCenter(), body);
        CHECK(tab.selected == anvil::ui::entry_key(snapshot, 1));
        snapshot.plugins = {fine};
        frame(ImVec2(-100, -100), body);
        CHECK(items("pill").empty());
    });

    run("the From mods section page: its header link opens it; the switch asks, or turns off at once (#661)", [] {
        anvil::ui::Snapshot snapshot;
        anvil::ui::PluginSnap mod;
        mod.id = "hello";
        mod.name = "Hello";
        mod.version = "1.0.0";
        mod.origin = anvil::ui::Origin::FromMod;
        mod.approved = true;
        mod.approved_by_list = true;
        mod.next.loads = true;
        snapshot.plugins = {mod};
        OptInHost host;
        host.state.mods = 1;
        host.state.copy_line = "The team's list: from GitHub, today 18:02.";
        anvil::ui::PluginsTab tab;
        const auto body = [&] {
            tab.draw_panes(snapshot, host);
            tab.draw_confirm(host);
        };
        const ImVec2 size(780, 500);
        frame(ImVec2(-100, -100), body, size);
        frame(ImVec2(-100, -100), body, size);
        std::vector<ImRect> link = items("##mods-page");
        CHECK(link.size() == 1);
        if (link.size() != 1) return;
        click(link[0].GetCenter(), body, size);
        CHECK(std::string(tab.selected) == anvil::ui::PluginsTab::kModsPage);
        // Off: turning it on always asks first, and writes nothing yet.
        std::vector<ImRect> toggle = items("##list-opt-in");
        CHECK(toggle.size() == 1);
        if (toggle.size() != 1) return;
        click(toggle[0].GetCenter(), body, size);
        frame(ImVec2(-100, -100), body, size);
        CHECK(host.written.empty());
        const std::vector<ImRect> turn_on = items("Turn on");
        CHECK(turn_on.size() == 1);
        if (turn_on.size() == 1) click(turn_on[0].GetCenter(), body, size);
        CHECK(host.written == std::vector<bool>{true});
        // On, with nothing the list approved: off at once.
        host.state.on = true;
        host.written.clear();
        frame(ImVec2(-100, -100), body, size);
        toggle = items("##list-opt-in");
        if (toggle.size() == 1) click(toggle[0].GetCenter(), body, size);
        CHECK(host.written == std::vector<bool>{false});
        // On, with a plugin the list approved: it asks first.
        host.state.approved = 1;
        host.written.clear();
        frame(ImVec2(-100, -100), body, size);
        toggle = items("##list-opt-in");
        if (toggle.size() == 1) click(toggle[0].GetCenter(), body, size);
        frame(ImVec2(-100, -100), body, size);
        CHECK(host.written.empty() && items("Turn off").size() == 1);
    });

    run("detail: the origin card's link goes to the host", [] {
        anvil::ui::Snapshot snapshot = header_snapshot();
        snapshot.plugins[0].source = listed();
        LinkHost host;
        anvil::ui::PluginsTab tab;
        tab.selected = anvil::ui::entry_key(snapshot, 0);
        const auto body = [&] { tab.draw_panes(snapshot, host); };
        frame(ImVec2(-100, -100), body, ImVec2(780, 500));
        frame(ImVec2(-100, -100), body, ImVec2(780, 500));
        const std::vector<ImRect> repo = items("example/fixture-plugin");
        CHECK(repo.size() == 1);
        if (repo.size() != 1) return;
        click(repo[0].GetCenter(), body, ImVec2(780, 500));
        CHECK(host.opened.size() == 1 && host.opened[0] == kRepository);
    });

    run("end_failed_frame: a frame an exception left half drawn pops what it pushed and reports no user error", [] {
        ImGuiContext& g = *ImGui::GetCurrentContext();
        ImGuiStyle& style = ImGui::GetStyle();
        const ImVec4 text = style.Colors[ImGuiCol_Text];
        const float alpha = style.Alpha;
        const ImVec2 padding = style.WindowPadding;
        ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        try {
            ImGui::Begin("thrown", nullptr, ImGuiWindowFlags_NoSavedSettings);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0, 0, 1));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(1, 1));
            ImGui::BeginDisabled();
            ImGui::PushID("row");
            ImGui::BeginChild("child", ImVec2(100, 50));
            throw std::bad_alloc();
        } catch (const std::bad_alloc&) {
            anvil::ui::end_failed_frame();
        }
        CHECK(g.FrameCountEnded == g.FrameCount);
        CHECK(!g.WithinFrameScope);
        CHECK(g.ColorStack.Size == 0);
        CHECK(g.StyleVarStack.Size == 0);
        CHECK(g.DisabledStackSize == 0);
        CHECK(style.Colors[ImGuiCol_Text].x == text.x && style.Colors[ImGuiCol_Text].y == text.y);
        CHECK(style.Alpha == alpha);
        CHECK(style.WindowPadding.x == padding.x && style.WindowPadding.y == padding.y);
        // Not reported as the code's mismatched Begin/End (a plain EndFrame() logs "Missing End()").
        CHECK(std::strstr(g.DebugLogBuf.c_str(), "[imgui-error]") == nullptr);
        // ImGui's own recovery settings are back as they were.
        CHECK(g.IO.ConfigErrorRecovery && g.IO.ConfigErrorRecoveryEnableAssert &&
              g.IO.ConfigErrorRecoveryEnableDebugLog && g.IO.ConfigErrorRecoveryEnableTooltip);
        // The next frame starts from the default style and shows no "Missing End()" tooltip.
        frame(ImVec2(10, 10), [] { ImGui::TextUnformatted("after"); });
        CHECK(shown_tooltip().empty());
        CHECK(g.ColorStack.Size == 0 && g.DisabledStackSize == 0);
        CHECK(style.Alpha == alpha);
        // Outside a frame it does nothing.
        const int ended = g.FrameCountEnded;
        anvil::ui::end_failed_frame();
        CHECK(g.FrameCountEnded == ended);
    });

    // A setting's control (src/ui/setting_field.hpp), as both apps' hosts draw it.
    run("setting field: a step button commits once, and the value stays inside its limits", [] {
        anvil::ui::NumberField field;
        field.has_min = field.has_max = true;
        field.min = {0, 0.0};
        field.max = {10, 0.0};
        field.step = {1, 0.0};
        anvil::ui::Number value{9, 0.0};
        anvil::ui::FieldEdits edits;
        int commits = 0;
        const auto body = [&] {
            ImGui::SetNextItemWidth(160);
            if (anvil::ui::number_field("Level", field, value, edits, "p/level")) ++commits;
        };
        frame(ImVec2(-100, -100), body);
        const std::vector<ImRect> plus = items("+");
        CHECK(plus.size() == 1 && items("-").size() == 1);
        if (plus.size() != 1) return;
        click(plus[0].GetCenter(), body);
        CHECK(commits == 1 && value.integer == 10 && edits.numbers.empty());
        // At the limit a step changes nothing, so nothing is written.
        click(plus[0].GetCenter(), body);
        CHECK(commits == 1 && value.integer == 10 && edits.numbers.empty());
        // Without a step there are no buttons (the overlay's field).
        field.step = {};
        frame(ImVec2(-100, -100), body);
        CHECK(items("+").empty() && items("-").empty());
    });

    run("setting field: a number typed is the player's once the field is left, clamped", [] {
        anvil::ui::NumberField field;
        field.has_max = true;
        field.max = {50, 0.0};
        anvil::ui::Number value{3, 0.0};
        anvil::ui::FieldEdits edits;
        int commits = 0;
        const auto body = [&] {
            ImGui::SetNextItemWidth(160);
            if (anvil::ui::number_field("Level", field, value, edits, "p/level")) ++commits;
        };
        frame(ImVec2(-100, -100), body);
        const std::vector<ImRect> input = items("Level");
        CHECK(input.size() == 1);
        if (input.size() != 1) return;
        ImGuiIO& keys = ImGui::GetIO();
        click(input[0].GetCenter(), body);
        keys.AddKeyEvent(ImGuiMod_Ctrl, true);
        keys.AddKeyEvent(ImGuiKey_A, true);
        frame(ImVec2(-100, -100), body);
        keys.AddKeyEvent(ImGuiKey_A, false);
        keys.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame(ImVec2(-100, -100), body);
        keys.AddInputCharactersUTF8("70");
        frame(ImVec2(-100, -100), body);
        // Being typed: not the player's value yet.
        CHECK(commits == 0 && value.integer == 3);
        keys.AddKeyEvent(ImGuiKey_Enter, true);
        frame(ImVec2(-100, -100), body);
        keys.AddKeyEvent(ImGuiKey_Enter, false);
        frame(ImVec2(-100, -100), body);
        CHECK(commits == 1 && value.integer == 50 && edits.numbers.empty());
    });

    run("setting field: a slider between two limits commits when it is let go", [] {
        anvil::ui::NumberField field;
        field.integer = false;
        field.has_min = field.has_max = true;
        field.min = {0, 0.0};
        field.max = {0, 2.0};
        field.slider = true;
        anvil::ui::Number value{0, 0.5};
        anvil::ui::FieldEdits edits;
        int commits = 0;
        const auto body = [&] {
            ImGui::SetNextItemWidth(160);
            if (anvil::ui::number_field("Speed", field, value, edits, "p/speed")) ++commits;
        };
        frame(ImVec2(-100, -100), body);
        const std::vector<ImRect> slider = items("Speed");
        CHECK(slider.size() == 1 && items("+").empty());
        if (slider.size() != 1) return;
        const ImVec2 right(slider[0].Max.x - 1.0f, slider[0].GetCenter().y);
        frame(right, body);
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        frame(right, body);
        frame(right, body);
        CHECK(commits == 0 && value.real == 0.5 && edits.numbers.count("p/speed") == 1);  // held down: not written yet
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame(right, body);
        frame(ImVec2(-100, -100), body);
        CHECK(commits == 1 && value.real == 2.0 && edits.numbers.empty());
        // With one limit only it is a field, slider or not.
        field.has_min = false;
        frame(ImVec2(-100, -100), body);
        CHECK(items("Speed").size() == 1);
    });

    run("setting field: a choice returns the option picked, and nothing for the one it has", [] {
        const std::vector<std::string> options = {"Low", "High"};
        int index = 0;
        int picks = 0;
        ImGuiID combo_id = 0;  // a combo reports no label to the test hooks
        const auto body = [&] {
            ImGui::SetNextItemWidth(160);
            combo_id = ImGui::GetID("Quality");
            if (anvil::ui::choice_field("Quality", options, index, "?")) ++picks;
        };
        frame(ImVec2(-100, -100), body);
        CHECK(g_item_rects.count(combo_id) == 1);
        if (g_item_rects.count(combo_id) != 1) return;
        const std::vector<ImRect> combo = {g_item_rects[combo_id]};
        click(combo[0].GetCenter(), body);
        std::vector<ImRect> high = items("High");
        CHECK(high.size() == 1 && items("Low").size() == 1);
        if (high.size() != 1) return;
        click(high[0].GetCenter(), body);
        CHECK(picks == 1 && index == 1);
        click(combo[0].GetCenter(), body);
        high = items("High");
        CHECK(high.size() == 1);
        if (high.size() != 1) return;
        click(high[0].GetCenter(), body);
        CHECK(picks == 1 && index == 1);
    });

    run("setting field: a text is the player's on Enter, and an unchanged one writes nothing", [] {
        std::string value;
        anvil::ui::FieldEdits edits;
        int commits = 0;
        const auto body = [&] {
            if (anvil::ui::text_field("Name", value, edits, "p/name", 200.0f)) ++commits;
        };
        frame(ImVec2(-100, -100), body);
        const std::vector<ImRect> input = items("Name");
        CHECK(input.size() == 1 && std::fabs(input[0].GetWidth() - 200.0f) < 1.0f);
        if (input.size() != 1) return;
        ImGuiIO& keys = ImGui::GetIO();
        const auto enter = [&] {
            keys.AddKeyEvent(ImGuiKey_Enter, true);
            frame(ImVec2(-100, -100), body);
            keys.AddKeyEvent(ImGuiKey_Enter, false);
            frame(ImVec2(-100, -100), body);
        };
        click(input[0].GetCenter(), body);
        keys.AddInputCharactersUTF8("abc");
        frame(ImVec2(-100, -100), body);
        CHECK(commits == 0 && value.empty());
        enter();
        CHECK(commits == 1 && value == "abc");
        click(input[0].GetCenter(), body);
        enter();
        CHECK(commits == 1 && value == "abc");
        // What the host's source holds shows again when nothing is being typed.
        value = "from the file";
        frame(ImVec2(-100, -100), body);
        frame(ImVec2(-100, -100), body);
        CHECK(edits.texts["p/name"] == "from the file");
    });

    run("setting field: a yes/no toggle switches at once; values as a row's note reads them", [] {
        bool on = false;
        int switched = 0;
        const auto body = [&] {
            if (anvil::ui::flag_field("Show the minimap", on)) ++switched;
        };
        frame(ImVec2(-100, -100), body);
        const std::vector<ImRect> toggle = items("##bool");
        CHECK(toggle.size() == 1);
        if (toggle.size() != 1) return;
        click(toggle[0].GetCenter(), body);
        CHECK(switched == 1 && on);
        click(toggle[0].GetCenter(), body);
        CHECK(switched == 2 && !on);
        CHECK(anvil::ui::shown_flag(true) == "on" && anvil::ui::shown_flag(false) == "off");
        CHECK(anvil::ui::shown_option("High", "high") == "High" && anvil::ui::shown_option("", "high") == "high");
        CHECK(anvil::ui::shown_key("Ctrl+F12") == "Ctrl+F12" && anvil::ui::shown_key("") == "no key");
    });

    ImGui::DestroyContext();
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
