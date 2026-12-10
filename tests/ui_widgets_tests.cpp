// The shared widgets of the Plugins tab (src/ui/plugin_widgets.hpp,
// src/ui/forge_widgets.hpp) and the tab itself (src/ui/plugins_view.cpp),
// drawn in a Dear ImGui context without a window or renderer: the mouse is
// posted and the frame's windows are read back. This test's Dear ImGui is
// built with the test engine's hooks (CMakeLists.txt), which report every
// item's rectangle and label as it is drawn. It also ends a frame an
// exception left half drawn (src/ui/frame_recovery.hpp).
#include "i18n/translate.hpp"
#include "ui/fonts.hpp"
#include "ui/forge_widgets.hpp"
#include "ui/frame_recovery.hpp"
#include "ui/origin_view.hpp"
#include "ui/plugin_widgets.hpp"
#include "ui/plugins_host.hpp"
#include "ui/plugins_view.hpp"
#include "ui/setting_field.hpp"
#include "ui/whats_new_view.hpp"

#include "test_support.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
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

// A host whose local actions draw nothing (the overlay without a newer listed
// version) or end on a SameLine (the Manager's Update without Remove...), and
// that records where the detail's notes start, the first thing under a warning.
struct WarningHost final : anvil::ui::PluginsHost {
    bool update = false;
    float notes_y = 0;
    bool read_only() const override { return false; }
    void apply(const std::vector<anvil::ui::Edit>&, anvil::ui::OnRefusal) override {}
    bool known(std::size_t) const override { return true; }
    void draw_setting_control(std::size_t, std::size_t, bool) override {}
    std::string shown_value(std::size_t, std::size_t, const std::string& value) const override { return value; }
    void draw_local_actions(std::size_t) override {
        if (!update) return;
        ImGui::Button("Update");
        ImGui::SameLine();
    }
    void draw_notes(std::size_t) override { notes_y = ImGui::GetCursorScreenPos().y; }
};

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

// An app's shell over the shared host logic (src/ui/plugins_host.hpp): it gives
// the facts of its plugins from mods and records what it is asked to carry out.
struct ShellHost final : anvil::ui::ModsHost {
    anvil::ui::Snapshot snapshot;
    anvil::ui::PluginsTab plugins_tab;
    std::vector<std::optional<anvil::ui::ModEntry>> mods;  // by the snapshot's index
    bool game = false;
    bool list = false;
    bool list_switch = true;
    std::string offer, offer_of;
    std::vector<std::pair<std::string, bool>> approvals;  // the question's title, the offer
    std::vector<std::pair<std::size_t, bool>> revoked;    // the plugin, declined

    bool read_only() const override { return false; }
    void apply(const std::vector<anvil::ui::Edit>&, anvil::ui::OnRefusal) override {}
    bool known(std::size_t) const override { return true; }
    void draw_setting_control(std::size_t, std::size_t, bool) override {}
    std::string shown_value(std::size_t, std::size_t, const std::string& value) const override { return value; }
    bool in_game() const override { return game; }

    const anvil::ui::Snapshot& model() const override { return snapshot; }
    anvil::ui::PluginsTab& tab() override { return plugins_tab; }
    std::optional<anvil::ui::ModEntry> mod_entry(std::size_t i) const override { return mods[i]; }
    LocalFacts local_facts(std::size_t) const override { return {true, "Ada"}; }
    bool list_on() const override { return list; }
    bool has_list_switch() const override { return list_switch; }
    void ask_approve(std::size_t, const anvil::ui::ModEntry&, anvil::ui::Confirm question, bool offer_it) override {
        approvals.emplace_back(question.title, offer_it);
    }
    std::function<void()> revoke_action(std::size_t i, bool declined) override {
        return [this, i, declined] { revoked.emplace_back(i, declined); };
    }
    std::string& offer_id() override { return offer; }
    const std::string& offer_version() const override { return offer_of; }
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
    // The player's own value over the default: what Reset to defaults takes back.
    s.own = true;
    s.underneath = "1";
    p.settings.push_back(s);
    anvil::ui::Snapshot snapshot;
    snapshot.plugins.push_back(p);
    return snapshot;
}

}  // namespace

anvil_test::Sequence main_sequence() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800, 600);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;  // no renderer: the atlas is never uploaded
    io.Fonts->AddFontDefault();
    ImGui::GetCurrentContext()->TestEngineHookItems = true;

    co_yield "fonts: without Segoe UI the text's font still has the player's language (#822)";
    anvil_test::guarded([&] {
        // The overlay's subset for Japanese, and a fonts' folder with none of Windows' fonts.
        std::ifstream file(ANVIL_SOURCE_DIR "/src/i18n/fonts/anvil-cjk-jp.otf", std::ios::binary);
        static const std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        CHECK(bytes.size() > 1000);
        const anvil::i18n::FontData japanese{bytes.data(), bytes.size()};
        const std::filesystem::path nowhere = "no-such-folder";
        float size = 19.0f;
        ImFont* font = anvil::ui::add_text_font(*io.Fonts, nowhere, size, 1.0f, japanese);
        CHECK((font != nullptr && size == 13.0f));
        CHECK((font->IsGlyphInFont('A') && font->IsGlyphInFont(0x306E)));  // hiragana no
        // A language without a subset: the letters alone.
        size = 19.0f;
        font = anvil::ui::add_text_font(*io.Fonts, nowhere, size, 1.0f, {});
        CHECK((font != nullptr && font->IsGlyphInFont('A') && !font->IsGlyphInFont(0x306E)));
        CHECK(anvil::ui::add_font(*io.Fonts, nowhere / "seguisb.ttf", 19.0f, 1.0f, japanese) == nullptr);
    });

    co_yield "toggle: the refusal shows over the track and the word, also disabled";
    anvil_test::guarded([] {
        const char* tip = "The overlay needs it, so it stays on here.";
        ImVec2 cell, word_min, word_max;
        float frame_h = 0, track_w = 0;
        bool with_tip = true;
        const auto body = [&] {
            ImGui::SetCursorScreenPos(ImVec2(20, 20));
            cell = ImGui::GetCursorScreenPos();
            frame_h = ImGui::GetFrameHeight();
            track_w = anvil::ui::toggle_track_width(false);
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
        CHECK(word_min.x > cell.x + track_w);  // the word is the last item, right of the track
        CHECK(at(ImVec2(cell.x + track_w * 0.5f, cell.y + frame_h * 0.5f)));          // the track
        CHECK(at(ImVec2((word_min.x + word_max.x) * 0.5f, cell.y + frame_h * 0.5f)));  // the word
        CHECK(!at(ImVec2(word_max.x + 30, cell.y + frame_h * 0.5f)));                  // right of the word
        CHECK(!at(ImVec2(cell.x + track_w * 0.5f, cell.y + frame_h + 20)));            // under the track
        with_tip = false;
        CHECK(!at(ImVec2(cell.x + track_w * 0.5f, cell.y + frame_h * 0.5f)));
    });

    co_yield "toggle: without a word the tip shows over the track";
    anvil_test::guarded([] {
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

    co_yield "strong_wrapped: a notice's title wraps short of its close button";
    anvil_test::guarded([] {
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

    co_yield "plugin header: the switch never lies over Reset or Remove, at any pane width";
    anvil_test::guarded([] {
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
                CHECK((toggle.size() == 1 && reset.size() == 1 && remove.size() == 1));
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
                CHECK((host.applied.size() == 1 && host.applied[0].size() == 1 && host.applied[0][0].key() == "tuning" &&
                      !host.applied[0][0].on));
                CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
            }
        }
        anvil::i18n::set_language(anvil::i18n::Language::English);
    });

    co_yield "origin card: each case's title, line, links and checkbox";
    anvil_test::guarded([] {
        using anvil::ui::OriginCase;
        using anvil::ui::OriginPlace;
        using anvil::ui::origin_card;
        using anvil::ui::WithdrawalKind;
        const auto reviewed = origin_card(listed(), OriginPlace::Detail);
        CHECK((reviewed.which == OriginCase::Listed && reviewed.title == "On the Anvil team's list"));
        CHECK(line_text(reviewed) == "The team read the code of this exact version. Code: example/fixture-plugin @3f9c2a7");
        CHECK((link_count(reviewed) == 2 && reviewed.line[1].url == kRepository &&
              reviewed.line[3].url == std::string(kRepository) + "/tree/" + kCommit));
        const auto baseline = origin_card(listed(anvil::ui::ListBasis::Baseline), OriginPlace::Prompt);
        CHECK(line_text(baseline) == "One of the team's own plugins. Code: example/fixture-plugin @3f9c2a7");
        const auto declared = origin_card(anvil::ui::declared_origin(kRepository), OriginPlace::Prompt);
        CHECK((declared.which == OriginCase::Declared && declared.title == "Not on the team's list"));
        CHECK(line_text(declared) == "The author links to github.com/example/fixture-plugin, but nobody has checked it.");
        CHECK((link_count(declared) == 1 && declared.checkbox.empty()));
        const auto none_prompt = origin_card(anvil::ui::declared_origin(""), OriginPlace::Prompt);
        const auto none_install = origin_card(anvil::ui::declared_origin(""), OriginPlace::Install);
        const auto none_detail = origin_card(anvil::ui::declared_origin(""), OriginPlace::Detail);
        CHECK((none_prompt.title == "No source code" && link_count(none_prompt) == 0));
        CHECK(line_text(none_prompt) == "Nobody can check what this plugin does. Only approve it if you trust where you got it.");
        CHECK(line_text(none_install) == "Nobody can check what this plugin does. Only install it if you trust where you got it.");
        CHECK(line_text(none_detail) == "Nobody can check what this plugin does.");
        const auto security = origin_card(withdrawn(WithdrawalKind::Security), OriginPlace::Prompt);
        CHECK((security.which == OriginCase::Withdrawn && security.title == "Withdrawn from the team's list · security problem"));
        CHECK(line_text(security) == "The Anvil team pulled this version on 2026-12-05. We don't recommend approving it.");
        CHECK((security.reason == "Crashes on load." && security.checkbox.empty()));
        CHECK(origin_card(withdrawn(WithdrawalKind::Crash), OriginPlace::Install).title == "Withdrawn from the team's list · crashes the game");
        CHECK(line_text(origin_card(withdrawn(WithdrawalKind::Crash), OriginPlace::Install)) ==
              "The Anvil team pulled this version on 2026-12-05. We don't recommend installing it.");
        CHECK(origin_card(withdrawn(WithdrawalKind::Gameplay), OriginPlace::Detail).title == "Withdrawn from the team's list · breaks the game");
        CHECK(origin_card(withdrawn(WithdrawalKind::Other), OriginPlace::Detail).title == "Withdrawn from the team's list");
        CHECK(line_text(origin_card(withdrawn(WithdrawalKind::Other), OriginPlace::Detail)) == "The Anvil team pulled this version on 2026-12-05.");
        const auto kept = origin_card(withdrawn(WithdrawalKind::Crash, true), OriginPlace::Detail);
        CHECK((kept.which == OriginCase::WithdrawnKept && kept.title == "Withdrawn · crashes the game · you kept it"));
        CHECK(line_text(kept) == "No more reminders at start.");
        CHECK(origin_card(withdrawn(WithdrawalKind::Other, true), OriginPlace::Detail).title == "Withdrawn · you kept it");
        const auto harmful = origin_card(blocked(), OriginPlace::Prompt);
        CHECK((harmful.which == OriginCase::Blocked && harmful.title == "Known to be harmful"));
        CHECK((line_text(harmful) == "Never on the Anvil team's list. Flagged on 2026-12-07." && harmful.reason == "Sends files away."));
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
        CHECK((standard.title == "Part of Anvil" && line_text(standard) == "Comes with Anvil itself."));
    });

    co_yield "runs_of: the placeholders become the links, in the translation's order";
    anvil_test::guarded([] {
        const std::vector<anvil::ui::Run> links{{"repo", "https://a"}, {"@abc", "https://b"}};
        const std::vector<anvil::ui::Run> runs = anvil::ui::runs_of("{1} at {0}.", links);
        CHECK((runs.size() == 4 && runs[0].url == "https://b" && runs[1].text == " at " && runs[2].url == "https://a" &&
              runs[3].text == "." && runs[3].url.empty()));
        // A link without text (no commit) leaves nothing; an unknown placeholder stays text.
        const std::vector<anvil::ui::Run> none = anvil::ui::runs_of("Code: {0} {1} {2}", {{"repo", "https://a"}, {}});
        CHECK((none.size() == 3 && none[1].url == "https://a" && none[2].text == "  {2}"));
        CHECK(anvil::ui::shown_url("https://github.com/example/x/") == "github.com/example/x");
    });

    co_yield "dialog row: Cancel first, the action last, both at the right edge";
    anvil_test::guarded([] {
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
            CHECK((cancel.size() == 1 && act.size() == 1));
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

    co_yield "prompt buttons: Approve, a danger Approve anyway, and a blocked hash waits for its checkbox";
    anvil_test::guarded([] {
        anvil::ui::PluginPrompt prompt;
        prompt.origin = anvil::ui::declared_origin(kRepository);
        bool ack = false;
        anvil::ui::DialogAnswer answer = anvil::ui::DialogAnswer::None;
        const auto body = [&] {
            const anvil::ui::DialogAnswer a = anvil::ui::prompt_buttons(prompt, ack, true);
            if (a != anvil::ui::DialogAnswer::None) answer = a;
        };
        frame(ImVec2(-100, -100), body);
        CHECK((items("Approve").size() == 1 && items("Approve anyway").empty()));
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

    co_yield "prompt chips: changes the game, modules and hooks, counted";
    anvil_test::guarded([] {
        anvil::ui::PluginPrompt prompt;
        prompt.origin.level = anvil::ui::SourceLevel::Verified;  // on the team's list
        prompt.changes_game = true;
        prompt.modules = 3;
        prompt.hooks = 1;
        const std::vector<anvil::ui::FactChip> chips = anvil::ui::prompt_chips(prompt);
        CHECK((chips.size() == 3 && chips[0].text == "Changes the game" && chips[0].warn));
        CHECK((chips.size() == 3 && chips[1].text == "3 modules" && chips[2].text == "1 game hook"));
        prompt.changes_game = false;
        prompt.modules = 0;
        prompt.hooks = 0;
        const std::vector<anvil::ui::FactChip> calm = anvil::ui::prompt_chips(prompt);
        CHECK((calm.size() == 1 && calm[0].text == "Doesn't change the game" && !calm[0].warn));
        CHECK(anvil::ui::prompt_byline("Fixture", "Hello") == "by Fixture · from the mod Hello");
        CHECK(anvil::ui::prompt_byline("Fixture", "") == "by Fixture · from a zip");
        CHECK(anvil::ui::prompt_byline("", "Hello") == "from the mod Hello");
        CHECK(anvil::ui::mod_detail("Hello", "3290499798") == "Hello (Workshop 3290499798)");
        CHECK(anvil::ui::mod_detail("Hello", "") == "Hello (local mod)");
    });

    co_yield "prompt chips: a declaration is the team's statement only on its list or from Anvil";
    anvil_test::guarded([] {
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
            CHECK((chip(backed, false).text == "Doesn't change the game" && chip(backed, false).tip.empty()));
            CHECK((chip(backed, true).text == "Changes the game" && chip(backed, true).warn));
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
            CHECK((calm.text == "Its own claim: doesn't change the game" && !calm.warn));
            CHECK(calm.tip == "Nobody has checked this. Anvil doesn't keep it out of ironman and multiplayer.");
            const anvil::ui::FactChip changes = chip(own, true);
            CHECK((changes.text == "Its own claim: changes the game" && changes.warn));
            CHECK(changes.tip == "Kept out of ironman and multiplayer unless you allow it there.");
        }
    });

    co_yield "needs a look: a pill selects its plugin";
    anvil_test::guarded([] {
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

    co_yield "the From mods section page: its header link opens it; the switch asks, or turns off at once (#661)";
    anvil_test::guarded([] {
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
        CHECK((host.written.empty() && items("Turn off").size() == 1));
    });

    co_yield "detail: the origin card's link goes to the host";
    anvil_test::guarded([] {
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
        CHECK((host.opened.size() == 1 && host.opened[0] == kRepository));
    });

    co_yield "end_failed_frame: a frame an exception left half drawn pops what it pushed and reports no user error";
    anvil_test::guarded([] {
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
        CHECK((style.Colors[ImGuiCol_Text].x == text.x && style.Colors[ImGuiCol_Text].y == text.y));
        CHECK(style.Alpha == alpha);
        CHECK((style.WindowPadding.x == padding.x && style.WindowPadding.y == padding.y));
        // Not reported as the code's mismatched Begin/End (a plain EndFrame() logs "Missing End()").
        CHECK(std::strstr(g.DebugLogBuf.c_str(), "[imgui-error]") == nullptr);
        // ImGui's own recovery settings are back as they were.
        CHECK((g.IO.ConfigErrorRecovery && g.IO.ConfigErrorRecoveryEnableAssert &&
              g.IO.ConfigErrorRecoveryEnableDebugLog && g.IO.ConfigErrorRecoveryEnableTooltip));
        // The next frame starts from the default style and shows no "Missing End()" tooltip.
        frame(ImVec2(10, 10), [] { ImGui::TextUnformatted("after"); });
        CHECK(shown_tooltip().empty());
        CHECK((g.ColorStack.Size == 0 && g.DisabledStackSize == 0));
        CHECK(style.Alpha == alpha);
        // Outside a frame it does nothing.
        const int ended = g.FrameCountEnded;
        anvil::ui::end_failed_frame();
        CHECK(g.FrameCountEnded == ended);
    });

    // A setting's control (src/ui/setting_field.hpp), as both apps' hosts draw it.
    co_yield "setting field: a step button commits once, and the value stays inside its limits";
    anvil_test::guarded([] {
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
        CHECK((plus.size() == 1 && items("-").size() == 1));
        if (plus.size() != 1) return;
        click(plus[0].GetCenter(), body);
        CHECK((commits == 1 && value.integer == 10 && edits.numbers.empty()));
        // At the limit a step changes nothing, so nothing is written.
        click(plus[0].GetCenter(), body);
        CHECK((commits == 1 && value.integer == 10 && edits.numbers.empty()));
        // Without a step there are no buttons (the overlay's field).
        field.step = {};
        frame(ImVec2(-100, -100), body);
        CHECK((items("+").empty() && items("-").empty()));
    });

    co_yield "setting field: a number typed is the player's once the field is left, clamped";
    anvil_test::guarded([] {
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
        CHECK((commits == 0 && value.integer == 3));
        keys.AddKeyEvent(ImGuiKey_Enter, true);
        frame(ImVec2(-100, -100), body);
        keys.AddKeyEvent(ImGuiKey_Enter, false);
        frame(ImVec2(-100, -100), body);
        CHECK((commits == 1 && value.integer == 50 && edits.numbers.empty()));
    });

    co_yield "setting field: a slider between two limits commits when it is let go";
    anvil_test::guarded([] {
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
        CHECK((slider.size() == 1 && items("+").empty()));
        if (slider.size() != 1) return;
        const ImVec2 right(slider[0].Max.x - 1.0f, slider[0].GetCenter().y);
        frame(right, body);
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        frame(right, body);
        frame(right, body);
        CHECK((commits == 0 && value.real == 0.5 && edits.numbers.count("p/speed") == 1));  // held down: not written yet
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame(right, body);
        frame(ImVec2(-100, -100), body);
        CHECK((commits == 1 && value.real == 2.0 && edits.numbers.empty()));
        // With one limit only it is a field, slider or not.
        field.has_min = false;
        frame(ImVec2(-100, -100), body);
        CHECK(items("Speed").size() == 1);
    });

    co_yield "setting field: a choice returns the option picked, and nothing for the one it has";
    anvil_test::guarded([] {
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
        CHECK((high.size() == 1 && items("Low").size() == 1));
        if (high.size() != 1) return;
        click(high[0].GetCenter(), body);
        CHECK((picks == 1 && index == 1));
        click(combo[0].GetCenter(), body);
        high = items("High");
        CHECK(high.size() == 1);
        if (high.size() != 1) return;
        click(high[0].GetCenter(), body);
        CHECK((picks == 1 && index == 1));
    });

    co_yield "setting field: a text is the player's on Enter, and an unchanged one writes nothing";
    anvil_test::guarded([] {
        std::string value;
        anvil::ui::FieldEdits edits;
        int commits = 0;
        const auto body = [&] {
            if (anvil::ui::text_field("Name", value, edits, "p/name", 200.0f)) ++commits;
        };
        frame(ImVec2(-100, -100), body);
        const std::vector<ImRect> input = items("Name");
        CHECK((input.size() == 1 && std::fabs(input[0].GetWidth() - 200.0f) < 1.0f));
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
        CHECK((commits == 0 && value.empty()));
        enter();
        CHECK((commits == 1 && value == "abc"));
        click(input[0].GetCenter(), body);
        enter();
        CHECK((commits == 1 && value == "abc"));
        // What the host's source holds shows again when nothing is being typed.
        value = "from the file";
        frame(ImVec2(-100, -100), body);
        frame(ImVec2(-100, -100), body);
        CHECK(edits.texts["p/name"] == "from the file");
    });

    co_yield "setting field: a yes/no toggle switches at once; values as a row's note reads them";
    anvil_test::guarded([] {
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
        CHECK((switched == 1 && on));
        click(toggle[0].GetCenter(), body);
        CHECK((switched == 2 && !on));
        CHECK((anvil::ui::shown_flag(true) == "on" && anvil::ui::shown_flag(false) == "off"));
        CHECK((anvil::ui::shown_option("High", "high") == "High" && anvil::ui::shown_option("", "high") == "high"));
        CHECK((anvil::ui::shown_key("Ctrl+F12") == "Ctrl+F12" && anvil::ui::shown_key("") == "no key"));
    });

    // The host logic both apps share (src/ui/plugins_host.hpp).
    co_yield "host: the state of a plugin from a mod, in the overlay's words and in the Manager's";
    anvil_test::guarded([] {
        using anvil::ui::ModState;
        using Two = std::pair<std::string, std::string>;
        anvil::ui::ModEntry m;
        m.version = "2.4.0";
        m.approved_version = "2.3.0";
        const auto both = [&](ModState state) {
            m.state = state;
            return std::pair(anvil::ui::mod_state_text(m, true), anvil::ui::mod_state_text(m, false));
        };
        CHECK(both(ModState::Conflict) == Two("conflict", "conflict: does not load"));
        CHECK(both(ModState::Shadowed) ==
              Two("a local plugin wins", "a plugin in anvil/plugins has this id and loads instead"));
        CHECK(both(ModState::Invalid) == Two("cannot be approved", "cannot be approved: does not load"));
        CHECK(both(ModState::Pending) == Two("waits for approval", "waits for approval: does not load"));
        // Approved: the overlay knows whether it runs, the Manager why the next start leaves it out.
        CHECK(both(ModState::Approved) == Two("approved", "approved: loads"));
        m.loads = true;
        CHECK(anvil::ui::mod_state_text(m, true) == "approved, loaded");
        m.loads = false;
        m.not_loading = "it needs anvil-game";
        CHECK(anvil::ui::mod_state_text(m, false) == "approved, but it needs anvil-game");
        // What the player decided in this game comes first there.
        m.revoked_next = true;
        CHECK(anvil::ui::mod_state_text(m, true) == "revoked from the next start");
        m.approved_next = true;
        CHECK(anvil::ui::mod_state_text(m, true) == "approved for the next start");
    });

    co_yield "host: where the approval of a plugin from a mod stands";
    anvil_test::guarded([] {
        using anvil::ui::ModState;
        anvil::ui::PluginSnap p;
        p.origin = anvil::ui::Origin::FromMod;
        anvil::ui::ModEntry m;
        m.version = "2.4.0";
        m.can_approve = true;
        m.reason = "the reason";
        // Waiting: a warning that says what waits, without the reason.
        anvil::ui::ModApproval a = anvil::ui::mod_approval(m, p, false, false);
        CHECK((a.shown && a.tone == anvil::ui::Tone::Warn && a.state == anvil::ui::waits_text("", "") && a.details.empty()));
        CHECK((a.can_approve && !a.can_revoke && !a.disabled));
        m.state = ModState::UpdatePending;
        m.approved_version = "2.3.0";
        a = anvil::ui::mod_approval(m, p, true, false);
        CHECK((a.state == anvil::ui::waits_text("2.4.0", "2.3.0") && a.disabled));
        // A conflict: the state, the reason, and the other mods in both apps.
        m.state = ModState::Conflict;
        m.others = "Other Mod";
        for (const bool in_game : {false, true}) {
            a = anvil::ui::mod_approval(m, p, false, in_game);
            CHECK((a.shown && a.tone == anvil::ui::Tone::Warn && a.state == anvil::ui::mod_state_text(m, in_game)));
            CHECK(a.details == (std::vector<std::string>{"the reason", "Other mods with this id: Other Mod"}));
        }
        // What `anvil check` finds follows them; a state that cannot load is an error.
        m.state = ModState::Invalid;
        m.others.clear();
        m.problems = {"plugin.toml: no version"};
        a = anvil::ui::mod_approval(m, p, false, false);
        CHECK((a.tone == anvil::ui::Tone::Bad && a.details == (std::vector<std::string>{"the reason", "plugin.toml: no version"})));
        // Approved and loading: nothing to say, and Revoke as a text button.
        m = {};
        m.state = ModState::Approved;
        m.loads = true;
        m.can_revoke = true;
        p.approved = true;
        a = anvil::ui::mod_approval(m, p, false, true);
        CHECK((!a.shown && a.can_revoke && !a.can_approve));
        // A version the team warns about: its Revoke is the danger button under the origin card.
        p.source.blocked = anvil::ui::Blocked{"2026-12-07", "harmful"};
        CHECK(!anvil::ui::mod_approval(m, p, false, true).can_revoke);
        // Approved in this game: nothing more to approve.
        m = {};
        m.can_approve = true;
        m.approved_next = true;
        a = anvil::ui::mod_approval(m, p, false, true);
        CHECK((!a.shown && !a.can_approve));
    });

    co_yield "host: the approval line under a plugin from a mod";
    anvil_test::guarded([] {
        using anvil::ui::ApprovalLine;
        anvil::ui::PluginSnap p;
        p.approved = p.approved_in_effect = true;
        anvil::ui::ModEntry m;
        m.state = anvil::ui::ModState::Approved;
        CHECK(!anvil::ui::mod_approval_line(m, p));  // no approval on file
        m.approval = true;
        m.approved_date = "2026-11-09T18:02:11Z";
        CHECK(anvil::ui::mod_approval_line(m, p) == (ApprovalLine{"2026-11-09", false, false}));
        // The Manager: the next start makes the approved copy first.
        m.copy_missing = true;
        CHECK(anvil::ui::mod_approval_line(m, p) == (ApprovalLine{"2026-11-09", true, false}));
        m.copy_missing = false;
        // Approved since the start, by the team's list.
        p.approved_in_effect = false;
        p.approved_by_list = true;
        CHECK(anvil::ui::mod_approval_line(m, p) == (ApprovalLine{"2026-11-09", true, true}));
        // A hold keeps it out (ADR 0016 A2): it does not load at the next start, whatever the copy.
        const anvil::ui::LoadState loads = p.next;
        p.next.why = anvil::ui::LoadState::Why::Held;
        m.copy_missing = true;
        CHECK(anvil::ui::mod_approval_line(m, p) == (ApprovalLine{"2026-11-09", false, true}));
        p.next = loads;
        m.copy_missing = false;
        // An older approval of a plugin that waits again says nothing.
        m.state = anvil::ui::ModState::Pending;
        CHECK(!anvil::ui::mod_approval_line(m, p));
        // The overlay: approved in this game, before any date is on file.
        m.approval = false;
        m.approved_next = true;
        CHECK(anvil::ui::mod_approval_line(m, p) == (ApprovalLine{"", true, true}));
    });

    co_yield "host: the approval prompt and the Revoke question";
    anvil_test::guarded([] {
        anvil::ui::ModEntry m;
        m.id = "hello";
        m.mod = "Hello Mod";
        m.workshop_id = "3290499798";
        m.authors = "Ada";
        m.version = "2.4.0";
        m.hash = "abc123";
        m.changes_game = true;
        m.modules = 2;
        m.hooks = 3;
        anvil::ui::OriginFacts origin;
        origin.level = anvil::ui::SourceLevel::Verified;
        anvil::ui::Confirm c = anvil::ui::approve_confirm(m, "Hello", origin);
        CHECK((c.title == "New plugin from a mod" && c.button == "Approve" && c.prompt.has_value() && !c.action));
        CHECK(c.lines.empty());
        if (!c.prompt) return;
        CHECK((c.prompt->name == "Hello" && c.prompt->version == "2.4.0" && c.prompt->old_version.empty()));
        CHECK(c.prompt->byline == anvil::ui::prompt_byline("Ada", "Hello Mod"));
        CHECK((c.prompt->changes_game && c.prompt->modules == 2 && c.prompt->hooks == 3));
        CHECK(c.prompt->origin.level == anvil::ui::SourceLevel::Verified);
        CHECK(c.prompt->details == (std::vector<std::pair<std::string, std::string>>{
                                       {"ID", "hello"}, {"Mod", anvil::ui::mod_detail("Hello Mod", "3290499798")}, {"Files hash", "abc123"}}));
        m.state = anvil::ui::ModState::UpdatePending;
        m.approved_version = "2.3.0";
        c = anvil::ui::approve_confirm(m, "Hello", origin);
        CHECK((c.title == "Plugin update from a mod" && c.prompt && c.prompt->old_version == "2.3.0"));
        // A plugin that presents itself as a listed one from another Workshop item: a banner under the card.
        m.imitates = "bellows";
        c = anvil::ui::approve_confirm(m, "Hello", origin);
        CHECK(c.lines == std::vector<std::string>{anvil::ui::imitation_text("bellows", false)});
        CHECK((c.lines.size() == 1 && c.lines[0] == "It presents itself as bellows, but it is not the Workshop item the team's list names "
                                                   "for bellows. Its name, authors and repository are what the mod says: Anvil cannot "
                                                   "check them."));
        // From a local mod (GOG, an author's own build) there is no Workshop item to speak of.
        m.workshop_id.clear();
        c = anvil::ui::approve_confirm(m, "Hello", origin);
        CHECK((c.lines.size() == 1 && c.lines[0] == anvil::ui::imitation_text("bellows", true) &&
               c.lines[0].find("Workshop") == std::string::npos && c.lines[0].starts_with("It has the name of bellows, ")));
        m.workshop_id = "3290499798";
        m.imitates.clear();
        // The card offers the opt-in for a version the list would approve, with the opt-in off.
        CHECK((anvil::ui::offers_list(false, origin) && !anvil::ui::offers_list(true, origin)));
        CHECK(!anvil::ui::offers_list(false, anvil::ui::OriginFacts{}));

        anvil::ui::Snapshot snapshot;
        anvil::ui::PluginSnap p;
        p.id = "hello";
        p.name = "Hello";
        p.origin = anvil::ui::Origin::FromMod;
        p.approved = true;
        snapshot.plugins = {p};
        anvil::ui::RevokeQuestion q = anvil::ui::revoke_question_of(snapshot, 0, true);
        CHECK((q.declined && q.confirm.title == "Revoke Hello?" && q.confirm.button == "Revoke"));
        CHECK((q.confirm.style == anvil::ui::ActStyle::Danger && q.confirm.lines.size() == 1));
        CHECK(q.confirm.notes == std::vector<std::string>{"The team's list won't approve it again until you do."});
        CHECK(anvil::ui::revoke_question_of(snapshot, 0, false).confirm.notes.empty());
        // From a warning: not the player's refusal, so the list may approve another version.
        snapshot.plugins[0].source.blocked = anvil::ui::Blocked{"2026-12-07", "harmful"};
        q = anvil::ui::revoke_question_of(snapshot, 0, true);
        CHECK((!q.declined && q.confirm.notes.empty()));
    });

    co_yield "host: a shell is asked to approve with the question, and to revoke after a yes";
    anvil_test::guarded([] {
        ShellHost host;
        anvil::ui::PluginSnap waiting;
        waiting.id = "hello";
        waiting.name = "Hello";
        waiting.origin = anvil::ui::Origin::FromMod;
        waiting.source.level = anvil::ui::SourceLevel::Verified;
        anvil::ui::PluginSnap approved = waiting;
        approved.id = "second";
        approved.name = "Second";
        approved.approved = approved.approved_in_effect = true;
        anvil::ui::PluginSnap local;
        local.id = "mine";
        host.snapshot.plugins = {waiting, approved, local};
        anvil::ui::ModEntry first;
        first.mod = "Hello Mod";
        first.version = "1.0.0";
        first.can_approve = true;
        anvil::ui::ModEntry second;
        second.mod = "Hello Mod";
        second.state = anvil::ui::ModState::Approved;
        second.loads = true;
        second.approval = true;
        second.approved_date = "2026-11-09T18:02:11Z";
        second.can_revoke = true;
        host.mods = {first, second, std::nullopt};
        CHECK((!host.can_revoke(0) && host.can_revoke(1) && !host.can_revoke(2)));

        std::size_t shown = 0;
        const auto body = [&] {
            host.draw_facts(shown);
            host.draw_approval(shown);
            host.draw_revoked(shown);
            host.plugins_tab.draw_confirm(host);
        };
        const ImVec2 size(600, 400);
        const auto settle = [&] {  // a banner takes its height on its second frame
            frame(ImVec2(-100, -100), body, size);
            frame(ImVec2(-100, -100), body, size);
        };
        settle();
        std::vector<ImRect> approve = items("Approve...");
        CHECK((approve.size() == 1 && items("Revoke approval...").empty()));
        if (approve.size() != 1) return;
        click(approve[0].GetCenter(), body, size);
        // The version is one the list would approve and the opt-in is off: the shell is told to offer it.
        CHECK(host.approvals == (std::vector<std::pair<std::string, bool>>{{"New plugin from a mod", true}}));
        host.list_switch = false;  // an app without the switch never offers it
        click(approve[0].GetCenter(), body, size);
        CHECK((host.approvals.size() == 2 && !host.approvals.back().second));

        // Revoke asks first; the shell's action runs on a yes, as the player's refusal.
        shown = 1;
        settle();
        const std::vector<ImRect> revoke = items("Revoke approval...");
        CHECK((revoke.size() == 1 && items("Approve...").empty()));
        if (revoke.size() != 1) return;
        click(revoke[0].GetCenter(), body, size);
        frame(ImVec2(-100, -100), body, size);
        CHECK(host.revoked.empty());
        const std::vector<ImRect> yes = items("Revoke");
        CHECK(yes.size() == 1);
        if (yes.size() == 1) click(yes[0].GetCenter(), body, size);
        CHECK(host.revoked == (std::vector<std::pair<std::size_t, bool>>{{1, true}}));

        // The offer on the approved plugin's card: Not now clears it.
        host.offer = "second";
        host.offer_of = "1.0.0";
        settle();
        const std::vector<ImRect> not_now = items("Not now");
        CHECK(not_now.size() == 1);
        if (not_now.size() == 1) click(not_now[0].GetCenter(), body, size);
        CHECK(host.offer.empty());
        // A plugin of anvil/plugins has neither part.
        shown = 2;
        settle();
        CHECK((items("Approve...").empty() && items("Revoke approval...").empty()));
    });

    co_yield "detail: a held local plugin's lines start under its buttons, whatever the host's local actions draw";
    anvil_test::guarded([] {
        anvil::ui::Snapshot snapshot;
        anvil::ui::PluginSnap p;
        p.id = "free-ducats";
        p.name = "Free Ducats";
        p.version = "1.0.2";
        p.next.why = anvil::ui::LoadState::Why::Held;
        p.source = blocked();
        p.hold = anvil::ui::HoldSnap{"", "blocked", "2026-12-07T18:05:11Z", ""};
        snapshot.plugins = {p};
        for (const bool update : {false, true}) {
            WarningHost host;
            host.update = update;
            anvil::ui::PluginsTab tab;
            tab.selected = anvil::ui::entry_key(snapshot, 0);
            const auto body = [&] { tab.draw_panes(snapshot, host); };
            const ImVec2 size(780, 500);
            frame(ImVec2(-100, -100), body, size);
            frame(ImVec2(-100, -100), body, size);
            const std::vector<ImRect> disable = items("Disable");
            CHECK(disable.size() == 1);
            if (disable.size() != 1) continue;
            // "Anvil doesn't load it." and "To load it anyway, use Anvil Manager.": two lines of
            // their own under the buttons, none beside the last one.
            const float below = host.notes_y - disable[0].Max.y;
            CHECK(below >= 2 * ImGui::GetTextLineHeight());
            if (below < 2 * ImGui::GetTextLineHeight()) std::printf("  with Update %d: %g under the buttons\n", update, below);
        }
    });

    co_yield "what's new: the lines wrap inside the pane in every language, and the tag moves under a title it does not fit beside";
    anvil_test::guarded([] {
        // The longest lines of the overlay's own whats-new.json, in English, German and Japanese.
        const std::vector<std::string> notes = {
            "After an update, a short \"What's new\" notice shows the changes once; the panel's What's new tab keeps them.",
            "Nach einem Update zeigt ein kurzer Hinweis \xE2\x80\x9ENeuigkeiten\xE2\x80\x9C die \xC3\x84nderungen einmal an; der "
            "Reiter Neuigkeiten im Panel beh\xC3\xA4lt sie.",
            "\xE6\x9B\xB4\xE6\x96\xB0\xE5\xBE\x8C\xE3\x80\x81\xE3\x80\x8C\xE6\x9B\xB4\xE6\x96\xB0\xE6\x83\x85"
            "\xE5\xA0\xB1\xE3\x80\x8D\xE9\x80\x9A\xE7\x9F\xA5\xE3\x81\xA7\xE5\xA4\x89\xE6\x9B\xB4\xE5\x86\x85"
            "\xE5\xAE\xB9\xE3\x82\x92\xE4\xB8\x80\xE5\xBA\xA6\xE3\x81\xA0\xE3\x81\x91\xE8\xA1\xA8\xE7\xA4\xBA"
            "\xE3\x81\x97\xE3\x81\xBE\xE3\x81\x99\xE3\x80\x82"};
        const std::vector<anvil::ui::WhatsNewSection> sections = {
            {"Anvil 1.30.0", notes, {}, true}, {"Bellows 2.2.0 \xE2\x86\x92 3.0.0", {}, "No notes for this version.", true}};
        for (float width = 200; width <= 640; width += 40) {
            float right = 0, inner = 0;
            frame(ImVec2(-100, -100), [&] {
                anvil::ui::draw_whats_new(sections, "New", "No notes for this version.");
                right = ImGui::GetCurrentWindow()->DC.CursorMaxPos.x;
                inner = ImGui::GetCurrentWindow()->WorkRect.Max.x;
            }, ImVec2(width, 600));
            CHECK(right <= inner + 0.5f);
            if (right > inner + 0.5f) std::printf("  at %g: drawn to %g, the pane ends at %g\n", width, right, inner);
        }
        // The tag: beside a title that leaves room, under one that does not.
        const auto height = [](const std::string& title, float width) {
            float h = 0;
            frame(ImVec2(-100, -100), [&] {
                const float top = ImGui::GetCursorPosY();
                anvil::ui::draw_whats_new({{title, {}, {}, true}}, "New", "");
                h = ImGui::GetCursorPosY() - top;
            }, ImVec2(width, 300));
            return h;
        };
        const std::string title = "Anvil 1.30.0";
        const float title_w = ImGui::CalcTextSize(title.c_str()).x;
        const float wide = height(title, 400), narrow = height(title, title_w + 30);
        CHECK(narrow >= wide + ImGui::GetTextLineHeight() * 0.9f);
        // No sections: the one line that says so.
        float empty = 0;
        frame(ImVec2(-100, -100), [&] {
            const float top = ImGui::GetCursorPosY();
            anvil::ui::draw_whats_new({}, "New", "No notes for this version.");
            empty = ImGui::GetCursorPosY() - top;
        });
        CHECK(empty > 0);
        CHECK(empty < ImGui::GetTextLineHeightWithSpacing() * 1.5f);
    });

    ImGui::DestroyContext();
    co_return 0;
}

ANVIL_SEQUENCE(main_steps, main_sequence(),
    "fonts: without Segoe UI the text's font still has the player's language (#822)",
    "toggle: the refusal shows over the track and the word, also disabled",
    "toggle: without a word the tip shows over the track",
    "strong_wrapped: a notice's title wraps short of its close button",
    "plugin header: the switch never lies over Reset or Remove, at any pane width",
    "origin card: each case's title, line, links and checkbox",
    "runs_of: the placeholders become the links, in the translation's order",
    "dialog row: Cancel first, the action last, both at the right edge",
    "prompt buttons: Approve, a danger Approve anyway, and a blocked hash waits for its checkbox",
    "prompt chips: changes the game, modules and hooks, counted",
    "prompt chips: a declaration is the team's statement only on its list or from Anvil",
    "needs a look: a pill selects its plugin",
    "the From mods section page: its header link opens it; the switch asks, or turns off at once (#661)",
    "detail: the origin card's link goes to the host",
    "end_failed_frame: a frame an exception left half drawn pops what it pushed and reports no user error",
    "setting field: a step button commits once, and the value stays inside its limits",
    "setting field: a number typed is the player's once the field is left, clamped",
    "setting field: a slider between two limits commits when it is let go",
    "setting field: a choice returns the option picked, and nothing for the one it has",
    "setting field: a text is the player's on Enter, and an unchanged one writes nothing",
    "setting field: a yes/no toggle switches at once; values as a row's note reads them",
    "host: the state of a plugin from a mod, in the overlay's words and in the Manager's",
    "host: where the approval of a plugin from a mod stands",
    "host: the approval line under a plugin from a mod",
    "host: the approval prompt and the Revoke question",
    "host: a shell is asked to approve with the question, and to revoke after a yes",
    "detail: a held local plugin's lines start under its buttons, whatever the host's local actions draw",
    "what's new: the lines wrap inside the pane in every language, and the tag moves under a title it does not fit beside");
TEST_CASE("fonts: without Segoe UI the text's font still has the player's language (#822)", "[ui_widgets_tests]") { main_steps.step("fonts: without Segoe UI the text's font still has the player's language (#822)"); }
TEST_CASE("toggle: the refusal shows over the track and the word, also disabled", "[ui_widgets_tests]") { main_steps.step("toggle: the refusal shows over the track and the word, also disabled"); }
TEST_CASE("toggle: without a word the tip shows over the track", "[ui_widgets_tests]") { main_steps.step("toggle: without a word the tip shows over the track"); }
TEST_CASE("strong_wrapped: a notice's title wraps short of its close button", "[ui_widgets_tests]") { main_steps.step("strong_wrapped: a notice's title wraps short of its close button"); }
TEST_CASE("plugin header: the switch never lies over Reset or Remove, at any pane width", "[ui_widgets_tests]") { main_steps.step("plugin header: the switch never lies over Reset or Remove, at any pane width"); }
TEST_CASE("origin card: each case's title, line, links and checkbox", "[ui_widgets_tests]") { main_steps.step("origin card: each case's title, line, links and checkbox"); }
TEST_CASE("runs_of: the placeholders become the links, in the translation's order", "[ui_widgets_tests]") { main_steps.step("runs_of: the placeholders become the links, in the translation's order"); }
TEST_CASE("dialog row: Cancel first, the action last, both at the right edge", "[ui_widgets_tests]") { main_steps.step("dialog row: Cancel first, the action last, both at the right edge"); }
TEST_CASE("prompt buttons: Approve, a danger Approve anyway, and a blocked hash waits for its checkbox", "[ui_widgets_tests]") { main_steps.step("prompt buttons: Approve, a danger Approve anyway, and a blocked hash waits for its checkbox"); }
TEST_CASE("prompt chips: changes the game, modules and hooks, counted", "[ui_widgets_tests]") { main_steps.step("prompt chips: changes the game, modules and hooks, counted"); }
TEST_CASE("prompt chips: a declaration is the team's statement only on its list or from Anvil", "[ui_widgets_tests]") { main_steps.step("prompt chips: a declaration is the team's statement only on its list or from Anvil"); }
TEST_CASE("needs a look: a pill selects its plugin", "[ui_widgets_tests]") { main_steps.step("needs a look: a pill selects its plugin"); }
TEST_CASE("the From mods section page: its header link opens it; the switch asks, or turns off at once (#661)", "[ui_widgets_tests]") { main_steps.step("the From mods section page: its header link opens it; the switch asks, or turns off at once (#661)"); }
TEST_CASE("detail: the origin card's link goes to the host", "[ui_widgets_tests]") { main_steps.step("detail: the origin card's link goes to the host"); }
TEST_CASE("end_failed_frame: a frame an exception left half drawn pops what it pushed and reports no user error", "[ui_widgets_tests]") { main_steps.step("end_failed_frame: a frame an exception left half drawn pops what it pushed and reports no user error"); }
TEST_CASE("setting field: a step button commits once, and the value stays inside its limits", "[ui_widgets_tests]") { main_steps.step("setting field: a step button commits once, and the value stays inside its limits"); }
TEST_CASE("setting field: a number typed is the player's once the field is left, clamped", "[ui_widgets_tests]") { main_steps.step("setting field: a number typed is the player's once the field is left, clamped"); }
TEST_CASE("setting field: a slider between two limits commits when it is let go", "[ui_widgets_tests]") { main_steps.step("setting field: a slider between two limits commits when it is let go"); }
TEST_CASE("setting field: a choice returns the option picked, and nothing for the one it has", "[ui_widgets_tests]") { main_steps.step("setting field: a choice returns the option picked, and nothing for the one it has"); }
TEST_CASE("setting field: a text is the player's on Enter, and an unchanged one writes nothing", "[ui_widgets_tests]") { main_steps.step("setting field: a text is the player's on Enter, and an unchanged one writes nothing"); }
TEST_CASE("setting field: a yes/no toggle switches at once; values as a row's note reads them", "[ui_widgets_tests]") { main_steps.step("setting field: a yes/no toggle switches at once; values as a row's note reads them"); }
TEST_CASE("host: the state of a plugin from a mod, in the overlay's words and in the Manager's", "[ui_widgets_tests]") { main_steps.step("host: the state of a plugin from a mod, in the overlay's words and in the Manager's"); }
TEST_CASE("host: where the approval of a plugin from a mod stands", "[ui_widgets_tests]") { main_steps.step("host: where the approval of a plugin from a mod stands"); }
TEST_CASE("host: the approval line under a plugin from a mod", "[ui_widgets_tests]") { main_steps.step("host: the approval line under a plugin from a mod"); }
TEST_CASE("host: the approval prompt and the Revoke question", "[ui_widgets_tests]") { main_steps.step("host: the approval prompt and the Revoke question"); }
TEST_CASE("host: a shell is asked to approve with the question, and to revoke after a yes", "[ui_widgets_tests]") { main_steps.step("host: a shell is asked to approve with the question, and to revoke after a yes"); }
TEST_CASE("detail: a held local plugin's lines start under its buttons, whatever the host's local actions draw", "[ui_widgets_tests]") { main_steps.step("detail: a held local plugin's lines start under its buttons, whatever the host's local actions draw"); }
TEST_CASE("what's new: the lines wrap inside the pane in every language, and the tag moves under a title it does not fit beside", "[ui_widgets_tests]") { main_steps.step("what's new: the lines wrap inside the pane in every language, and the tag moves under a title it does not fit beside"); }

