// anvil-overlay (plugins/anvil-overlay) without a device: which notices it
// shows (design §12, §13, §15), its release check (ADR 0005), the panel key,
// and its client of anvil.control against the core's service on fake plugins.
#include "core/control.hpp"
#include "core/mod_plugins.hpp"
#include "core/plugin_hash.hpp"
#include "core/plugin_inventory.hpp"
#include "core/resolver.hpp"
#include "core/settings.hpp"
#include "plugin_set_fixture.hpp"

#include "../plugins/anvil-overlay/src/control_client.hpp"
#include "../plugins/anvil-overlay/src/input.hpp"
#include "../plugins/anvil-overlay/src/notices.hpp"
#include "../plugins/anvil-overlay/src/panels.hpp"
#include "../plugins/anvil-overlay/src/plugins_model.hpp"
#include "../plugins/anvil-overlay/src/release.hpp"
#include "../plugins/anvil-overlay/src/updates.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace overlay;
namespace fs = std::filesystem;

// The overlay Anvil ships, as the runtime names it to anvil.control
// (ControlSources::overlay, shipped_overlay): a handle these tests make.
AnvilPlugin* test_overlay() {
    static AnvilPlugin handle;
    handle.name = "anvil-overlay";
    return &handle;
}

PluginRow row(const std::string& id, const std::string& state, const std::string& reason = "", bool disabled = false) {
    PluginRow p;
    p.id = id;
    p.state = state;
    p.reason = reason;
    p.disabled = disabled;
    return p;
}

const Notice* find(const std::vector<Notice>& notices, const std::string& id) {
    for (const Notice& n : notices) {
        if (n.id == id) return &n;
    }
    return nullptr;
}

size_t disable_actions(const Notice& n) {
    size_t count = 0;
    for (const auto& a : n.actions) count += a.type == NoticeAction::Type::DisablePlugin ? 1 : 0;
    return count;
}

}  // namespace

TEST_CASE("overlay: plugins' panels keep what they are given", "[overlay_tests]") {
    PanelStore store;
    AnvilPanel* panel = nullptr;
    CHECK((store.create(nullptr, &panel) == ANVIL_ERROR_INVALID_ARGUMENT && store.create("", &panel) == ANVIL_ERROR_INVALID_ARGUMENT));
    CHECK(store.create("Stats", nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK((store.create("Stats", &panel) == ANVIL_OK && panel != nullptr && panel->title == "Stats"));
    CHECK((!store.shown(panel) && !store.any_shown() && !store.wants_cjk()));

    std::string label = "Treasury", value = "100";
    const AnvilPanelRow rows[] = {{ANVIL_PANEL_TEXT, 0, label.c_str(), value.c_str(), 0},
                                  {ANVIL_PANEL_SEPARATOR, 0, nullptr, nullptr, 0},
                                  {ANVIL_PANEL_TEXT, 0, "plain", nullptr, 0},
                                  {ANVIL_PANEL_BUTTON, 0, "Save", nullptr, 7}};
    CHECK(store.set_rows(panel, rows, 4, sizeof(AnvilPanelRow)) == ANVIL_OK);
    label = "changed";  // the rows were copied
    store.each([](AnvilPanel& p) {
        CHECK((p.rows.size() == 4 && p.rows[0].label == "Treasury" && p.rows[0].has_value && p.rows[0].value == "100"));
        CHECK((p.rows[1].kind == ANVIL_PANEL_SEPARATOR && !p.rows[2].has_value && p.rows[3].id == 7));
    });
    CHECK(store.set_rows(panel, rows, 0, sizeof(AnvilPanelRow)) == ANVIL_OK);
    store.each([](AnvilPanel& p) { CHECK(p.rows.empty()); });

    // ImGui would end a label at "##".
    PanelStore labels;
    AnvilPanel* hashes = nullptr;
    CHECK((labels.create("a##b###c", &hashes) == ANVIL_OK && hashes->title == "a# #b# # #c"));
    const AnvilPanelRow button[] = {{ANVIL_PANEL_BUTTON, 0, "Go##1", nullptr, 0}, {ANVIL_PANEL_TEXT, 0, "a##b", nullptr, 0}};
    CHECK(labels.set_rows(hashes, button, 2, sizeof(AnvilPanelRow)) == ANVIL_OK);
    CHECK((hashes->rows[0].label == "Go# #1" && hashes->rows[1].label == "a##b"));

    // Bad rows change nothing.
    CHECK(store.set_rows(panel, rows, 4, sizeof(AnvilPanelRow)) == ANVIL_OK);
    const AnvilPanelRow bad_kind[] = {{9, 0, "x", nullptr, 0}};
    const AnvilPanelRow no_label[] = {{ANVIL_PANEL_TEXT, 0, nullptr, nullptr, 0}};
    const std::string long_text(kMaxText + 1, 'x');
    const AnvilPanelRow too_long[] = {{ANVIL_PANEL_TEXT, 0, long_text.c_str(), nullptr, 0}};
    CHECK(store.set_rows(panel, bad_kind, 1, sizeof(AnvilPanelRow)) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK(store.set_rows(panel, no_label, 1, sizeof(AnvilPanelRow)) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK(store.set_rows(panel, too_long, 1, sizeof(AnvilPanelRow)) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK(store.set_rows(panel, rows, kMaxRows + 1, sizeof(AnvilPanelRow)) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK(store.set_rows(panel, rows, 4, 8) == ANVIL_ERROR_INVALID_ARGUMENT);
    store.each([](AnvilPanel& p) { CHECK(p.rows.size() == 4); });
    AnvilPanel stranger;
    CHECK(store.set_rows(&stranger, rows, 4, sizeof(AnvilPanelRow)) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK((store.show(&stranger, true) == ANVIL_ERROR_INVALID_ARGUMENT && !store.shown(&stranger)));

    // A swatch: a colour square before its label (since 1.26.0); a row of
    // the older size has no colour to read.
    AnvilPanelRow swatch{ANVIL_PANEL_SWATCH, 0, "Holy site", "3", 0};
    swatch.color = 0xE0B000;
    CHECK(store.set_rows(panel, &swatch, 1, sizeof(AnvilPanelRow)) == ANVIL_OK);
    store.each([](AnvilPanel& p) {
        CHECK((p.rows.size() == 1 && p.rows[0].kind == ANVIL_PANEL_SWATCH && p.rows[0].color == 0xE0B000));
        CHECK((p.rows[0].label == "Holy site" && p.rows[0].has_value && p.rows[0].value == "3"));
    });
    CHECK(store.set_rows(panel, &swatch, 1, offsetof(AnvilPanelRow, color)) == ANVIL_ERROR_INVALID_ARGUMENT);
    swatch.color = ANVIL_PANEL_SWATCH == 4 ? 0xFF000000u : 0;
    CHECK(store.set_rows(panel, &swatch, 1, sizeof(AnvilPanelRow)) == ANVIL_ERROR_INVALID_ARGUMENT);
    const AnvilPanelRow old_text[] = {{ANVIL_PANEL_TEXT, 0, "older", nullptr, 0}};
    CHECK(store.set_rows(panel, old_text, 1, offsetof(AnvilPanelRow, color)) == ANVIL_OK);  // 32 bytes, as before
    store.each([](AnvilPanel& p) { CHECK((p.rows.size() == 1 && p.rows[0].color == 0)); });
    CHECK(store.set_rows(panel, rows, 4, sizeof(AnvilPanelRow)) == ANVIL_OK);

    // A newer row: a longer stride reads the fields it knows.
    struct Newer {
        AnvilPanelRow row;
        uint64_t extra;
    } newer[2] = {{{ANVIL_PANEL_TEXT, 0, "a", nullptr, 0}, 1}, {{ANVIL_PANEL_TEXT, 0, "b", nullptr, 0}, 2}};
    CHECK(store.set_rows(panel, &newer[0].row, 2, sizeof(Newer)) == ANVIL_OK);
    store.each([](AnvilPanel& p) { CHECK((p.rows.size() == 2 && p.rows[1].label == "b")); });

    CHECK((store.show(panel, true) == ANVIL_OK && store.shown(panel) && store.any_shown()));
    CHECK((store.show(panel, true) == ANVIL_OK && store.any_shown()));
    store.each([&](AnvilPanel& p) { store.set_shown_locked(p, false); });  // the player closed it
    CHECK((!store.shown(panel) && !store.any_shown()));

    static uint64_t clicked = 0;
    static void* clicked_context = nullptr;
    int context = 0;
    store.deliver(panel, 5);  // no handler
    CHECK(store.on_click(panel, [](void* c, uint64_t id) {
        clicked = id;
        clicked_context = c;
    }, &context) == ANVIL_OK);
    store.deliver(panel, 5);
    CHECK((clicked == 5 && clicked_context == &context));
    store.deliver(&stranger, 6);
    CHECK(clicked == 5);

    // Texts that need the fonts of Windows.
    CHECK((!has_cjk("Moskva") && !has_cjk("S\xC3\xA3o Tom\xC3\xA9") && !has_cjk("\xD0\x9C\xD0\xBE\xD1\x81\xD0\xBA\xD0\xB2\xD0\xB0")));
    CHECK((has_cjk("\xE5\x8C\x97\xE4\xBA\xAC") && has_cjk("a\xE3\x81\x82") && has_cjk("\xEC\x84\x9C\xEC\x9A\xB8")));
    CHECK(!has_cjk("\xE5\x8C"));  // cut short
    const AnvilPanelRow cjk[] = {{ANVIL_PANEL_TEXT, 0, "city", "\xE5\x8C\x97\xE4\xBA\xAC", 0}};
    CHECK((store.set_rows(panel, cjk, 1, sizeof(AnvilPanelRow)) == ANVIL_OK && store.wants_cjk()));
    PanelStore titled;
    AnvilPanel* other = nullptr;
    CHECK((titled.create("\xE5\x8C\x97", &other) == ANVIL_OK && titled.wants_cjk()));
    for (uint32_t i = 1; i < kMaxPanels; ++i) CHECK(titled.create("x", &other) == ANVIL_OK);
    CHECK(titled.create("x", &other) == ANVIL_ERROR_OUT_OF_MEMORY);
}

TEST_CASE("overlay: plugins' panels take headings, checkboxes, columns and indents (ADR 0019)", "[overlay_tests]") {
    PanelStore store;
    AnvilPanel* panel = nullptr;
    CHECK(store.create("Rows", &panel) == ANVIL_OK);
    const char* cells[] = {"12.3 ms", "1 234"};
    AnvilPanelRow rows[4] = {};
    rows[0] = {ANVIL_PANEL_HEADING, 0, "Flags##1", "3", 7};
    rows[0].state = 1;
    rows[1] = {ANVIL_PANEL_CHECKBOX, 0, "Only new", "ignored", 8};
    rows[1].indent = 1;
    rows[2] = {ANVIL_PANEL_COLUMNS, 0, "Name", nullptr, 0};
    rows[2].cells = cells;
    rows[2].cell_count = 2;
    rows[2].state = 1;
    rows[3] = {ANVIL_PANEL_TEXT, 0, "deep", nullptr, 0};
    rows[3].indent = ANVIL_PANEL_MAX_INDENT;
    static_assert(sizeof(AnvilPanelRow) == ANVIL_PANEL_ROW_SIZE_2 && sizeof(AnvilPanelRow) == 64);
    CHECK(store.set_rows(panel, rows, 4, sizeof(AnvilPanelRow)) == ANVIL_OK);
    store.each([](AnvilPanel& p) {
        CHECK(p.rows.size() == 4);
        CHECK((p.rows[0].kind == ANVIL_PANEL_HEADING && p.rows[0].label == "Flags# #1" && p.rows[0].value == "3" &&
              p.rows[0].has_value && p.rows[0].state && p.rows[0].id == 7));
        CHECK((p.rows[1].indent == 1 && !p.rows[1].state && !p.rows[1].has_value));  // a checkbox has no value
        CHECK((p.rows[2].cells.size() == 2 && p.rows[2].cells[1] == "1 234" && p.rows[2].state));
        CHECK((p.rows[3].indent == ANVIL_PANEL_MAX_INDENT && !p.rows[3].state));
    });
    // The new kinds need the whole row; the old ones keep their shorter rows.
    CHECK(store.set_rows(panel, rows, 1, offsetof(AnvilPanelRow, indent)) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK(store.set_rows(panel, &rows[3], 1, offsetof(AnvilPanelRow, indent)) == ANVIL_OK);
    store.each([](AnvilPanel& p) { CHECK((p.rows.size() == 1 && p.rows[0].indent == 0)); });  // not read
    AnvilPanelRow bad = rows[3];
    bad.indent = ANVIL_PANEL_MAX_INDENT + 1;
    CHECK(store.set_rows(panel, &bad, 1, sizeof(AnvilPanelRow)) == ANVIL_ERROR_INVALID_ARGUMENT);
    bad = rows[2];
    bad.cell_count = ANVIL_PANEL_MAX_CELLS;  // nine cells with the label
    CHECK(store.set_rows(panel, &bad, 1, sizeof(AnvilPanelRow)) == ANVIL_ERROR_INVALID_ARGUMENT);
    bad.cell_count = 1;
    bad.cells = nullptr;
    CHECK(store.set_rows(panel, &bad, 1, sizeof(AnvilPanelRow)) == ANVIL_ERROR_INVALID_ARGUMENT);
    const char* null_cell[] = {nullptr};
    bad.cells = null_cell;
    CHECK(store.set_rows(panel, &bad, 1, sizeof(AnvilPanelRow)) == ANVIL_ERROR_INVALID_ARGUMENT);
    bad = rows[0];
    bad.kind = ANVIL_PANEL_COLUMNS + 1;
    CHECK(store.set_rows(panel, &bad, 1, sizeof(AnvilPanelRow)) == ANVIL_ERROR_INVALID_ARGUMENT);
    store.each([](AnvilPanel& p) { CHECK(p.rows.size() == 1); });  // a refused set changes nothing
}

TEST_CASE("overlay: plugins' panels send their events on the main thread (ADR 0019)", "[overlay_tests]") {
    // The main thread's queue: work runs when the test says so.
    static std::vector<std::pair<AnvilGameWork, void*>> queue;
    static bool refuse = false;
    const auto run_queue = [] {
        const auto work = std::move(queue);
        queue.clear();
        for (const auto& [f, c] : work) f(c);
    };
    static std::vector<std::pair<uint32_t, uint64_t>> heard;  // kind, id or state
    static PanelStore* in_store = nullptr;
    static AnvilPanel* in_panel = nullptr;
    const AnvilPanelEventHandler handler = [](void* context, const AnvilPanelEvent* e) {
        CHECK((context == &queue && e->size == sizeof(AnvilPanelEvent) && e->panel == in_panel));
        heard.emplace_back(e->kind, e->kind == ANVIL_PANEL_EVENT_CHANGED ? e->id * 10 + e->state : 0);
        // A handler may call the service: the store's lock is not held.
        if (e->kind == ANVIL_PANEL_EVENT_SHOWN) {
            const AnvilPanelRow row{ANVIL_PANEL_TEXT, 0, "filled", nullptr, 0};
            CHECK(in_store->set_rows(in_panel, &row, 1, sizeof(AnvilPanelRow)) == ANVIL_OK);
        }
    };

    PanelStore without;
    AnvilPanel* lone = nullptr;
    CHECK(without.create("No game", &lone) == ANVIL_OK);
    CHECK(without.on_event(lone, handler, &queue) == ANVIL_ERROR_UNSUPPORTED);  // no anvil-game

    PanelStore store;
    in_store = &store;
    store.set_post([](AnvilGameWork work, void* context) -> AnvilResult {
        if (refuse) return ANVIL_ERROR_OUT_OF_MEMORY;
        queue.emplace_back(work, context);
        return ANVIL_OK;
    });
    AnvilPanel* panel = nullptr;
    CHECK(store.create("Events", &panel) == ANVIL_OK);
    in_panel = panel;
    AnvilPanel stranger;
    CHECK(store.on_event(&stranger, handler, &queue) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK(store.on_event(panel, handler, &queue) == ANVIL_OK);
    run_queue();
    CHECK(heard.empty());  // hidden: nothing to tell

    // Shown: SHOWN once, on the main thread, and the handler filled the rows.
    CHECK((store.show(panel, true) == ANVIL_OK && store.show(panel, true) == ANVIL_OK));
    CHECK((heard.empty() && queue.size() == 1));  // queued, not run
    run_queue();
    CHECK((heard.size() == 1 && heard[0].first == ANVIL_PANEL_EVENT_SHOWN));
    store.each([](AnvilPanel& p) { CHECK((p.rows.size() == 1 && p.rows[0].label == "filled")); });

    // A state, not each change: hidden and shown again before the work ran
    // tells nothing; hidden, shown, hidden tells HIDDEN once.
    heard.clear();
    store.show(panel, false);
    store.show(panel, true);
    CHECK(queue.size() == 1);
    run_queue();
    CHECK(heard.empty());
    store.show(panel, false);
    store.show(panel, true);
    store.each([&](AnvilPanel& p) { store.set_shown_locked(p, false); });  // the player closed it
    run_queue();
    CHECK((heard.size() == 1 && heard[0].first == ANVIL_PANEL_EVENT_HIDDEN));

    // REFRESH: off by default; within its bounds; only while shown and
    // drawn, one interval after the first frame, one queued at a time.
    heard.clear();
    CHECK(store.set_refresh(panel, 99) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK(store.set_refresh(panel, kMaxRefreshMs + 1) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK(store.set_refresh(&stranger, 1000) == ANVIL_ERROR_INVALID_ARGUMENT);
    store.each([&](AnvilPanel& p) { store.drew_locked(p, 10000); });  // hidden: never
    CHECK(queue.empty());
    store.show(panel, true);
    run_queue();
    heard.clear();
    store.each([&](AnvilPanel& p) { store.drew_locked(p, 10000); });
    CHECK(queue.empty());  // no interval set
    CHECK(store.set_refresh(panel, 1000) == ANVIL_OK);
    store.each([&](AnvilPanel& p) { store.drew_locked(p, 20000); });  // the first frame starts the interval
    store.each([&](AnvilPanel& p) { store.drew_locked(p, 20999); });
    CHECK(queue.empty());
    store.each([&](AnvilPanel& p) { store.drew_locked(p, 21000); });
    store.each([&](AnvilPanel& p) { store.drew_locked(p, 25000); });  // one is queued already
    CHECK(queue.size() == 1);
    run_queue();
    CHECK((heard.size() == 1 && heard[0].first == ANVIL_PANEL_EVENT_REFRESH));
    store.each([&](AnvilPanel& p) { store.drew_locked(p, 21999); });  // counted from the last one queued
    CHECK(queue.empty());
    store.each([&](AnvilPanel& p) { store.drew_locked(p, 22000); });
    CHECK(queue.size() == 1);
    store.show(panel, false);  // hidden before it ran: dropped, and HIDDEN told
    run_queue();
    CHECK((heard.size() == 2 && heard[1].first == ANVIL_PANEL_EVENT_HIDDEN));

    // CHANGED: the copy flips at once, the plugin hears the row and its state.
    heard.clear();
    AnvilPanelRow fold[2] = {};
    fold[0] = {ANVIL_PANEL_HEADING, 0, "Lists", nullptr, 4};
    fold[1] = {ANVIL_PANEL_CHECKBOX, 0, "New", nullptr, 5};
    fold[1].state = 1;
    CHECK(store.set_rows(panel, fold, 2, sizeof(AnvilPanelRow)) == ANVIL_OK);
    store.each([&](AnvilPanel& p) {
        store.flip_locked(p, 0);
        store.flip_locked(p, 1);
        store.flip_locked(p, 7);  // no such row
        CHECK((p.rows[0].state && !p.rows[1].state));
    });
    run_queue();
    CHECK((heard.size() == 2 && heard[0] == std::make_pair(uint32_t{ANVIL_PANEL_EVENT_CHANGED}, uint64_t{41}) &&
          heard[1] == std::make_pair(uint32_t{ANVIL_PANEL_EVENT_CHANGED}, uint64_t{50})));

    // A new handler on a shown panel hears SHOWN; NULL stops the events;
    // a queue that refuses work loses the event, not the next one.
    heard.clear();
    store.show(panel, true);
    CHECK(store.on_event(panel, nullptr, nullptr) == ANVIL_OK);
    run_queue();
    CHECK(heard.empty());
    CHECK(store.on_event(panel, handler, &queue) == ANVIL_OK);
    run_queue();
    CHECK((heard.size() == 1 && heard[0].first == ANVIL_PANEL_EVENT_SHOWN));
    refuse = true;
    store.show(panel, false);
    CHECK(queue.empty());
    refuse = false;
    store.show(panel, true);
    store.show(panel, false);
    run_queue();
    CHECK((heard.size() == 2 && heard[1].first == ANVIL_PANEL_EVENT_HIDDEN));
}

TEST_CASE("control client: plugins' texts in the overlay's language, the core's from an older core (F2)", "[overlay_tests]") {
    const fs::path dir = fs::temp_directory_path() / ("anvil_overlay_text_in_" + std::to_string(GetCurrentProcessId()));
    fs::create_directories(dir / "translations");
    std::ofstream(dir / "translations" / "de.toml", std::ios::binary) << "status = \"draft\"\n[text]\n\"Mode\" = \"Modus\"\n";
    std::ofstream(dir / "translations" / "pl.toml", std::ios::binary) << "status = \"draft\"\n[text]\n\"Mode\" = \"Tryb\"\n";
    // The core's language (EU4's or Steam's) is German; the overlay's own
    // `language` setting may name another (apply_language).
    anvil::ControlSources sources;
    sources.language = "de";
    sources.translation_folders = {{"hello", dir}};
    if (auto t = anvil::read_plugin_translation(sources.translation_folders[0], "de")) sources.translations.emplace("hello", std::move(*t));
    anvil::Control control(sources);
    const ControlClient client(control.service(), nullptr);
    anvil::i18n::set_language(anvil::i18n::Language::Polish);
    CHECK(std::string(client.plugin_text("hello", "Mode")) == "Tryb");
    anvil::i18n::set_language(anvil::i18n::Language::German);
    CHECK(std::string(client.plugin_text("hello", "Mode")) == "Modus");
    anvil::i18n::set_language(anvil::i18n::Language::English);
    CHECK(std::string(client.plugin_text("hello", "Mode")) == "Mode");
    // A core without plugin_text_in: the core's language, as before.
    AnvilControlService older = *control.service();
    older.size = offsetof(AnvilControlService, plugin_text_in);
    const ControlClient old_client(&older, nullptr);
    anvil::i18n::set_language(anvil::i18n::Language::Polish);
    CHECK(std::string(old_client.plugin_text("hello", "Mode")) == "Modus");
    anvil::i18n::set_language(anvil::i18n::Language::English);
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST_CASE("notices: a clean start shows none", "[overlay_tests]") {
    StartFacts facts;
    facts.plugins = {row("anvil-game", "loaded"), row("anvil-overlay", "loaded"), row("off", "skipped", "disabled", true)};
    CHECK(start_notices(facts).empty());
    CrashInfo old;
    old.is_new = false;
    old.level = "in_plugin_code";
    facts.crash = old;
    CHECK(start_notices(facts).empty());  // a crash already shown
}

TEST_CASE("notices: skipped and failed plugins", "[overlay_tests]") {
    StartFacts facts;
    facts.plugins = {row("a", "skipped", "requires plugin 'b', which is not loaded"), row("c", "failed", "boom"),
                     row("d", "skipped", "disabled in anvil.toml", true), row("e", "loaded")};
    const auto notices = start_notices(facts);
    const Notice* n = find(notices, "not-loaded");
    CHECK((notices.size() == 1 && n != nullptr && n->title == "2 plugins were not loaded" && !n->lasting));
    CHECK((n->lines.size() == 2 && n->lines[0].find("a: requires") == 0 && n->lines[1] == "c: failed: boom"));
    for (int i = 0; i < 10; ++i) facts.plugins.push_back(row("x" + std::to_string(i), "skipped", "why"));
    const auto more = start_notices(facts);
    const Notice* many = find(more, "not-loaded");
    CHECK(many != nullptr);
    if (many != nullptr) CHECK((many->lines.size() == 7 && many->lines.back() == "and 6 more"));
}

TEST_CASE("notices: a plugin a hold keeps out, or stops at the next start, has a notice that ignores the setting (ADR 0016 A3)", "[overlay_tests]") {
    StartFacts facts;
    PluginRow local = row("free-ducats", "skipped", "the Anvil team's list marks this version as harmful (held since 2026-12-07)");
    local.name = "Free Ducats";
    local.version = "1.0.2";
    local.why = anvil::i18n::Message("held", {"2026-12-07"});
    PluginRow from_mod = row("map-tint", "skipped", "from mod 'Tint' (local mod): held");
    from_mod.why = anvil::i18n::Message("from_mod", {"Tint", anvil::i18n::Message("local_mod", {}),
                                                     anvil::i18n::Message("held", {"2026-12-07"})});
    facts.plugins = {local, from_mod, row("other", "skipped", "why")};
    const auto notices = start_notices(facts);
    // Not in the list of plugins not loaded: each held one has its own notice.
    const Notice* not_loaded = find(notices, "not-loaded");
    CHECK((not_loaded != nullptr && not_loaded->lines.size() == 1 && not_loaded->lines[0] == "other: why"));
    std::vector<const Notice*> held;
    for (const Notice& n : notices) {
        if (n.id == "held") held.push_back(&n);
    }
    CHECK(held.size() == 2);
    if (held.size() != 2) return;
    CHECK(held[0]->title == "Free Ducats 1.0.2 didn't load: the Anvil team's list marks this version as harmful.");
    CHECK((held[0]->always && held[0]->until_closed && !held[0]->without_notifications && held[0]->kind == NoticeKind::Error));
    CHECK(held[0]->weak_lines == std::vector<std::string>{"Anvil stopped loading it. It can't undo what the plugin did while it ran."});
    CHECK((held[0]->actions.size() == 2 && held[0]->actions[1].type == NoticeAction::Type::OpenPanel &&
          held[0]->actions[1].plugin == "free-ducats" && held[0]->actions[1].label == "Details"));
    CHECK(held[1]->title == "map-tint didn't load: the Anvil team's list marks this version as harmful.");
    // A hold written while it runs: the next start stops it, with the restart when anvil-game offers it.
    const auto next = held_notices({{"free-ducats", "Free Ducats", "1.0.2", true}}, true);
    CHECK((next.size() == 1 && next[0].id == "held-next" && next[0].always && next[0].weak_lines.empty()));
    CHECK(next[0].title == "Free Ducats 1.0.2 is known to be harmful. Anvil stops loading it at the next start.");
    CHECK((next[0].actions.size() == 3 && next[0].actions[1].type == NoticeAction::Type::Restart));
    CHECK(held_notices({{"x", "", "", true}}, false)[0].actions.size() == 2);
    CHECK((held_reason(anvil::i18n::Message("held", {"2026-12-07"})) && !held_reason(anvil::i18n::Message("disabled", {}))));
}

TEST_CASE("notices: an unknown game build gives one notice that stays", "[overlay_tests]") {
    StartFacts facts;
    for (const char* id : {"anvil-game", "bellows", "tongs"}) {
        facts.plugins.push_back(row(id, "skipped", "game build unknown (EU4 updated?)"));
        facts.plugins.back().why = anvil::i18n::Message("build_unknown", {});
    }
    facts.plugins.push_back(row("no-addresses", "loaded"));
    facts.plugins.push_back(row("other", "skipped", "requires plugin 'b', which is not loaded"));
    const auto notices = start_notices(facts);
    CHECK(notices.size() == 2);
    const Notice* n = find(notices, "unknown-build");
    CHECK(n != nullptr);
    if (n == nullptr) return;
    CHECK(n->title == "3 plugins were not loaded");
    CHECK((n->until_closed && !n->lasting && n->kind == NoticeKind::Warning));
    CHECK(n->lines.size() == 1);
    CHECK(n->lines[0].find("Anvil doesn't know this eu4.exe") == 0);
    CHECK(n->weak_lines == std::vector<std::string>{"anvil-game, bellows, tongs"});
    const Notice* rest = find(notices, "not-loaded");  // another reason keeps its own notice
    CHECK((rest != nullptr && rest->lines.size() == 1 && rest->lines[0].find("other: requires") == 0 && !rest->until_closed));

    // A plugin held back by one of them counts with them, however long the chain.
    StartFacts chain;
    chain.plugins = {row("anvil-game", "skipped", "game build unknown (EU4 updated?)"),
                     row("no-addresses", "skipped", "requires plugin 'anvil-game' (^1.11.0), which is not loaded"),
                     row("on-top", "skipped", "requires plugin 'no-addresses' (*), which is not loaded"),
                     row("gameplay", "skipped", "affects gameplay, so it needs plugin 'anvil-game'"),
                     row("elsewhere", "skipped", "requires plugin 'nothing' (*), which is not loaded")};
    chain.plugins[0].why = anvil::i18n::Message("build_unknown", {});
    chain.plugins[1].why = anvil::i18n::Message("requires_missing", {"anvil-game", "^1.11.0"});
    chain.plugins[2].why = anvil::i18n::Message("requires_missing", {"no-addresses", "*"});
    chain.plugins[3].why = anvil::i18n::Message("needs_anvil_game", {"anvil-game"});
    chain.plugins[4].why = anvil::i18n::Message("requires_missing", {"nothing", "*"});
    const auto chained = start_notices(chain);
    const Notice* c = find(chained, "unknown-build");
    CHECK((chained.size() == 2 && c != nullptr));
    if (c != nullptr) {
        CHECK(c->title == "4 plugins were not loaded");
        CHECK(c->weak_lines == std::vector<std::string>{"anvil-game, no-addresses, on-top, gameplay"});
    }
    const Notice* other = find(chained, "not-loaded");
    CHECK((other != nullptr && other->lines.size() == 1 && other->lines[0].find("elsewhere: ") == 0));

    // The core's diagnosis is the notice's text: on GOG what to do there.
    StartFacts gog;
    gog.plugins = {row("anvil-game", "skipped", "this GOG build of the game is unknown")};
    gog.plugins[0].why = anvil::i18n::Message("build_unknown_gog", {"1.37.5.2"});
    const auto gog_notices = start_notices(gog);
    const Notice* g = find(gog_notices, "unknown-build");
    CHECK((gog_notices.size() == 1 && g != nullptr && g->title == "1 plugin was not loaded"));
    if (g != nullptr) {
        CHECK(g->lines[0].find("Anvil runs on 1.37.5.2") != std::string::npos);
        CHECK((g->lines[0].find("GOG Galaxy") != std::string::npos && g->weak_lines[0] == "anvil-game"));
    }

    // Another version: the one step that switches it, in Steam.
    StartFacts older;
    older.plugins = {row("anvil-game", "skipped", "This is EU4 1.36.2.0, ...")};
    older.plugins[0].why = anvil::i18n::Message("build_older", {"1.36.2.0"});
    const std::vector<Notice> older_notices = start_notices(older);
    const Notice* o = find(older_notices, "unknown-build");
    CHECK((o != nullptr && o->lines.size() == 1 && o->lines[0].find("Properties > Betas, and choose None.") != std::string::npos));

    // A changed eu4.exe with other programs' DLLs next to it: each sentence on its own line.
    StartFacts dlls;
    dlls.plugins = {row("anvil-game", "skipped", "eu4.exe was changed ..."), row("tongs", "skipped", "eu4.exe was changed ...")};
    for (PluginRow& p : dlls.plugins) {
        p.why = anvil::i18n::Message("build_dlls", {anvil::i18n::Message("build_modified", {}),
                                                    anvil::i18n::Message("foreign_dlls", {"winmm.dll"})});
    }
    const auto dll_notices = start_notices(dlls);
    const Notice* d = find(dll_notices, "unknown-build");
    CHECK((dll_notices.size() == 1 && d != nullptr));
    if (d != nullptr) {
        CHECK(d->title == "2 plugins were not loaded");
        CHECK(d->lines.size() == 2);
        CHECK(d->lines[0].find("eu4.exe was changed") == 0);
        CHECK(d->lines[0].find("Verify integrity of game files.") != std::string::npos);
        CHECK(d->lines[1].find("Also next to eu4.exe, not from EU4 or Anvil: winmm.dll.") == 0);
        CHECK(d->weak_lines == std::vector<std::string>{"anvil-game, tongs"});
    }
}

TEST_CASE("notices: plugins not ported to a known build wait in one notice that stays", "[overlay_tests]") {
    StartFacts facts;
    facts.plugins = {row("anvil-game", "loaded"),
                     row("bellows", "skipped", "symbols.toml is for builds a, b, the game is c"),
                     row("tongs", "skipped", "symbols.toml is for build a, the game is c"),
                     row("on-tongs", "skipped", "requires plugin 'tongs' (*), which is not loaded"),
                     row("newer", "skipped", "requires Anvil >=99.0.0, this is Anvil 1.11.0")};
    facts.plugins[1].why = anvil::i18n::Message("symbols_builds", {"a, b", "c"});
    facts.plugins[2].why = anvil::i18n::Message("symbols_build", {"a", "c"});
    facts.plugins[3].why = anvil::i18n::Message("requires_missing", {"tongs", "*"});
    facts.plugins[4].why = anvil::i18n::Message("anvil_version", {">=99.0.0", "1.11.0"});
    const auto notices = start_notices(facts);
    CHECK((notices.size() == 2 && find(notices, "unknown-build") == nullptr));
    const Notice* n = find(notices, "waiting-for-build");
    CHECK(n != nullptr);
    if (n == nullptr) return;
    CHECK(n->title == "3 plugins wait for this game version");
    CHECK((n->until_closed && !n->lasting && n->kind == NoticeKind::Warning));
    CHECK((n->lines.size() == 2 && n->lines[1] == "bellows, tongs, on-tongs"));
    CHECK((!n->actions.empty() && n->actions[0].type == NoticeAction::Type::OpenPanel));
    const Notice* rest = find(notices, "not-loaded");
    CHECK((rest != nullptr && rest->lines.size() == 1 && rest->lines[0].find("newer: ") == 0 && !rest->until_closed));
    CHECK(plugins_waiting_for_build(facts.plugins) == 3);

    StartFacts one;
    one.plugins = {row("hello", "skipped", "symbols.toml is for build a, the game is c")};
    one.plugins[0].why = anvil::i18n::Message("symbols_build", {"a", "c"});
    const auto single = start_notices(one);
    CHECK((single.size() == 1 && single[0].title == "1 plugin waits for this game version"));

    // A skip for any other reason is no wait.
    StartFacts none;
    none.plugins = {row("off", "skipped", "disabled in anvil.toml")};
    CHECK(plugins_waiting_for_build(none.plugins) == 0);
}

TEST_CASE("notices: the previous crash offers to disable the plugins it was in", "[overlay_tests]") {
    StartFacts facts;
    facts.plugins = {row("tongs", "loaded"), row("bellows", "loaded")};
    facts.plugins[1].disabled_next = true;
    CrashInfo crash;
    crash.is_new = true;
    crash.name = "2026-10-20_18-05-11";
    crash.level = "in_plugin_change";
    crash.summary = "in plugin tongs's change (also bellows, gone)";
    crash.plugins = {"tongs", "bellows", "gone"};
    crash.before_game_ready = true;
    facts.crash = crash;
    const auto notices = start_notices(facts);
    const Notice* n = find(notices, "crash");
    CHECK((n != nullptr && n->kind == NoticeKind::Warning));
    if (n == nullptr) return;
    CHECK(n->title.find("before the game was ready") != std::string::npos);
    CHECK(n->lines[0] == "The crash was in plugin tongs's change (also bellows, gone).");
    CHECK(n->lines[1] == "Report: anvil\\crashes\\2026-10-20_18-05-11.txt");
    // bellows is already disabled from the next start, gone is not a plugin of this start.
    CHECK((disable_actions(*n) == 1 && n->actions[0].plugin == "tongs"));
    CHECK(n->actions.back().type == NoticeAction::Type::OpenPanel);
    facts.crash->level = "plugin_on_stack";
    CHECK(disable_actions(*find(start_notices(facts), "crash")) == 0);
    facts.crash->level = "no_plugin";
    CHECK(find(start_notices(facts), "crash")->lines[0] == "No plugin was involved.");
}

TEST_CASE("notices: the crash is one whole sentence for each level", "[overlay_tests]") {
    auto sentence = [](const char* level, std::vector<std::string> plugins, const char* summary) {
        CrashInfo crash;
        crash.level = level;
        crash.plugins = std::move(plugins);
        crash.summary = summary;
        return crash_sentence(crash);
    };
    CHECK(sentence("in_plugin_code", {"tongs"}, "in plugin tongs's code") == "The crash was in plugin tongs's code.");
    CHECK(sentence("in_plugin_code", {"tongs", "bellows"}, "") == "The crash was in plugin tongs's code (also bellows).");
    CHECK(sentence("in_plugin_change", {"tongs"}, "") == "The crash was in plugin tongs's change.");
    CHECK(sentence("plugin_on_stack", {"y"}, "plugin y on the stack") ==
          "Plugin y was on the stack when the game crashed.");
    CHECK(sentence("plugin_on_stack", {"y", "z"}, "") == "Plugin y was on the stack when the game crashed (also z).");
    CHECK(sentence("no_plugin", {}, "no plugin involved") == "No plugin was involved.");
    // The level names no plugin, or the report has no words: nothing to blame.
    CHECK(sentence("in_plugin_code", {}, "") == "The report names no plugin.");
    CHECK(sentence("", {}, "") == "The report names no plugin.");
    // Another Anvil's words are quoted as they are, not put in a sentence of ours.
    CHECK(sentence("later_level", {"z"}, "something new") == "The report says: something new");
    CHECK(sentence("in_plugin_code", {"tongs"}, "in X") == "The report says: in X");
    // Each level is a sentence of its own in the catalogs, not English words in a translated frame.
    anvil::i18n::set_language(anvil::i18n::Language::German);
    CHECK(sentence("plugin_on_stack", {"y"}, "") == "Das Plugin y war beim Absturz auf dem Stack.");
    CHECK(sentence("in_plugin_code", {"tongs"}, "") == "Der Absturz geschah im Code des Plugins tongs.");
    anvil::i18n::set_language(anvil::i18n::Language::English);
}

TEST_CASE("notices: safe mode explains itself", "[overlay_tests]") {
    StartFacts facts;
    facts.safe_mode = true;
    facts.unfinished_starts = 2;
    facts.plugins = {row("anvil-game", "loaded"), row("anvil-overlay", "loaded"), row("tongs", "skipped", "safe mode")};
    auto notices = start_notices(facts);
    const Notice* n = find(notices, "safe-mode");
    CHECK((notices.size() == 1 && n != nullptr && n->kind == NoticeKind::Error));
    if (n != nullptr) CHECK(n->lines[0].find("The last 2 starts") == 0);
    CrashInfo crash;
    crash.is_new = true;
    crash.level = "in_plugin_code";
    crash.summary = "in plugin tongs's code";
    crash.plugins = {"tongs"};
    crash.of_failed_starts = true;
    facts.crash = crash;
    notices = start_notices(facts);
    CHECK((find(notices, "safe-mode")->lines.size() == 2 && find(notices, "crash") != nullptr));
    CHECK(find(notices, "safe-mode")->lines[1] == "The crash was in plugin tongs's code.");
    // The failed starts wrote no report (ended before the menu): an older
    // one is not named as the crash before this start.
    facts.crash->of_failed_starts = false;
    facts.crash->is_new = false;
    notices = start_notices(facts);
    CHECK((find(notices, "safe-mode")->lines.size() == 1 && find(notices, "crash") == nullptr));
    facts.crash = crash;
    // A standard plugin left out for the crash still shows as not loaded.
    facts.plugins.push_back(row("anvil-x", "skipped", "safe mode; the crash before it was in plugin anvil-x's code"));
    CHECK(find(start_notices(facts), "not-loaded") != nullptr);
    CHECK(find(start_notices(facts), "safe-start") == nullptr);
    CHECK(find(start_notices(facts), "safe-mode")->lines[0] ==
          "The last 2 starts crashed or were ended before the main menu, so this start loads only Anvil's standard plugins. The next start loads every plugin again.");
    // With a version kept (current.toml's previous), it names the Manager's way back:
    // the updater does not load in safe mode, so the game offers none.
    CHECK(find(start_notices(facts), "safe-mode")->lines.size() == 2);
    facts.kept_version = "1.28.0";
    const auto with_kept = start_notices(facts);
    const Notice* kept = find(with_kept, "safe-mode");
    REQUIRE(kept != nullptr);
    CHECK((kept->lines.size() == 3 &&
           kept->lines[2] == "If this began after an Anvil update, quit the game: Anvil Manager can then go back to "
                             "1.28.0 (Overview, Installation, \"Go back to 1.28.0\")."));
    // Only safe mode says it: a safe start with plugins off loads anvil-update.
    facts.safe_mode = false;
    CHECK(find(start_notices(facts), "safe-mode") == nullptr);
}

TEST_CASE("notices: a safe start with plugins off names only the plugins it left out", "[overlay_tests]") {
    StartFacts facts;
    facts.unfinished_starts = 2;
    PluginRow tongs = row("tongs", "skipped", "safe mode; the crash before it was in plugin tongs's code (report 2026-12-03_01-00-00)");
    tongs.why = anvil::i18n::Message("safe_mode_crash", {"in plugin tongs's code", "2026-12-03_01-00-00"});
    // From a core before 1.7: no code, the English words.
    PluginRow sieges = row("sieges", "skipped", "safe mode; the crash before it was in plugin sieges's code (report 2026-12-03_01-00-01)");
    facts.plugins = {row("anvil-game", "loaded"), row("anvil-overlay", "loaded"), tongs, row("bellows", "loaded"), sieges,
                     row("other", "skipped", "needs anvil-map, which is not installed")};
    CHECK(left_out_after_crash(facts.plugins) == std::vector<std::string>({"tongs", "sieges"}));
    auto notices = start_notices(facts);
    const Notice* n = find(notices, "safe-start");
    CHECK((n != nullptr && find(notices, "safe-mode") == nullptr));
    if (n != nullptr) {
        CHECK((n->kind == NoticeKind::Warning && n->title == "2 plugins left out after failed starts"));
        CHECK((n->lines.size() == 2 && n->lines[1] == "tongs, sieges"));
        CHECK(n->lines[0] == "The last 2 starts crashed or were ended before the main menu, and a crash was in these plugins, so this start leaves out only them. "
                             "The other plugins load, and the next start loads every plugin again.");
        CHECK((!n->actions.empty() && n->actions.back().type == NoticeAction::Type::OpenPanel));
    }
    // The plugins it left out are not listed again as not loaded; another skip still is.
    const Notice* not_loaded = find(notices, "not-loaded");
    CHECK((not_loaded != nullptr && not_loaded->lines.size() == 1 && not_loaded->lines[0].starts_with("other: ")));
    facts.plugins = {row("anvil-game", "loaded"), tongs};
    CHECK(find(start_notices(facts), "safe-start")->title == "1 plugin left out after failed starts");
    // The crash of the previous start is said in it too, when one of the failed starts wrote it.
    CrashInfo crash;
    crash.level = "in_plugin_code";
    crash.summary = "in plugin tongs's code";
    crash.plugins = {"tongs"};
    facts.crash = crash;
    CHECK(find(start_notices(facts), "safe-start")->lines.size() == 2);
    facts.crash->of_failed_starts = true;
    CHECK(find(start_notices(facts), "safe-start")->lines.back() == "The crash was in plugin tongs's code.");
    // In German, from the catalog.
    anvil::i18n::set_language(anvil::i18n::Language::German);
    CHECK(find(start_notices(facts), "safe-start")->title == "1 Plugin nach fehlgeschlagenen Starts ausgelassen");
    anvil::i18n::set_language(anvil::i18n::Language::English);
    // No plugin left out: no notice.
    facts.plugins = {row("anvil-game", "loaded"), row("tongs", "loaded")};
    facts.crash.reset();
    CHECK((find(start_notices(facts), "safe-start") == nullptr && left_out_after_crash(facts.plugins).empty()));
}

TEST_CASE("notices: plugins from mods that wait for approval lead to the panel", "[overlay_tests]") {
    const auto mod_row = [](const std::string& id, const std::string& state, bool can_approve = true) {
        ModRow m;
        m.id = id;
        m.name = id + " name";
        m.version = "1.0.0";
        m.mod = "Mod " + id;
        m.state = state;
        m.can_approve = can_approve;
        m.approved_version = "0.9.0";
        m.others = "Other Mod";
        return m;
    };
    StartFacts facts;
    PluginRow waiting = row("new", "skipped", "from mod 'Mod new' (local mod): waiting for approval");
    waiting.awaiting_approval = true;
    facts.plugins = {waiting};
    facts.mod_plugins = {mod_row("new", "pending"), mod_row("upd", "update-pending"), mod_row("two", "conflict"),
                         mod_row("ok", "approved", false), mod_row("bad", "invalid", false),
                         mod_row("local", "shadowed", false), mod_row("four", "pending")};
    auto notices = start_notices(facts);
    const Notice* n = find(notices, "plugins-look");
    CHECK((notices.size() == 1 && n != nullptr && n->kind == NoticeKind::Info && n->until_closed));  // not "not loaded"
    if (n == nullptr) return;
    CHECK((n->title == "Anvil · 4 plugins need a look" && n->rows.size() == 1));
    if (n->rows.size() != 1) return;
    const NoticeRow& r = n->rows[0];
    CHECK((r.icon == NoticeRow::Icon::Waits && r.strong == "new name, upd name, two name and 1 more" &&
          r.weak == "wait for your approval"));
    CHECK((r.action && r.action->type == NoticeAction::Type::OpenPanel && r.action->plugin == "new"));
    CHECK((n->actions.size() == 1 && n->actions[0].type == NoticeAction::Type::Close && n->actions[0].label == "Later"));
    // Approved in this game: nothing waits any more.
    for (ModRow& m : facts.mod_plugins) m.approved_next = true;
    CHECK(find(start_notices(facts), "plugins-look") == nullptr);
    // A plugin from a mod that cannot load for another reason is "not loaded".
    facts.plugins[0].awaiting_approval = false;
    CHECK(find(start_notices(facts), "not-loaded") != nullptr);
}

TEST_CASE("notices: what Approve from the team's list did at the start (#661)", "[overlay_tests]") {
    const auto mod_row = [](const std::string& id, const std::string& state) {
        ModRow m;
        m.id = id;
        m.name = id + " name";
        m.version = "2.4.0";
        m.state = state;
        m.can_approve = true;
        m.approved_version = "2.3.0";
        return m;
    };
    // Only list approvals: the title "Anvil", the row with its weak words, [Later] and [Restart game...].
    StartFacts facts;
    facts.list_approved = {"Bellows 2.4.0", "Mei 1.3.0"};
    facts.can_restart = true;
    auto notices = start_notices(facts);
    const Notice* n = find(notices, "plugins-look");
    CHECK((notices.size() == 1 && n != nullptr && n->kind == NoticeKind::Info && n->until_closed));
    if (n == nullptr || n->rows.size() != 1) return;
    CHECK((n->title == "Anvil" && n->rows[0].icon == NoticeRow::Icon::Listed && !n->rows[0].action));
    CHECK((n->rows[0].strong == "Bellows 2.4.0, Mei 1.3.0" && n->rows[0].weak == "approved by the team's list · after a restart"));
    CHECK((n->actions.size() == 2 && n->actions[0].type == NoticeAction::Type::Close &&
          n->actions[1].type == NoticeAction::Type::Restart && n->actions[1].label == "Restart game..."));
    // Without anvil-game's restart(): [Later] alone.
    facts.can_restart = false;
    CHECK(find(start_notices(facts), "plugins-look")->actions.size() == 1);

    // An update the list does not list yet has its own row, and counts in the title.
    facts.list_approved.clear();
    facts.mod_plugins = {mod_row("new", "pending"), mod_row("upd", "update-pending")};
    facts.unlisted_updates = {"upd"};
    notices = start_notices(facts);
    n = find(notices, "plugins-look");
    if (n == nullptr || n->rows.size() != 2) {
        CHECK(false);
        return;
    }
    CHECK((n->title == "Anvil · 2 plugins need a look" && n->rows[0].strong == "new name" && n->weak_lines.empty()));
    CHECK((n->rows[1].strong == "upd name 2.4.0" && n->rows[1].weak == "isn't on the team's list yet; 2.3.0 runs"));
    CHECK((n->rows[1].action && n->rows[1].action->plugin == "upd"));
    facts.mod_plugins.push_back(mod_row("two", "update-pending"));
    facts.unlisted_updates.push_back("two");
    n = find(notices = start_notices(facts), "plugins-look");
    CHECK((n != nullptr && n->rows.size() == 2 && n->rows[1].strong == "upd name 2.4.0, two name 2.4.0" &&
          n->rows[1].weak == "aren't on the team's list yet"));

    // A failed request: the waiting row is followed by the weak line.
    facts.unlisted_updates.clear();
    facts.list_failed = true;
    n = find(notices = start_notices(facts), "plugins-look");
    CHECK((n != nullptr && n->rows.size() == 1 && n->weak_lines.size() == 1 &&
          n->weak_lines[0] == "Couldn't download the team's list this time."));
}

TEST_CASE("notices: the plugins the team's list warns about, grouped; security also without notifications", "[overlay_tests]") {
    const auto warning = [](const std::string& id, ListWarning::Kind kind, bool kept = false) {
        ListWarning w;
        w.id = id;
        w.name = id + " name";
        w.version = "1.0.0";
        w.hash = std::string(64, 'a');
        w.kind = kind;
        w.date = "2026-12-01";
        w.reason = "Crashes on load.";
        w.kept = kept;
        return w;
    };
    StartFacts facts;
    ModRow pending;
    pending.id = "pending";
    pending.name = "Pending";
    pending.state = "pending";
    pending.can_approve = true;
    ModRow blocked = pending;  // a first approval with a harmful hash: named by its warning, not invited
    blocked.id = "blocked";
    facts.mod_plugins = {pending, blocked};
    facts.list_warnings = {warning("blocked", ListWarning::Kind::Harmful), warning("sec", ListWarning::Kind::Security),
                           warning("crash", ListWarning::Kind::Crash), warning("kept", ListWarning::Kind::Gameplay, true)};
    auto notices = start_notices(facts);
    const Notice* n = find(notices, "plugins-look");
    CHECK((n != nullptr && n->kind == NoticeKind::Error && n->until_closed && !n->without_notifications));
    if (n == nullptr) return;
    CHECK((n->title == "Anvil · 4 plugins need a look" && n->rows.size() == 2));
    if (n->rows.size() != 2) return;
    CHECK((n->rows[0].icon == NoticeRow::Icon::Harmful && n->rows[0].bad && n->rows[0].strong == "3 withdrawn or harmful"));
    CHECK(n->rows[0].weak == "blocked name (harmful), sec name (security problem), crash name (crashes the game)");
    CHECK((n->rows[0].action && n->rows[0].action->plugin == "blocked"));
    CHECK((n->rows[1].icon == NoticeRow::Icon::Waits && n->rows[1].strong == "Pending" && n->rows[1].weak == "waits for your approval"));
    // With notifications off: only the security problem and the harmful plugin.
    const Notice* quiet = find(notices, "plugins-look-quiet");
    CHECK((quiet != nullptr && quiet->without_notifications && quiet->rows.size() == 1 && quiet->weak_lines.size() == 1));
    if (quiet == nullptr || quiet->rows.empty()) return;
    CHECK((quiet->title == "Anvil · 2 plugins need a look" && quiet->rows[0].strong == "2 withdrawn or harmful"));
    CHECK(quiet->weak_lines[0] == "Other news is in the Plugins tab.");
    // A withdrawal for a crash alone: a warning, and nothing without notifications.
    facts.mod_plugins.clear();
    facts.list_warnings = {warning("crash", ListWarning::Kind::Crash), warning("kept", ListWarning::Kind::Security, true)};
    notices = start_notices(facts);
    n = find(notices, "plugins-look");
    CHECK((n != nullptr && n->kind == NoticeKind::Warning && n->title == "Anvil · 1 plugin needs a look" && !n->rows[0].bad));
    CHECK(find(notices, "plugins-look-quiet") == nullptr);
    // Kept versions only: no notice.
    facts.list_warnings = {warning("kept", ListWarning::Kind::Security, true)};
    CHECK(start_notices(facts).empty());
    // anvil.log: one line each, English.
    const std::string line = list_warning_log_line(warning("crash", ListWarning::Kind::Crash));
    CHECK(line == "the team's list: crash 1.0.0 (folder hash aaaaaaaaaaaa) was withdrawn on 2026-12-01 (it crashes the "
                  "game): Crashes on load.; nothing is revoked or disabled until the player chooses");
    CHECK(list_warning_log_line(warning("bad", ListWarning::Kind::Harmful, false)).find("is known to be harmful since 2026-12-01") !=
          std::string::npos);
    CHECK(list_warning_log_line(warning("k", ListWarning::Kind::Gameplay, true)).ends_with("the player keeps using it"));
}

TEST_CASE("notices: what the start knows shows at once; only the plugins that need a look wait for the list", "[overlay_tests]") {
    // A new crash, a plugin that failed, and a plugin in a mod that waits.
    StartFacts facts;
    facts.plugins = {row("anvil-game", "loaded"), row("c", "failed", "boom")};
    CrashInfo crash;
    crash.is_new = true;
    crash.level = "in_plugin_code";
    crash.plugins = {"c"};
    crash.name = "2026-12-03_10-00-00";
    facts.crash = crash;
    ModRow waiting;
    waiting.id = "w";
    waiting.state = "pending";
    waiting.can_approve = true;
    facts.mod_plugins = {waiting};
    facts.list_approved = {"Bellows 2.4.0"};
    const auto ids = [](const std::vector<Notice>& notices) {
        std::vector<std::string> out;
        for (const Notice& n : notices) out.push_back(n.id);
        return out;
    };
    // known_notices needs no fact of the team's list: what build_start_notices
    // has before the request ends gives the same notices.
    StartFacts before_list;
    before_list.plugins = facts.plugins;
    before_list.crash = facts.crash;
    CHECK(ids(known_notices(facts)) == std::vector<std::string>({"crash", "not-loaded"}));
    CHECK(ids(known_notices(before_list)) == ids(known_notices(facts)));
    CHECK(ids(look_notices(facts)) == std::vector<std::string>({"plugins-look"}));
    CHECK(look_notices(before_list).empty());
    // start_notices is both, in that order.
    std::vector<std::string> both = ids(known_notices(facts));
    for (const std::string& id : ids(look_notices(facts))) both.push_back(id);
    CHECK(ids(start_notices(facts)) == both);
}

TEST_CASE("notices: the notification time counts frames the player could see", "[overlay_tests]") {
    CHECK((seen_ms(16, true) == 16 && seen_ms(0, true) == 0));
    // A game in the background, or a stall such as a save loading between two frames.
    CHECK((seen_ms(16, false) == 0 && seen_ms(30'000, true) == kMaxSeenFrameMs));
}

TEST_CASE("notices: the bar and the words say the time left; three stand, the rest wait", "[overlay_tests]") {
    CHECK(time_left(0, 30) == 1.0f);
    CHECK(time_left(15'000, 30) == 0.5f);
    CHECK(time_left(30'000, 30) == 0.0f);
    CHECK(time_left(90'000, 30) == 0.0f);
    CHECK(time_left(5'000, 0) == 1.0f);  // 0: it stays until closed
    // The bar's ends keep inside the rounded corners: at its lowest row the curve is
    // furthest in (radius 10 at 100 %, 15 at 150 %; the bar 3 and 5 px tall).
    CHECK(corner_inset(10.0f, 0.0f) == 10.0f);
    CHECK(corner_inset(10.0f, 10.0f) == 0.0f);
    CHECK(corner_inset(0.0f, 1.0f) == 0.0f);
    CHECK(std::abs(corner_inset(10.0f, 1.0f) - (10.0f - std::sqrt(19.0f))) < 1e-4f);
    CHECK(corner_inset(15.0f, 1.0f) > corner_inset(15.0f, 5.0f));
    CHECK(std::abs(corner_inset(15.0f, 1.0f) - (15.0f - std::sqrt(29.0f))) < 1e-4f);
    CHECK(closes_in_text(0, 30) == "Closes in 30 s. It stays in Notices.");
    CHECK(closes_in_text(20'001, 30) == "Closes in 10 s. It stays in Notices.");  // rounded up
    CHECK(closes_in_text(29'999, 30) == "Closes in 1 s. It stays in Notices.");
    CHECK(closes_in_text(31'000, 30) == "Closes in 1 s. It stays in Notices.");  // never "0 s"
    CHECK(more_notices_text(1) == "1 more in the Anvil panel");
    CHECK(more_notices_text(2) == "2 more in the Anvil panel");
    CHECK(kMaxStackedNotices == 3);
}

TEST_CASE("notices: What's new is short, names the plugins that changed, and leads to the panel", "[overlay_tests]") {
    anvil::ui::WhatsNew change;
    change.anvil_from = "1.29.0";
    change.anvil_to = "1.30.0";
    change.anvil_notes = {"One.", "Two.", "Three.", "Four.", "Five.", "Six."};
    for (const char* id : {"a", "b", "c", "d", "e"}) change.plugins.push_back({id, std::string(id) + " name", "1.0.0", "1.1.0", {}});
    const Notice n = whats_new_notice(change);
    CHECK(n.id == "whats-new");
    CHECK(n.kind == NoticeKind::Info);
    CHECK(n.title == "What's new in Anvil 1.30.0");
    CHECK(!n.lasting);
    CHECK(!n.until_closed);  // it closes by itself, after the notification time
    CHECK(n.lines == std::vector<std::string>{"One.", "Two.", "Three.", "Four."});
    REQUIRE(n.rows.size() == kWhatsNewPlugins);
    CHECK(n.rows[0].icon == NoticeRow::Icon::None);
    CHECK(n.rows[0].strong == "a name");
    CHECK(n.rows[0].weak == "1.0.0 \xE2\x86\x92 1.1.0");
    CHECK(n.weak_lines == std::vector<std::string>{"2 more changes in the panel", "2 more plugins were updated"});
    REQUIRE(n.actions.size() == 1);
    CHECK(n.actions[0].type == NoticeAction::Type::OpenPanel);
    CHECK(n.actions[0].label == "All changes");

    // Plugins only.
    anvil::ui::WhatsNew plugins;
    plugins.plugins.push_back({"bellows", "Bellows", "2.2.0", "3.0.0", {"Faster months."}});
    const Notice p = whats_new_notice(plugins);
    CHECK(p.title == "1 plugin was updated");
    CHECK(p.lines.empty());
    CHECK(p.weak_lines.empty());

    // A version without lines: the release page.
    anvil::ui::WhatsNew bare;
    bare.anvil_to = "1.30.1";
    const Notice b = whats_new_notice(bare);
    CHECK(b.lines == std::vector<std::string>{"Anvil was updated to 1.30.1; its changes are on the release page."});
    REQUIRE(b.actions.size() == 2);
    CHECK(b.actions[0].type == NoticeAction::Type::OpenLink);
    CHECK(b.actions[0].url == "https://github.com/happy-dwarf-team/anvil/releases/tag/v1.30.1");
    bare.anvil_from = "1.29.0";
    CHECK(whats_new_notice(bare).lines ==
          std::vector<std::string>{"Anvil was updated from 1.29.0 to 1.30.1; its changes are on the release page."});
}

TEST_CASE("notices: Harmony is also installed, with the switch and staying", "[overlay_tests]") {
    const Notice n = other_loader_notice();
    CHECK(n.id == "other-loader");
    CHECK(n.kind == NoticeKind::Info);
    CHECK(n.until_closed);  // asked once, so it waits for the answer
    REQUIRE(n.actions.size() == 2);
    CHECK(n.actions[0].type == NoticeAction::Type::SwitchLoader);
    CHECK(n.actions[1].type == NoticeAction::Type::Close);
}

TEST_CASE("notices: the list's warnings from the overlay's model", "[overlay_tests]") {
    OverlayPlugins plugins;
    anvil::ui::PluginSnap crash;
    crash.id = "crash";
    crash.name = "Crash";
    crash.version = "1.0.0";
    crash.source.hash = std::string(64, 'b');
    crash.source.withdrawn = anvil::ui::Withdrawal{"2026-12-01", anvil::ui::WithdrawalKind::Crash, "Crashes.", false};
    anvil::ui::PluginSnap harmful = crash;
    harmful.id = "harmful";
    harmful.source.withdrawn.reset();
    harmful.source.blocked = anvil::ui::Blocked{"2026-12-02", "Sends files."};
    anvil::ui::PluginSnap off = crash;  // disabled: it does not load at the next start
    off.id = "off";
    off.saved.on = false;
    anvil::ui::PluginSnap fine = crash;
    fine.id = "fine";
    fine.source.withdrawn.reset();
    // A hold keeps it out: its own notice (ADR 0016 A3) and the loader's line say so.
    anvil::ui::PluginSnap held = harmful;
    held.id = "held";
    held.next.why = anvil::ui::LoadState::Why::Held;
    plugins.model.plugins = {crash, harmful, off, fine, held};
    const std::vector<ListWarning> w = list_warnings(plugins);
    CHECK(w.size() == 2);
    if (w.size() != 2) return;
    CHECK((w[0].id == "harmful" && w[0].kind == ListWarning::Kind::Harmful && w[0].date == "2026-12-02" && w[0].reason == "Sends files."));
    CHECK((w[1].id == "crash" && w[1].kind == ListWarning::Kind::Crash && w[1].hash == std::string(64, 'b') && !w[1].kept));
}

TEST_CASE("notices: ironman and multiplayer", "[overlay_tests]") {
    SessionFacts facts;
    CHECK(session_notices(facts).empty());
    facts.session = true;
    CHECK(session_notices(facts).empty());  // single player
    facts.ironman = true;
    CHECK(session_notices(facts).empty());  // no gameplay plugin acts
    facts.gameplay_active = 1;
    auto notices = session_notices(facts);
    CHECK((notices.size() == 1 && notices[0].id == "ironman" && notices[0].lasting));
    CHECK(!notices[0].closable);  // §13: permanent while a gameplay plugin acts by opt-in
    CHECK(notices[0].lines.size() == 1);  // a core that names no one: the count only
    facts.acting = {"tongs", "smithy.drill_all"};  // a plugin and a module (ADR 0011)
    facts.gameplay_active = 2;
    notices = session_notices(facts);
    CHECK((notices.size() == 1 && notices[0].lines.size() == 2 &&
          notices[0].lines[1] == "Acting because you allowed it: tongs, smithy.drill_all"));
    facts.acting.clear();
    facts.gameplay_active = 1;
    facts.ironman = false;
    facts.multiplayer = true;
    facts.gameplay_hash = "ABCD-EF01-2345-6789";
    notices = session_notices(facts);
    CHECK((notices.size() == 1 && notices[0].id == "multiplayer" && notices[0].lasting));
    CHECK(notices[0].closable);  // it covers the top right corner for the whole session
    CHECK((notices[0].lines.size() == 2 &&
          notices[0].lines[0] == "Multiplayer code: ABCD-EF01-2345-6789. Every player should see the same."));
    // What the code covers and what it cannot prove (design §13).
    CHECK((notices[0].lines[1].starts_with("It covers Anvil's version and the files and settings") &&
          notices[0].lines[1].find("can do more than it says") != std::string::npos));
    facts.gameplay_active = 0;
    CHECK((session_notices(facts)[0].lines.size() == 1 &&
          session_notices(facts)[0].lines[0] == "No plugin that says it changes the game acts in this game."));
    facts.session = false;
    CHECK(session_notices(facts).empty());
}

TEST_CASE("menu badge: clear of the main menu's widgets at the usual resolutions and every scale", "[overlay_tests]") {
    // The main menu of EU4 1.37.5 as Tongs' ui tree reads it at 1280x720 and
    // game_ui_scale 1: the logos keep to the top corners and the bottom bar to
    // the bottom centre (the 3440x1440 menu agrees), all of it grown by the
    // game's interface scale s, which the game keeps at most height / 720
    // (min_gui 1280x720). The Continue row is there when a save exists.
    const auto widgets = [](float w, float h, float s) {
        return std::vector<BadgeRect>{
            {0, 19 * s, 640 * s, 180 * s},                       // mainmenu_panel_upperleft (the logo)
            {w - 210 * s, 14 * s, 192 * s, 192 * s},             // mainmenu_panel_upperright
            {w / 2 - 542 * s, h - 64 * s, 253 * s, 64 * s},      // version_background
            {w / 2 - 339 * s, h - 140 * s, 683 * s, 140 * s},    // frontend_bottom_bg (Single Player ... Exit)
            {w / 2 + 263 * s, h - 65 * s, 377 * s, 65 * s},      // PersistentSocialButtons
            {w / 2 - 205 * s, h - 205 * s, 375 * s, 90 * s},     // the Continue row
        };
    };
    const auto overlap = [](const BadgeRect& a, const BadgeRect& b) {
        return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
    };
    const float sizes[][2] = {{1280, 720}, {1366, 768}, {1600, 900}, {1920, 1080},
                              {2560, 1080}, {2560, 1440}, {3440, 1440}};
    int clear = 0, cases = 0;
    for (const auto& size : sizes) {
        for (float s = 1.0f; s <= size[1] / 720.0f + 0.001f; s += 0.25f) {
            for (float k = 0.75f; k <= 2.5f; k += 0.25f) {
                // At most "Anvil 10.10.10" in Segoe UI 17 px, a dot and the window's padding.
                const BadgeRect r = menu_badge_rect(MenuKind::Main, size[0], size[1], 150.0f * k, 40.0f * k);
                bool ok = r.x >= 0 && r.y >= 0 && r.x + r.w <= size[0] && r.y + r.h <= size[1];
                for (const BadgeRect& w : widgets(size[0], size[1], s)) ok = ok && !overlap(r, w);
                if (!ok) std::printf("  covers the menu at %gx%g, game scale %g, overlay scale %g\n", size[0], size[1], s, k);
                clear += ok ? 1 : 0;
                ++cases;
            }
        }
    }
    CHECK((clear == cases && cases > 7 * 8));
    // 12 px from the left edge, halfway down.
    const BadgeRect r = menu_badge_rect(MenuKind::Main, 2560, 1440, 100, 30);
    CHECK((r.x == 12 && r.y == 705 && r.w == 100 && r.h == 30));
    CHECK(menu_badge_rect(MenuKind::Main, 40, 20, 100, 30).y == 12);  // never above the top
}

TEST_CASE("menu badge: clear of the in-game menu", "[overlay_tests]") {
    // The in-game menu's frame (menu/menu, GFX_menu with its lions and crown),
    // measured with Tongs on Steam 1.37.5 (6.12.2026): 473x524 at (406, 92) in
    // 1280x720 at game scale 1, and 568x629 at (1434, 398) in 3440x1440, whose
    // scale is 1.2. It is centred, give or take 8 px; the rect below is wider by
    // that. The game caps its interface scale at height/720.
    const auto menu_frame = [](float w, float h, float s) {
        return BadgeRect{w / 2 - 245 * s, h / 2 - 275 * s, 490 * s, 550 * s};
    };
    const auto overlap = [](const BadgeRect& a, const BadgeRect& b) {
        return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
    };
    const float sizes[][2] = {{1280, 720},  {1366, 768},  {1600, 900},  {1920, 1080}, {1920, 1200},
                              {2560, 1080}, {2560, 1440}, {2560, 1600}, {3440, 1440}, {3840, 2160}};
    int clear = 0, cases = 0;
    for (const auto& size : sizes) {
        for (float s = 1.0f; s <= size[1] / 720.0f + 0.001f; s += 0.25f) {
            for (float k = 0.75f; k <= 2.5f; k += 0.25f) {
                const BadgeRect r = menu_badge_rect(MenuKind::InGame, size[0], size[1], 150.0f * k, 40.0f * k);
                const bool ok = r.x >= 0 && r.y >= 0 && r.x + r.w <= size[0] && r.y + r.h <= size[1] &&
                                !overlap(r, menu_frame(size[0], size[1], s));
                if (!ok) std::printf("  covers the in-game menu at %gx%g, game scale %g, overlay scale %g\n", size[0], size[1], s, k);
                clear += ok ? 1 : 0;
                ++cases;
            }
        }
    }
    CHECK((clear == cases && cases > 10 * 8));
    // Where the main menu has it, as measured in the game (12, 345 at 1280x720).
    const BadgeRect in_game = menu_badge_rect(MenuKind::InGame, 1280, 720, 108, 30);
    const BadgeRect main = menu_badge_rect(MenuKind::Main, 1280, 720, 108, 30);
    CHECK((in_game.x == main.x && in_game.y == main.y && in_game.x == 12 && in_game.y == 345));
}

TEST_CASE("menu badge: the tooltip", "[overlay_tests]") {
    AnvilControlStatus status{};
    status.loaded = 4;
    status.skipped = 1;
    auto lines = menu_badge_tooltip(status, 0, false, "Ctrl+Shift+F12");
    CHECK((lines.size() == 2 && lines[0] == "4 loaded, 0 failed, 1 skipped" &&
          lines[1] == "Click to open the Anvil panel, or press Ctrl+Shift+F12."));
    CHECK(menu_badge_tooltip(status, 0, false, "")[1] == "Click to open the Anvil panel.");
    CHECK(menu_badge_tooltip(status, 0, true, "F11")[1] == "Click to close the Anvil panel.");
    lines = menu_badge_tooltip(status, 2, true, "F11");
    CHECK((lines.size() == 3 && lines[1] == "2 plugins wait for this game version" &&
          lines[2] == "Click to close the Anvil panel."));
}

TEST_CASE("release check: settings.toml's options are ReleaseConsent's, ask by default", "[overlay_tests]") {
    const fs::path file = fs::path(__FILE__).parent_path().parent_path() / "plugins" / "anvil-overlay" / "settings.toml";
    const anvil::SettingsFileResult schema = anvil::load_settings(file);
    CHECK(schema.file.has_value());
    bool found = false;
    for (const anvil::Setting& s : schema.file ? schema.file->settings : std::vector<anvil::Setting>{}) {
        if (s.name != "release_check") continue;
        found = true;
        CHECK((s.type == anvil::SettingType::Enum && s.options.size() == 3 && !s.restart));
        CHECK((s.options.size() == 3 && s.options[static_cast<size_t>(ReleaseConsent::Ask)].name == "ask" &&
              s.options[static_cast<size_t>(ReleaseConsent::On)].name == "on" &&
              s.options[static_cast<size_t>(ReleaseConsent::Off)].name == "off"));
        CHECK(s.default_value.integer == static_cast<int64_t>(ReleaseConsent::Ask));
    }
    CHECK(found);
}

TEST_CASE("release check: the notice of a newer release", "[overlay_tests]") {
    anvil::net::Release latest{"v1.15.0", "https://github.com/happy-dwarf-team/anvil/releases/tag/v1.15.0"};
    const auto notice = release_notice(latest, "1.14.0", "");
    CHECK(notice.has_value());
    if (notice) {
        CHECK((notice->id == "release" && notice->kind == NoticeKind::Info && !notice->until_closed && !notice->lasting));
        CHECK(notice->title == "Anvil v1.15.0 is available.");
        CHECK((!notice->lines.empty() && notice->lines[0].find("Anvil 1.14.0") != std::string::npos &&
              notice->lines[0].find("AnvilManager.exe") != std::string::npos));
        CHECK((notice->actions.size() == 2 && notice->actions[0].type == NoticeAction::Type::OpenLink &&
              notice->actions[0].url == latest.url && notice->actions[1].type == NoticeAction::Type::CopyLink));
    }
    CHECK(!release_notice(latest, "1.15.0", ""));        // the same version
    CHECK(!release_notice(latest, "1.16.0", ""));        // a newer one runs
    CHECK(!release_notice(latest, "1.14.0", "v1.15.0"));  // the player closed it
    CHECK(release_notice(latest, "1.14.0", "v1.14.1"));   // a release after the closed one
    CHECK(!release_notice({"nightly", latest.url}, "1.14.0", ""));
    CHECK((dismissed_tag("v1.15.0\r\n") == "v1.15.0" && dismissed_tag("") == "" &&
          dismissed_tag("  v1.2.0 \nx") == "v1.2.0"));
}

namespace {

AnvilUpdateStatus update_status(uint32_t phase) {
    AnvilUpdateStatus s{};
    s.size = sizeof s;
    s.phase = phase;
    std::snprintf(s.running, sizeof s.running, "%s", "1.28.0");
    std::snprintf(s.installed, sizeof s.installed, "%s", "1.28.0");
    std::snprintf(s.latest, sizeof s.latest, "%s", "1.29.0");
    return s;
}

}  // namespace

TEST_CASE("updates: the overlay's choice, else its older option, else the Manager's, else the question", "[overlay_tests]") {
    using anvil::update::Updates;
    CHECK(effective_updates(UpdatesOption::Off, "on", "updates = \"auto\"\n") == Updates::Off);
    CHECK(effective_updates(UpdatesOption::Notify, "off", "") == Updates::Notify);
    CHECK(effective_updates(UpdatesOption::Auto, "ask", "") == Updates::Auto);
    // Ask: the older release_check, then manager.toml.
    CHECK(effective_updates(UpdatesOption::Ask, "on", "updates = \"off\"\n") == Updates::Notify);
    CHECK(effective_updates(UpdatesOption::Ask, "off", "") == Updates::Off);
    CHECK(effective_updates(UpdatesOption::Ask, "ask", "updates = \"off\"\n") == Updates::Off);
    CHECK(effective_updates(UpdatesOption::Ask, "ask", "updates = \"auto\"\n") == Updates::Auto);
    CHECK(effective_updates(UpdatesOption::Ask, "ask", "asked_releases = true\ncheck_releases = true\n") == Updates::Notify);
    CHECK(effective_updates(UpdatesOption::Ask, "ask", "asked_releases = true\ncheck_releases = false\n") == Updates::Off);
    CHECK(effective_updates(UpdatesOption::Ask, "ask", "updates = \"ask\"\n") == Updates::Ask);
    CHECK(effective_updates(UpdatesOption::Ask, "ask", "") == Updates::Ask);

    CHECK(toml_updates("updates = \"notify\"\n") == Updates::Notify);
    CHECK(toml_updates("  updates=\"off\"  \r\n") == Updates::Off);
    CHECK(toml_updates("updates = \"automatic\"\n") == Updates::Auto);  // the overlay's spelling
    CHECK(!toml_updates("updates = \"sometimes\"\n"));
    CHECK(!toml_updates("updates = notify\n"));
    CHECK(!toml_updates("[game]\nupdates = \"auto\"\n"));  // in a table: not the Manager's choice
    CHECK(!toml_updates("check_updates = \"auto\"\n"));
}

TEST_CASE("updates: settings.toml's options are UpdatesOption's, ask by default", "[overlay_tests]") {
    const fs::path file = fs::path(__FILE__).parent_path().parent_path() / "plugins" / "anvil-overlay" / "settings.toml";
    const anvil::SettingsFileResult schema = anvil::load_settings(file);
    bool found = false;
    for (const anvil::Setting& s : schema.file ? schema.file->settings : std::vector<anvil::Setting>{}) {
        if (s.name != "updates") continue;
        found = true;
        CHECK((s.type == anvil::SettingType::Enum && s.options.size() == 4 && !s.restart));
        CHECK((s.options.size() == 4 && s.options[static_cast<size_t>(UpdatesOption::Ask)].name == "ask" &&
              s.options[static_cast<size_t>(UpdatesOption::Off)].name == "off" &&
              s.options[static_cast<size_t>(UpdatesOption::Notify)].name == "notify" &&
              s.options[static_cast<size_t>(UpdatesOption::Auto)].name == "automatic"));
        CHECK(s.default_value.integer == static_cast<int64_t>(UpdatesOption::Ask));
    }
    CHECK(found);
}

TEST_CASE("updates: the question offers automatic updates only when the build can do them", "[overlay_tests]") {
    const Notice ask = updates_question(false);
    CHECK((ask.id == "update-question" && ask.until_closed && ask.title == "How should Anvil update?"));
    CHECK((ask.actions.size() == 2 && ask.actions[0].type == NoticeAction::Type::UpdatesNotify &&
          ask.actions[1].type == NoticeAction::Type::UpdatesOff && ask.rows.size() == 2));
    const Notice with_auto = updates_question(true);
    CHECK((with_auto.actions.size() == 3 && with_auto.actions[0].type == NoticeAction::Type::UpdatesAuto &&
          with_auto.actions[0].label == "Update automatically"));
}

TEST_CASE("updates: the offer, the download, the version for the next start, what failed", "[overlay_tests]") {
    // Nothing to say before a check, when up to date, or when off.
    CHECK(!update_notice(update_status(ANVIL_UPDATE_IDLE), {}, false));
    CHECK(!update_notice(update_status(ANVIL_UPDATE_UP_TO_DATE), {}, false));
    CHECK(!update_notice(update_status(ANVIL_UPDATE_OFF), {}, false));

    AnvilUpdateStatus newer = update_status(ANVIL_UPDATE_NEWER);
    const auto offer = update_notice(newer, {"A faster start."}, false);
    REQUIRE(offer.has_value());
    CHECK((offer->id == "update" && offer->title == "Anvil 1.29.0 is out" && !offer->until_closed));
    CHECK((offer->lines.size() == 2 && offer->lines[0] == "You have 1.28.0." && offer->lines[1].find("A faster start.") != std::string::npos));
    CHECK((offer->actions.size() == 2 && offer->actions[0].type == NoticeAction::Type::UpdateNow &&
          offer->actions[1].type == NoticeAction::Type::Close));
    newer.pin_signed = 1;
    CHECK(update_notice(newer, {}, false)->lines[0] == "You have 1.28.0. The Anvil team checked and signed this release.");
    CHECK(!update_notice(newer, {}, true));  // closed in this start

    AnvilUpdateStatus running = update_status(ANVIL_UPDATE_RUNNING);
    running.step = ANVIL_UPDATE_STEP_DOWNLOAD;
    running.done = 5 * 1024 * 1024;
    running.total = 10 * 1024 * 1024;
    const auto download = update_notice(running, {}, false);
    REQUIRE(download.has_value());
    CHECK((download->title == "Downloading Anvil 1.29.0" && download->until_closed));
    CHECK((!download->lines.empty() && download->lines[0].find("Step 1 of 5") != std::string::npos &&
          download->lines[0].find("5.0 of 10 MB") != std::string::npos));
    CHECK((download->progress && *download->progress > 0.09f && *download->progress < 0.11f));
    CHECK((download->actions.size() == 1 && download->actions[0].type == NoticeAction::Type::UpdateCancel));
    running.step = ANVIL_UPDATE_STEP_SWITCH;
    const auto finishing = update_notice(running, {}, false);
    CHECK((finishing && finishing->actions.empty() && finishing->lines[0].find("Step 5 of 5") != std::string::npos));
    CHECK((update_progress(running) && *update_progress(running) >= 0.8f && !update_progress(newer)));

    AnvilUpdateStatus staged = update_status(ANVIL_UPDATE_STAGED);
    std::snprintf(staged.staged, sizeof staged.staged, "%s", "1.29.0");
    const auto ready = update_notice(staged, {}, false);
    CHECK((ready && ready->title == "Anvil 1.29.0 is ready" &&
          ready->lines[0] == "It starts with the next game start. This game keeps 1.28.0."));

    AnvilUpdateStatus failed = update_status(ANVIL_UPDATE_FAILED);
    failed.error = ANVIL_UPDATE_ERROR_WRITE_DENIED;
    const auto denied = update_notice(failed, {}, false);
    CHECK((denied && denied->until_closed && denied->title == "Anvil 1.29.0 couldn't be installed" &&
          denied->actions[0].type == NoticeAction::Type::OpenManager));
    failed.error = ANVIL_UPDATE_ERROR_HASH_MISMATCH;
    std::snprintf(failed.message, sizeof failed.message, "%s", "the package's SHA-256 differs from the pin");
    const auto mismatch = update_notice(failed, {}, false);
    CHECK((mismatch && mismatch->title == "The download didn't match" && mismatch->actions.size() == 2 &&
          mismatch->actions[0].type == NoticeAction::Type::UpdateNow && mismatch->actions[1].type == NoticeAction::Type::CopyLink &&
          mismatch->actions[1].url == failed.message));
    // Cancelled: the service is back at the offer; the notice says nothing changed and offers it again.
    const Notice cancelled = update_cancelled_notice(update_status(ANVIL_UPDATE_NEWER));
    CHECK((cancelled.title == "Update cancelled" && cancelled.kind == NoticeKind::Info &&
          cancelled.lines[0] == "Nothing changed. The game starts with Anvil 1.28.0." && cancelled.actions.size() == 1 &&
          cancelled.actions[0].type == NoticeAction::Type::UpdateNow));
    // A check that could not reach the pin says so in anvil.log only.
    failed.error = ANVIL_UPDATE_ERROR_OFFLINE;
    failed.latest[0] = '\0';
    CHECK(!update_notice(failed, {}, false));
    failed.error = ANVIL_UPDATE_ERROR_PIN_UNSIGNED;
    CHECK(update_notice(failed, {}, false)->title == "The Anvil team's release list can't be read");
}

TEST_CASE("updates: a catalog plugin's update, offered, downloading, staged, failed", "[overlay_tests]") {
    AnvilUpdatePlugin p{};
    p.size = sizeof p;
    p.state = ANVIL_UPDATE_PLUGIN_OFFERED;
    std::snprintf(p.id, sizeof p.id, "%s", "map-tools");
    std::snprintf(p.name, sizeof p.name, "%s", "Map Tools");
    std::snprintf(p.installed, sizeof p.installed, "%s", "1.0.0");
    std::snprintf(p.version, sizeof p.version, "%s", "1.1.0");

    const Notice offer = plugin_update_notice(p);
    CHECK((offer.id == "plugin-update:map-tools" && offer.kind == NoticeKind::Info && offer.until_closed));
    CHECK(offer.title == "Map Tools 1.1.0 is out");
    CHECK(offer.lines == std::vector<std::string>{
                             "You have 1.0.0. The update comes in at the next start; this game keeps the version it loaded."});
    REQUIRE(offer.actions.size() == 2);
    CHECK((offer.actions[0].type == NoticeAction::Type::StagePlugin && offer.actions[0].plugin == "map-tools" &&
           offer.actions[0].label == "Update at the next start"));
    CHECK((offer.actions[1].type == NoticeAction::Type::Close && offer.actions[1].label == "Not now"));
    p.affects_gameplay = 1;
    CHECK(plugin_update_notice(p).lines.back() == "It changes the game: everyone in a multiplayer game needs the same version.");
    p.name[0] = '\0';
    CHECK(plugin_update_notice(p).title == "map-tools 1.1.0 is out");  // no name: the id
    std::snprintf(p.name, sizeof p.name, "%s", "Map Tools");

    p.state = ANVIL_UPDATE_PLUGIN_STAGING;
    p.done = 1024 * 1024;
    p.total = 4 * 1024 * 1024;
    const Notice download = plugin_update_notice(p);
    CHECK((download.id == offer.id && download.title == "Downloading Map Tools 1.1.0" && download.until_closed));
    CHECK(download.lines == std::vector<std::string>{"1.0 of 4.0 MB"});
    CHECK((download.progress && *download.progress > 0.24f && *download.progress < 0.26f));
    CHECK((download.actions.size() == 1 && download.actions[0].type == NoticeAction::Type::UpdateCancel));

    p.state = ANVIL_UPDATE_PLUGIN_STAGED;
    const Notice staged = plugin_update_notice(p);
    CHECK((staged.title == "Map Tools 1.1.0 comes in at the next start" && !staged.until_closed && staged.actions.empty()));
    CHECK(staged.lines == std::vector<std::string>{"This game keeps the version it loaded."});

    p.state = ANVIL_UPDATE_PLUGIN_FAILED;
    p.error = ANVIL_UPDATE_ERROR_HASH_MISMATCH;
    std::snprintf(p.message, sizeof p.message, "%s", "the zip's SHA-256 differs from the catalog's");
    const Notice failed = plugin_update_notice(p);
    CHECK((failed.kind == NoticeKind::Warning && failed.title == "Map Tools 1.1.0 couldn't be downloaded"));
    CHECK(failed.lines == std::vector<std::string>{"It differs from the file the Anvil team checked, so Anvil deleted it."});
    REQUIRE(failed.actions.size() == 2);
    CHECK((failed.actions[0].type == NoticeAction::Type::StagePlugin && failed.actions[0].label == "Try again"));
    CHECK((failed.actions[1].type == NoticeAction::Type::CopyLink && failed.actions[1].url == p.message));
    p.error = ANVIL_UPDATE_ERROR_OFFLINE;
    p.message[0] = '\0';
    const Notice offline = plugin_update_notice(p);
    CHECK((offline.lines[0] == "Check your connection, then try again." && offline.actions.size() == 1));
}

TEST_CASE("updates: the rollback, its question, and the version tried again", "[overlay_tests]") {
    AnvilUpdateStatus s = update_status(ANVIL_UPDATE_UP_TO_DATE);
    CHECK(!rollback_notice(s, "", false));
    std::snprintf(s.rolled_back_from, sizeof s.rolled_back_from, "%s", "1.29.0");
    const auto told = rollback_notice(s, "1.29.0", false);
    REQUIRE(told.has_value());
    CHECK((told->id == "rollback" && told->kind == NoticeKind::Warning && told->until_closed &&
          told->title == "Anvil went back to 1.28.0" && told->lines[0] == "1.29.0 stopped twice before the main menu."));
    CHECK((told->actions.size() == 2 && told->actions[0].type == NoticeAction::Type::RollbackAsk &&
          told->actions[0].label == "Try 1.29.0 again"));
    // The team withdrew it: said so, and nothing to try again.
    s.rolled_back_withdrawn = 1;
    const auto withdrawn = rollback_notice(s, "1.29.0", false);
    CHECK((withdrawn && withdrawn->title == "Anvil went back to 1.28.0" && withdrawn->actions.empty() &&
          withdrawn->lines[0] == "The Anvil team withdrew Anvil 1.29.0, so Anvil 1.28.0 stays the one that starts."));
    s.rolled_back_withdrawn = 0;
    const auto asking = rollback_notice(s, "1.29.0", true);
    CHECK((asking && asking->title == "Try 1.29.0 at the next start?" &&
          asking->actions[0].type == NoticeAction::Type::RollbackRetry && asking->actions[1].type == NoticeAction::Type::RollbackBack));
    // Tried again: current.toml names 1.29.0 with 1.28.0 as previous, and no rollback any more.
    s.phase = ANVIL_UPDATE_STAGED;
    std::snprintf(s.staged, sizeof s.staged, "%s", "1.29.0");
    std::snprintf(s.installed, sizeof s.installed, "%s", "1.29.0");
    std::snprintf(s.previous, sizeof s.previous, "%s", "1.28.0");
    const auto retried = rollback_notice(s, "1.29.0", false);
    CHECK((retried && retried->title == "Anvil 1.29.0 at the next start" && retried->actions.empty() &&
          retried->lines[0] == "If it stops twice again, Anvil goes back to 1.28.0."));
    // The version tried again has the rollback's notice, not the update's.
    CHECK(!update_notice(s, {}, false));
}

TEST_CASE("updates: the new-version notice offers automatic updates only while they can work", "[overlay_tests]") {
    AnvilUpdateStatus s = update_status(ANVIL_UPDATE_NEWER);
    std::snprintf(s.latest, sizeof s.latest, "%s", "1.29.0");
    s.mode = ANVIL_UPDATE_MODE_NOTIFY;
    const auto has_auto = [](const std::optional<Notice>& n) {
        return n && std::any_of(n->actions.begin(), n->actions.end(), [](const NoticeAction& a) {
                   return a.type == NoticeAction::Type::UpdatesAuto && a.label == "Update automatically from now on";
               });
    };
    CHECK_FALSE(has_auto(update_notice(s, {}, false)));  // no key in the build, no signed pin
    s.auto_available = 1;
    CHECK_FALSE(has_auto(update_notice(s, {}, false)));  // a pin from main, not signed
    s.pin_signed = 1;
    const auto offered = update_notice(s, {}, false);
    CHECK(has_auto(offered));
    REQUIRE(offered->actions.size() == 3);
    CHECK(offered->actions[0].type == NoticeAction::Type::UpdateNow);
    CHECK(offered->actions[1].type == NoticeAction::Type::Close);
    s.mode = ANVIL_UPDATE_MODE_AUTO;  // already automatic (an offer while the check ran in auto: no key matched)
    CHECK_FALSE(has_auto(update_notice(s, {}, false)));
}

TEST_CASE("updates: a pending version that cannot go back on its own (anvil#865)", "[overlay_tests]") {
    AnvilUpdateStatus s = update_status(ANVIL_UPDATE_UP_TO_DATE);
    std::snprintf(s.installed, sizeof s.installed, "%s", "1.29.0");
    std::snprintf(s.previous, sizeof s.previous, "%s", "1.28.0");
    s.pending = 1;
    CHECK(!rollback_off_notice(s));  // a folder the player can write: the loader goes back by itself
    s.rollback_off = 1;
    const auto n = rollback_off_notice(s);
    REQUIRE(n.has_value());
    CHECK((n->id == "rollback-off" && n->kind == NoticeKind::Info && !n->until_closed && n->actions.empty()));
    CHECK(n->title == "Anvil can't go back on its own here");
    REQUIRE(n->lines.size() == 1);
    CHECK(n->lines[0] == "Only an administrator can change this game folder, so if Anvil 1.29.0 fails to start twice, "
                         "Anvil doesn't go back to 1.28.0 by itself.");
    REQUIRE(n->weak_lines.size() == 1);
    CHECK(n->weak_lines[0] == "To go back, quit the game: Anvil Manager can then go back to 1.28.0 (Overview, "
                              "Installation, \"Go back to 1.28.0\"), with administrator rights.");
    s.previous[0] = '\0';  // nothing kept: nothing to go back to
    CHECK(!rollback_off_notice(s));
}

TEST_CASE("panel key: exact match with modifiers", "[overlay_tests]") {
    const int64_t ctrl_shift_f12 = 0x7B | 0x100 | 0x200;
    CHECK(key_matches(ctrl_shift_f12, VK_F12, true, true, false));
    CHECK(!key_matches(ctrl_shift_f12, VK_F12, false, true, false));
    CHECK(!key_matches(ctrl_shift_f12, VK_F12, true, true, true));
    CHECK(!key_matches(ctrl_shift_f12, VK_F11, true, true, false));
    CHECK(!key_matches(0, VK_F12, false, false, false));
    CHECK(key_code(VK_F11, false, false, false) == VK_F11);
    CHECK((key_code(VK_CONTROL, false, true, false) == 0 && key_code(VK_LSHIFT, true, false, false) == 0));
    CHECK(key_code('A', false, false, true) == ('A' | 0x400));
}

TEST_CASE("input: codes, bindings and conflicts", "[overlay_tests]") {
    CHECK((InputRouter::valid_code(0) && InputRouter::valid_code('K' | ANVIL_INPUT_CTRL)));
    CHECK((InputRouter::valid_code(VK_RBUTTON | ANVIL_INPUT_CTRL) && InputRouter::valid_code(VK_F11)));
    CHECK((!InputRouter::valid_code(VK_CONTROL) && !InputRouter::valid_code(VK_LSHIFT | ANVIL_INPUT_SHIFT)));
    CHECK((!InputRouter::valid_code(ANVIL_INPUT_CTRL) && !InputRouter::valid_code(-1) && !InputRouter::valid_code(0x1000 | 'K')));
    InputRouter r;
    const auto handler = [](void*, const AnvilInputEvent*) {};
    AnvilInputBinding* a = nullptr;
    AnvilInputBinding* b = nullptr;
    const int64_t ctrl_k = 'K' | ANVIL_INPUT_CTRL;
    const int64_t panel = VK_F12 | ANVIL_INPUT_CTRL | ANVIL_INPUT_SHIFT;
    CHECK(r.bind(ctrl_k, 0, nullptr, nullptr, panel, &a) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK(r.bind(ctrl_k, 0x80, handler, nullptr, panel, &a) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK(r.bind(VK_SHIFT, 0, handler, nullptr, panel, &a) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK(r.bind(ctrl_k, 0, handler, nullptr, panel, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
    CHECK((r.bind(ctrl_k, ANVIL_INPUT_CONSUME, handler, nullptr, panel, &a) == ANVIL_OK && a != nullptr));
    // The second binding of a code stays inert; the first keeps it.
    CHECK((r.bind(ctrl_k, 0, handler, nullptr, panel, &b) == ANVIL_ERROR_CONFLICT && b != nullptr && b->code == 0));
    CHECK((r.set_code(b, panel, panel) == ANVIL_ERROR_CONFLICT && b->code == 0));
    CHECK((r.set_code(b, 'K', panel) == ANVIL_OK && b->code == 'K'));
    CHECK((r.set_code(b, ctrl_k, panel) == ANVIL_ERROR_CONFLICT && b->code == 0));
    CHECK(r.set_code(b, 0, panel) == ANVIL_OK);
    CHECK(r.set_code(b, 0x1000, panel) == ANVIL_ERROR_INVALID_ARGUMENT);
    // Once the first one ends, the code is free.
    CHECK((r.unbind(a) == ANVIL_OK && r.unbind(a) == ANVIL_ERROR_NOT_FOUND));
    CHECK(r.set_code(a, ctrl_k, panel) == ANVIL_ERROR_NOT_FOUND);
    CHECK((r.set_code(b, ctrl_k, panel) == ANVIL_OK && b->code == ctrl_k));
    AnvilInputBinding stranger{};
    CHECK((r.unbind(&stranger) == ANVIL_ERROR_INVALID_ARGUMENT && r.set_code(&stranger, 0, 0) == ANVIL_ERROR_INVALID_ARGUMENT));
    for (size_t i = 2; i < InputRouter::kMaxBindings; ++i) CHECK(r.bind(0, 0, handler, nullptr, 0, &a) == ANVIL_OK);
    CHECK(r.bind(0, 0, handler, nullptr, 0, &a) == ANVIL_ERROR_OUT_OF_MEMORY);
}

TEST_CASE("input: presses match exactly, held back by the state", "[overlay_tests]") {
    InputRouter r;
    int calls = 0;
    const AnvilInputHandler handler = [](void* c, const AnvilInputEvent*) { ++*static_cast<int*>(c); };
    AnvilInputBinding* ctrl_k = nullptr;
    AnvilInputBinding* right = nullptr;
    AnvilInputBinding* f5 = nullptr;
    CHECK(r.bind('K' | ANVIL_INPUT_CTRL, ANVIL_INPUT_CONSUME, handler, &calls, 0, &ctrl_k) == ANVIL_OK);
    CHECK(r.bind(VK_RBUTTON | ANVIL_INPUT_CTRL, 0, handler, &calls, 0, &right) == ANVIL_OK);
    CHECK(r.bind(VK_F5, ANVIL_INPUT_REPEAT, handler, &calls, 0, &f5) == ANVIL_OK);
    InputPress p;
    p.vk = 'K';
    p.ctrl = true;
    p.x = 10;
    p.y = 20;
    auto m = r.press(p, 0, 7);
    CHECK((m && m->binding == ctrl_k && m->consume && m->deliver));
    CHECK((m && m->event.size == sizeof(AnvilInputEvent) && m->event.code == ('K' | ANVIL_INPUT_CTRL)));
    CHECK((m && m->event.x == 10 && m->event.y == 20 && m->event.frame == 7 && m->event.flags == 0));
    AnvilInputHandler h = nullptr;
    void* c = nullptr;
    CHECK((m && r.handler_of(*m, h, c) && h == handler && c == &calls));
    // Exactly these modifiers.
    p.shift = true;
    CHECK(!r.press(p, 0, 7));
    p.shift = false;
    p.ctrl = false;
    CHECK(!r.press(p, 0, 7));
    p.ctrl = true;
    // A repeat it does not want is still consumed, and not delivered.
    p.repeat = true;
    m = r.press(p, 0, 7);
    CHECK((m && m->consume && !m->deliver));
    p.repeat = false;
    // Held back by a text field of the game, the panel, the overlay's keyboard, the shortcut editor.
    for (const uint32_t hold : {ANVIL_INPUT_GAME_TEXT, ANVIL_INPUT_OVERLAY_PANEL, ANVIL_INPUT_OVERLAY_KEYBOARD,
                                ANVIL_INPUT_GAME_SHORTCUT}) {
        CHECK(!r.press(p, hold, 7));
    }
    // Not by the mouse over the overlay, nor when anvil-game cannot say.
    CHECK(r.press(p, ANVIL_INPUT_OVERLAY_MOUSE | ANVIL_INPUT_GAME_UNKNOWN, 7).has_value());
    // A mouse button: held back by the overlay's mouse, not by a text field.
    InputPress click;
    click.vk = VK_RBUTTON;
    click.ctrl = true;
    m = r.press(click, ANVIL_INPUT_GAME_TEXT, 1);
    CHECK((m && m->binding == right && !m->consume && m->event.code == (VK_RBUTTON | ANVIL_INPUT_CTRL)));
    CHECK(!r.press(click, ANVIL_INPUT_OVERLAY_MOUSE, 1));
    // A repeat it wants.
    InputPress key;
    key.vk = VK_F5;
    key.repeat = true;
    m = r.press(key, 0, 1);
    CHECK((m && m->binding == f5 && m->deliver && m->event.flags == ANVIL_INPUT_EVENT_REPEAT));
    // A modifier alone matches nothing; after unbind a queued press is not delivered.
    key.vk = VK_CONTROL;
    CHECK(!r.press(key, 0, 1));
    m = r.press(p, 0, 7);
    CHECK((m && r.unbind(ctrl_k) == ANVIL_OK && !r.handler_of(*m, h, c)));
    CHECK(!r.press(p, 0, 7));
    CHECK(calls == 0);
}

TEST_CASE("input: held keys", "[overlay_tests]") {
    InputRouter r;
    r.key('W', true);
    CHECK(r.held('W', 0, false, false, false) == 1);
    CHECK(r.held('W', ANVIL_INPUT_GAME_TEXT, false, false, false) == 0);
    CHECK(r.held('W', ANVIL_INPUT_OVERLAY_MOUSE, false, false, false) == 1);
    CHECK(r.held('W' | ANVIL_INPUT_SHIFT, 0, false, false, false) == 0);
    CHECK(r.held('W' | ANVIL_INPUT_SHIFT, 0, true, false, false) == 1);
    r.key(VK_SHIFT, true);
    CHECK(r.held('W' | ANVIL_INPUT_SHIFT, 0, false, false, false) == 1);
    CHECK((r.held('A', 0, false, false, false) == 0 && r.held(0, 0, false, false, false) == 0));
    r.key(VK_RBUTTON, true);
    CHECK(r.held(VK_RBUTTON, ANVIL_INPUT_GAME_TEXT, false, false, false) == 1);
    CHECK(r.held(VK_RBUTTON, ANVIL_INPUT_OVERLAY_MOUSE, false, false, false) == 0);
    r.key('W', false);
    CHECK(r.held('W', 0, false, false, false) == 0);
    r.key('W', true);
    r.release_all();
    CHECK((r.held('W', 0, false, false, false) == 0 && !r.down(VK_SHIFT)));
}

TEST_CASE("input: raw input that lifts a button or a key reaches the game", "[overlay_tests]") {
    for (const int up : {RI_MOUSE_LEFT_BUTTON_UP, RI_MOUSE_RIGHT_BUTTON_UP, RI_MOUSE_MIDDLE_BUTTON_UP,
                         RI_MOUSE_BUTTON_4_UP, RI_MOUSE_BUTTON_5_UP}) {
        CHECK(raw_mouse_releases(static_cast<USHORT>(up)));
        CHECK(raw_mouse_releases(static_cast<USHORT>(up | RI_MOUSE_WHEEL)));  // with other flags in the packet
    }
    // A press and a release of another button in one packet: the release goes on.
    CHECK(raw_mouse_releases(RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_UP));
    CHECK(!raw_mouse_releases(0));  // a move
    CHECK((!raw_mouse_releases(RI_MOUSE_LEFT_BUTTON_DOWN) && !raw_mouse_releases(RI_MOUSE_RIGHT_BUTTON_DOWN)));
    CHECK(!raw_mouse_releases(RI_MOUSE_MIDDLE_BUTTON_DOWN | RI_MOUSE_BUTTON_4_DOWN | RI_MOUSE_BUTTON_5_DOWN));
    CHECK((!raw_mouse_releases(RI_MOUSE_WHEEL) && !raw_mouse_releases(RI_MOUSE_HWHEEL)));
    CHECK((raw_key_releases(RI_KEY_BREAK) && raw_key_releases(RI_KEY_BREAK | RI_KEY_E0)));
    CHECK((!raw_key_releases(RI_KEY_MAKE) && !raw_key_releases(RI_KEY_E0) && !raw_key_releases(RI_KEY_E1)));
}

TEST_CASE("input: a raw packet that lifts a button reaches the game without its movement and wheel (#822)", "[overlay_tests]") {
    RAWMOUSE mouse{};
    const auto keep = [&] { keep_raw_releases(mouse.usFlags, mouse.usButtonFlags, mouse.usButtonData, mouse.lLastX, mouse.lLastY); };
    mouse.usButtonFlags = RI_MOUSE_LEFT_BUTTON_UP | RI_MOUSE_RIGHT_BUTTON_DOWN | RI_MOUSE_WHEEL;
    mouse.usButtonData = WHEEL_DELTA;
    mouse.lLastX = 12;
    mouse.lLastY = -7;
    keep();
    CHECK((mouse.usButtonFlags == RI_MOUSE_LEFT_BUTTON_UP && mouse.usButtonData == 0));
    CHECK((mouse.lLastX == 0 && mouse.lLastY == 0));
    // An absolute position (a tablet, a remote desktop) is where the pointer is.
    mouse.usFlags = MOUSE_MOVE_ABSOLUTE;
    mouse.lLastX = 30000;
    mouse.lLastY = 20000;
    keep();
    CHECK((mouse.usButtonFlags == RI_MOUSE_LEFT_BUTTON_UP && mouse.lLastX == 30000 && mouse.lLastY == 20000));
}

TEST_CASE("control client: the core's service through the overlay's client", "[overlay_tests]") {
    const fs::path dir = fs::temp_directory_path() / ("anvil-overlay-client-" + std::to_string(GetCurrentProcessId()));
    std::error_code ignored;
    fs::remove_all(dir, ignored);
    fs::create_directories(dir / "anvil");
    // The plugin set of a start: the overlay with one setting (its load is
    // not what this test is about), and two skipped plugins.
    TestStart start;
    anvil::ResolvedPlugin& overlay = start.add(
        plugin_toml("anvil-overlay", "description = \"Draws the panel.\"\nauthors = [\"A\", \"B\"]\n", "1.0.0", "early"));
    auto schema = anvil::parse_settings_text(
        "[setting.mode]\ntype = \"enum\"\nvalues = [{ name = \"off\", label = \"Off\" }, { name = \"on\" }]\n"
        "default = \"on\"\nlabel = \"Mode\"\nrestart = false\n");
    CHECK(schema.file.has_value());
    overlay.settings = std::move(*schema.file);
    overlay.data_dir = dir / "anvil" / "data" / "anvil-overlay";
    start.skip(anvil::skipped_for("tongs", "safe mode", dir / "tongs"));
    start.skip(anvil::skipped_for("bellows", anvil::i18n::Message("requires_missing", {"tongs", "*"}), dir / "bellows"));
    anvil::ControlSources sources;
    sources.anvil_dir = dir / "anvil";
    sources.anvil_version = "1.1.0";
    sources.language = "de";
    sources.plugins = &start.make();
    sources.overlay = test_overlay();
    sources.translations["anvil-overlay"].text["Draws the panel."] = "Zeichnet das Panel.";
    anvil::Control control(sources);
    control.loading_done();
    ControlClient client(control.service(), test_overlay());
    CHECK((static_cast<bool>(client) && client.status().plugins == 3));
    // The plugins' texts come in the overlay's language (§15), which
    // apply_language sets to the core's while the `language` setting is on
    // Automatic: German here.
    anvil::i18n::set_language(anvil::i18n::Language::German);
    {
        // A local plugin's description, in the player's language, and its authors reach the Plugins
        // page (design §15); a skipped plugin whose plugin.toml is not known has neither.
        const auto told = client.plugins();
        CHECK((told.size() == 3 && told[0].description == "Zeichnet das Panel." && told[0].authors == "A, B"));
        CHECK((told[1].description.empty() && told[1].authors.empty()));
        const AnvilControlStatus no_status{};
        const OverlayPlugins page = build_overlay_plugins(client, no_status, told, client.mod_plugins(), {});
        size_t at = page.model.plugins.size();
        for (size_t i = 0; i < page.model.plugins.size(); ++i) {
            if (page.model.plugins[i].id == "anvil-overlay") at = i;
        }
        CHECK((at < page.model.plugins.size() && page.model.plugins[at].description == "Zeichnet das Panel." &&
              page.sources[at].authors == "A, B"));
        // A core from before the two fields: the page says what it said, the id alone.
        static const AnvilControlService* newer = nullptr;
        newer = control.service();
        AnvilControlService older = *control.service();
        older.plugin = [](uint32_t index, AnvilControlPlugin* out) -> int {
            out->size = offsetof(AnvilControlPlugin, description);  // as that core's header declares the struct
            return newer->plugin(index, out);
        };
        const ControlClient old_client(&older, test_overlay());
        const auto untold = old_client.plugins();
        CHECK((untold.size() == 3 && untold[0].id == "anvil-overlay" && untold[0].repository.empty() &&
              untold[0].description.empty() && untold[0].authors.empty()));
    }
    anvil::i18n::set_language(anvil::i18n::Language::English);
    CHECK((client.language() == anvil::i18n::Language::German && ControlClient().language() == anvil::i18n::Language::English));
    const auto rows = client.plugins();
    CHECK((rows.size() == 3 && rows[0].id == "anvil-overlay" && rows[0].early && rows[0].settings == 1));
    CHECK((rows[1].id == "tongs" && rows[1].state == "skipped" && rows[1].reason == "safe mode"));
    // The reason by code reaches the overlay, which words it in the player's language (#158).
    CHECK((rows[2].reason == "requires plugin 'tongs' (*), which is not loaded" && rows[2].why.code == "requires_missing"));
    CHECK((rows[2].reason_text() == rows[2].reason && rows[1].reason_text() == "safe mode"));
    anvil::i18n::set_language(anvil::i18n::Language::German);
    CHECK(rows[2].reason_text() == "benötigt das Plugin 'tongs' (*), das nicht geladen ist");
    anvil::i18n::set_language(anvil::i18n::Language::English);
    CHECK(client.setting_count("anvil-overlay") == 1);
    const auto options = client.setting_options("anvil-overlay", 0);
    CHECK((options.size() == 2 && options[0].first == "off" && options[0].second == "Off" && options[1].second == "on"));
    CHECK(client.setting_value("anvil-overlay", 0, ANVIL_CONTROL_VALUE_CURRENT) == "on");
    CHECK(client.set_text("anvil-overlay", 0, "off").empty());
    CHECK(client.setting_value("anvil-overlay", 0, ANVIL_CONTROL_VALUE_CURRENT) == "off");
    CHECK(!client.set_text("anvil-overlay", 0, "sideways").empty());
    CHECK(client.reset("anvil-overlay", 0).empty());
    // A player's file that does not parse is kept as it is (anvil#514): the
    // change applies, and the overlay says that it was not saved (anvil#545).
    const fs::path player_file = dir / "anvil" / "data" / "anvil-overlay" / "settings.toml";
    fs::create_directories(player_file.parent_path());
    std::ofstream(player_file, std::ios::binary) << "mode = \n";
    const std::string not_saved = client.set_text("anvil-overlay", 0, "off");
    CHECK((not_saved.starts_with("The settings were not saved: ") &&
          not_saved.find("not rewritten") != std::string::npos));
    CHECK(client.setting_value("anvil-overlay", 0, ANVIL_CONTROL_VALUE_CURRENT) == "off");
    fs::remove(player_file, ignored);
    CHECK(client.reset("anvil-overlay", 0).empty());
    CHECK((client.disable_next_start("tongs").empty() && client.plugins()[1].disabled_next));
    CHECK(!client.disable_next_start("missing").empty());
    CHECK(!client.previous_crash().has_value());
    CHECK(client.log_tail(10).empty());
    CHECK((split_list("a, b,,c ") == std::vector<std::string>({"a", "b", "c"}) && split_list("").empty()));
    CHECK((!ControlClient().status().loading_done && ControlClient().plugins().empty()));
    CHECK((client.mod_plugins().empty() && ControlClient().mod_plugins().empty()));
    fs::remove_all(dir, ignored);
}

TEST_CASE("control client: a CJK name in a warning or a plugin row merges the fonts of Windows", "[overlay_tests]") {
    // Mei's mod name in the start's warnings drew "?" until a panel or a plugin
    // translation held CJK (Anvil 1.29's final run): any text from anvil.control counts.
    static const char* warning = nullptr;
    static const char* name = nullptr;
    // A core before 1.20 (no plugin texts, no modules): only the two calls below are reached.
    AnvilControlService service{};
    service.size = offsetof(AnvilControlService, plugin_text);
    service.warning = [](uint32_t index, AnvilControlSink sink, void* context) -> int {
        if (index != 0 || warning == nullptr) return 0;
        sink(context, warning, std::strlen(warning));
        return 1;
    };
    service.plugin = [](uint32_t index, AnvilControlPlugin* out) -> int {
        if (index != 0 || name == nullptr) return 0;
        out->id = "mei";
        out->name = name;
        return 1;
    };
    const ControlClient client(&service, nullptr);
    ControlClient::forget_cjk_text();
    warning = "mod 'Mei - Chinese, Japanese & Korean Text Support': 1 plugin waits for approval";
    name = "Mei";
    CHECK((client.warnings().size() == 1 && client.plugins().size() == 1 && !ControlClient::cjk_text()));
    warning = "mod 'Mei \xE9\x8A\x98 - Chinese, Japanese & Korean Text Support': 1 plugin waits for approval";
    CHECK((client.warnings().size() == 1 && ControlClient::cjk_text()));
    ControlClient::forget_cjk_text();
    warning = nullptr;
    name = "\xE9\x8A\x98";
    CHECK((client.warnings().empty() && client.plugins().size() == 1 && ControlClient::cjk_text()));
    ControlClient::forget_cjk_text();
}

TEST_CASE("control client: plugins from mods, approved and revoked", "[overlay_tests]") {
    const fs::path dir =
        fs::temp_directory_path() / ("anvil-overlay-client-mods-" + std::to_string(GetCurrentProcessId()));
    std::error_code ignored;
    fs::remove_all(dir, ignored);
    const fs::path anvil = dir / "eu4" / "anvil";
    const fs::path user = dir / "user";
    const auto write = [](const fs::path& file, const std::string& text) {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << text;
    };
    write(user / "mod" / "m" / "anvil" / "probe" / "plugin.toml",
          plugin_toml("probe", "authors = [\"A\"]\nrepository = \"https://example.org/p\"\n"));
    write(user / "mod" / "m" / "anvil" / "probe" / "probe.dll", "MZ");
    write(user / "mod" / "m.mod", "name=\"M\"\npath=\"mod/m\"\n");
    write(user / "dlc_load.json", "{\"enabled_mods\":[\"mod/m.mod\"]}");
    const anvil::ModDiscovery mods = anvil::discover_mod_plugins(anvil, user, {});
    anvil::ControlSources sources;
    sources.anvil_dir = anvil;
    sources.mods = &mods;
    sources.overlay = test_overlay();
    anvil::Control control(sources);
    control.loading_done();
    ControlClient client(control.service(), test_overlay());
    auto rows = client.mod_plugins();
    CHECK((rows.size() == 1 && rows[0].id == "probe" && rows[0].mod == "M" && rows[0].state == "pending"));
    CHECK((rows[0].authors == "A" && rows[0].repository == "https://example.org/p" && rows[0].hash.size() == 64));
    CHECK((rows[0].waiting() && rows[0].can_approve && !rows[0].can_revoke));
    CHECK(client.approve_mod_plugin(rows[0]).empty());
    rows = client.mod_plugins();
    CHECK((rows[0].approved_next && !rows[0].waiting() && rows[0].can_revoke));
    CHECK(client.revoke_mod_plugin(rows[0]).empty());
    rows = client.mod_plugins();
    CHECK((!rows[0].approved_next && rows[0].waiting()));
    ModRow changed = rows[0];
    changed.hash = std::string(64, '0');
    CHECK(client.approve_mod_plugin(changed) == "the plugin's hash is not the one shown");
    CHECK(!client.revoke_mod_plugin(rows[0]).empty());
    fs::remove_all(dir, ignored);
}

TEST_CASE("plugins model: a held plugin the copy of the list in hand does not mark keeps its hold's facts (ADR 0016 A2)", "[overlay_tests]") {
    const fs::path dir = fs::temp_directory_path() / ("anvil-overlay-model-held-" + std::to_string(GetCurrentProcessId()));
    std::error_code ignored;
    fs::remove_all(dir, ignored);
    const fs::path anvil = dir / "eu4" / "anvil";
    const fs::path user = dir / "user";
    const auto write = [](const fs::path& file, const std::string& text) {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << text;
    };
    write(anvil / "plugins" / "probe" / "plugin.toml", plugin_toml("probe"));
    write(anvil / "plugins" / "probe" / "probe.dll", "MZ");
    // A hold a copy of the list wrote earlier; the overlay has no copy of the list here.
    const std::string hash = anvil::hash_plugin_folder(anvil / "plugins" / "probe").sha256;
    write(anvil / "trust.toml",
          "[[held]]\nid = \"probe\"\nhash = \"" + hash + "\"\nsince = 2026-12-04T06:00:00Z\nwhy = \"blocked\"\n");
    const anvil::PluginInventory inventory = anvil::take_inventory(anvil, user, anvil::GameImage{});
    const anvil::ModDiscovery mods = anvil::discover_mod_plugins(anvil, user, inventory.local_ids());
    TestStart start;
    start.skip(anvil::skipped_for("probe", anvil::i18n::Message("held", {"2026-12-04"}), anvil / "plugins" / "probe"));
    anvil::ControlSources sources;
    sources.anvil_dir = anvil;
    sources.plugins = &start.make();
    sources.mods = &mods;
    sources.inventory = &inventory;
    sources.overlay = test_overlay();
    anvil::Control control(sources);
    control.loading_done();
    ControlClient client(control.service(), test_overlay());
    const std::optional<NextStartRow> next = client.next_start("probe");
    CHECK((next && next->why == "held" && next->hold_why == "blocked" && next->hold_since.rfind("2026-12-04", 0) == 0 &&
          next->hold_overruled.empty()));
    const AnvilControlStatus status{};
    const OverlayPlugins m = build_overlay_plugins(client, status, client.plugins(), client.mod_plugins(), {});
    CHECK(m.model.plugins.size() == 1);
    if (m.model.plugins.size() != 1) return;
    const anvil::ui::PluginSnap& p = m.model.plugins[0];
    CHECK((p.next.why == anvil::ui::LoadState::Why::Held && p.hold && p.hold->why == "blocked" && p.hold->holds()));
    // The entry's card says what the hold says: known to be harmful, since the hold's date.
    const anvil::ui::OriginFacts* warned = anvil::ui::warned_origin(p);
    CHECK((warned != nullptr && warned->blocked && warned->blocked->date == "2026-12-04"));
    fs::remove_all(dir, ignored);
}

TEST_CASE("plugins model: a plugin from a mod when the core gives no next start's plan", "[overlay_tests]") {
    const fs::path dir =
        fs::temp_directory_path() / ("anvil-overlay-model-no-plan-" + std::to_string(GetCurrentProcessId()));
    std::error_code ignored;
    fs::remove_all(dir, ignored);
    const fs::path anvil = dir / "eu4" / "anvil";
    const fs::path user = dir / "user";
    const auto write = [](const fs::path& file, const std::string& text) {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << text;
    };
    write(user / "mod" / "m" / "anvil" / "probe" / "plugin.toml", plugin_toml("probe"));
    write(user / "mod" / "m" / "anvil" / "probe" / "probe.dll", "MZ");
    write(user / "mod" / "m.mod", "name=\"M\"\npath=\"mod/m\"\n");
    write(user / "dlc_load.json", "{\"enabled_mods\":[\"mod/m.mod\"]}");
    const anvil::ModDiscovery mods = anvil::discover_mod_plugins(anvil, user, {});
    anvil::ControlSources sources;
    sources.anvil_dir = anvil;
    sources.mods = &mods;
    sources.overlay = test_overlay();
    anvil::Control control(sources);  // no inventory: the core has no plan of the next start
    control.loading_done();
    const AnvilControlStatus status{};
    const auto model_of = [&](const ControlClient& client) {
        return build_overlay_plugins(client, status, client.plugins(), client.mod_plugins(), {});
    };
    // A core with the call but no plan (Anvil off, or no inventory): not "it cannot load".
    ControlClient client(control.service(), test_overlay());
    CHECK((client.has_next_start() && !client.mod_plugin_next_start(0)));
    OverlayPlugins m = model_of(client);
    CHECK((m.model.plugins.size() == 1 && m.model.plugins[0].next.why == anvil::ui::LoadState::Why::WaitsForApproval));
    CHECK(anvil::ui::to_approve(m.model) == 1);

    // An older core without the call: approved in this game, it loads from the next start and waits no more.
    AnvilControlService older = *control.service();
    older.size = static_cast<uint32_t>(offsetof(AnvilControlService, next_start));
    ControlClient old_client(&older, test_overlay());
    CHECK(!old_client.has_next_start());
    // Nor the generation: such a client reads everything each time.
    const std::optional<uint64_t> before = client.generation();
    CHECK((before.has_value() && !old_client.generation().has_value()));
    CHECK(old_client.approve_mod_plugin(old_client.mod_plugins()[0]).empty());
    CHECK((client.generation().has_value() && client.generation() != before));  // the approval moved it
    m = model_of(old_client);
    CHECK((m.model.plugins.size() == 1 && m.model.plugins[0].approved && m.model.plugins[0].next.loads));
    CHECK((!anvil::ui::waits_for_approval(m.model.plugins[0]) && anvil::ui::to_approve(m.model) == 0));
    fs::remove_all(dir, ignored);
}

