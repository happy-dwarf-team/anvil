// The stand-in of the game world that anvil-game.world reads.
#pragma once

#include "anvil_game/fakes.hpp"

namespace anvil_game_tests {

struct FakeWorld {
    static constexpr uint32_t kDefinitions = 0x2358080;
    static constexpr uint32_t kModifierValue = 0x8E6BD0;
    static constexpr size_t kProvinceSize = 0x2E10;
    static constexpr int kProvinces = 4;  // the dummy entry 0 included

    std::vector<uint8_t> provinces = std::vector<uint8_t>(kProvinceSize * kProvinces);
    uintptr_t pointers[kProvinces] = {};
    alignas(8) uint8_t map[kProvinces][0x240] = {};
    uint64_t cores[2] = {game_tag("RUS", 0), game_tag("TUR", 1)};
    uint64_t state = 0;  // a country state: only its address is read
    int32_t owned[2] = {1, 3};
    alignas(8) uint8_t rus[0x3000] = {};
    alignas(8) uint8_t tur[0x3000] = {};
    alignas(8) uint8_t observer[0x3000] = {};
    alignas(8) uint8_t definitions[3][0x60] = {};
    uintptr_t countries[3] = {};
    alignas(8) uint8_t db[0x800] = {};
    std::vector<uint64_t> bucket_tags[64];
    std::string long_name = "S\xE3o Tom\xE9 and a name long enough for the heap";
    std::string tax_key = "local_tax_modifier";
    std::string long_key = "a_modifier_key_too_long_to_be_kept_in_place";
    std::string tur_name = "Devlet-i \xC2liyye-i Osm\xE2niyye";  // Windows-1252, long enough for the heap
    alignas(8) uint8_t war_a[0x218] = {};
    alignas(8) uint8_t war_b[0x218] = {};
    uintptr_t wars[2] = {};
    uint64_t attackers[2] = {game_tag("RUS", 0), game_tag("O00", 2, 7)};
    uint64_t defenders[1] = {game_tag("TUR", 1)};

    // RUS's units: an army with a leader drilling in Moskva, three regiments
    // (1000, 1000 and 500 men), and an idle navy at sea without a leader: as in
    // the game, it points at a placeholder leader with id 0 named "No Leader". The
    // selection: a province, the navy and the army.
    static constexpr uint32_t kArmyKind = 0x1761F40;   // xor eax,eax; ret
    static constexpr uint32_t kNavyKind = 0x1761F48;   // mov eax,1; ret
    static constexpr uint32_t kDrillType = 0x1761F50;  // mov eax,15; ret
    static constexpr uint32_t kPlaceKind = 0x1761F58;  // mov eax,2; ret: a province
    static constexpr uint32_t kComputed = 0x1761F60;   // mov eax,[rcx+8]; ret: not a constant
    static constexpr uint64_t kArmyId = 0x000003E900000036;
    static constexpr uint64_t kNavyId = 0x000003EA00000036;
    static constexpr uint64_t kLeaderId = 0x0000004D00000031;
    alignas(8) uint8_t army[0x260] = {};
    alignas(8) uint8_t navy[0x260] = {};
    alignas(8) uint8_t leader[0xA8] = {};
    alignas(8) uint8_t no_leader[0xA8] = {};
    alignas(8) uint8_t regiments[3][0x90] = {};
    uintptr_t army_subunits[3] = {};
    alignas(8) uint8_t drill[0x10] = {};
    alignas(8) uint8_t idle[0x10] = {};
    uintptr_t army_vtable[2] = {}, navy_vtable[2] = {}, place_vtable[2] = {};
    uintptr_t drill_vtable[11] = {}, idle_vtable[11] = {};
    alignas(8) uint8_t unit_nodes[2][0x20] = {};
    alignas(8) uint8_t map_input[0x168] = {};
    alignas(8) uint8_t selected_nodes[3][0x20] = {};
    alignas(8) uint8_t place[0x10] = {};

    static void set_short_string(uint8_t* at, const char* text) {
        const uint64_t size = std::strlen(text);
        std::memcpy(at, text, size);
        set(at, 0x10, size);
        set(at, 0x18, uint64_t{15});
    }
    void install_units(uint8_t* session, FakeEu4& image) {
        image.put(kArmyKind, {0x33, 0xC0, 0xC3});
        image.put(kNavyKind, {0xB8, 0x01, 0x00, 0x00, 0x00, 0xC3});
        image.put(kDrillType, {0xB8, 0x0F, 0x00, 0x00, 0x00, 0xC3});
        image.put(kPlaceKind, {0xB8, 0x02, 0x00, 0x00, 0x00, 0xC3});
        image.put(kComputed, {0x8B, 0x41, 0x08, 0xC3});
        army_vtable[1] = image.address(kArmyKind);
        navy_vtable[1] = image.address(kNavyKind);
        place_vtable[1] = image.address(kPlaceKind);
        drill_vtable[10] = image.address(kDrillType);
        idle_vtable[10] = image.address(kArmyKind);  // returns 0: no mission
        set(drill, 0, reinterpret_cast<uintptr_t>(drill_vtable));
        set(idle, 0, reinterpret_cast<uintptr_t>(idle_vtable));
        set(place, 0, reinterpret_cast<uintptr_t>(place_vtable));

        set(army, 0, reinterpret_cast<uintptr_t>(army_vtable));
        set(army, 0x20, kArmyId);
        set(army, 0xD0, game_tag("RUS", 0));
        set(army, 0xD8, reinterpret_cast<uintptr_t>(leader));
        set(army, 0xE8, reinterpret_cast<uintptr_t>(province(1)));
        set(army, 0x1F8, reinterpret_cast<uintptr_t>(drill));
        set_short_string(army + 0x148, "1st Army");
        const int32_t strengths[3] = {1000, 1000, 500};
        for (int i = 0; i < 3; ++i) {
            set(regiments[i], 0x28, strengths[i]);
            army_subunits[i] = reinterpret_cast<uintptr_t>(regiments[i]);
        }
        set(army, 0x30, reinterpret_cast<uintptr_t>(army_subunits));
        set(army, 0x38, reinterpret_cast<uintptr_t>(army_subunits + 3));
        set(leader, 0x10, kLeaderId);
        set_short_string(leader + 0x20, "Sheremetev");

        set(navy, 0, reinterpret_cast<uintptr_t>(navy_vtable));
        set(navy, 0x20, kNavyId);
        set(navy, 0xD0, game_tag("RUS", 0));
        set(navy, 0xD8, reinterpret_cast<uintptr_t>(no_leader));
        set(no_leader, 0x10, uint64_t{0x31});
        set_short_string(no_leader + 0x20, "No Leader");
        set(navy, 0xE8, reinterpret_cast<uintptr_t>(province(3)));
        set(navy, 0x1F8, reinterpret_cast<uintptr_t>(idle));
        set_short_string(navy + 0x148, "1st Fleet");

        set(unit_nodes[0], 0, reinterpret_cast<uintptr_t>(army));
        set(unit_nodes[0], 0x10, reinterpret_cast<uintptr_t>(unit_nodes[1]));
        set(unit_nodes[1], 0, reinterpret_cast<uintptr_t>(navy));
        set(rus, 0xD18, reinterpret_cast<uintptr_t>(unit_nodes[0]));
        set(rus, 0xD18 + 0x10, int32_t{2});

        uint8_t* selected[3] = {place, navy, army};
        for (int i = 0; i < 3; ++i) {
            set(selected_nodes[i], 0, reinterpret_cast<uintptr_t>(selected[i]));
            if (i < 2) set(selected_nodes[i], 0x10, reinterpret_cast<uintptr_t>(selected_nodes[i + 1]));
        }
        set(map_input, 0x28, reinterpret_cast<uintptr_t>(selected_nodes[0]));
        set(map_input, 0x38, int32_t{3});
        set(session, 0x1B80, reinterpret_cast<uintptr_t>(map_input));
    }

    // Rulers, heirs and consorts (1.37.5 on Steam): RUS has a ruler (a leader
    // too, with a flag), the game's placeholder heir and a consort; TUR a
    // regency council whose heir's dynasty the game shows, and no consort.
    static constexpr uint32_t kNullMonarch = 0x233FFA0;
    static constexpr uint32_t kNullHeir = 0x233FFA8;
    static constexpr uint32_t kNullConsort = 0x233FFB0;
    static constexpr uint32_t kFlagNames = 0x2357D80;
    static constexpr uint32_t kNotQueenRegent = 0x1761F68;  // xor al,al; ret
    static constexpr uint32_t kQueenRegent = 0x1761F70;     // mov al,1; ret
    static constexpr uint64_t kRulerId = 0x0000123400000030;
    alignas(8) uint8_t ruler[0x150] = {};
    alignas(8) uint8_t consort[0x150] = {};
    alignas(8) uint8_t null_heir[0x150] = {};
    alignas(8) uint8_t regent[0x150] = {};
    alignas(8) uint8_t tur_heir[0x150] = {};
    alignas(8) uint8_t romanov[0x30] = {};
    alignas(8) uint8_t osman[0x30] = {};
    alignas(8) uint8_t regency[0x20] = {};
    uintptr_t monarch_vtable[16] = {};
    alignas(8) uint8_t flag_names[4][0x20] = {};
    std::string flag_texts[4] = {"rus_reformed", "moskva_burnt", "great_northern_war", "met_the_tsar"};
    int16_t rus_flags[2] = {0, 2};
    int32_t rus_flag_dates[2] = {};
    int16_t moskva_flags[1] = {1};
    int16_t moskva_permanent[2] = {1, 3};
    int32_t moskva_dates[1] = {}, moskva_permanent_dates[2] = {};
    int16_t ruler_flags[1] = {3};
    int32_t ruler_flag_dates[1] = {};
    int16_t global[1] = {2};
    int32_t global_dates[1] = {};
    // RUS's variables: a list of two nodes behind a sentinel; Moskva has none.
    alignas(8) uint8_t variable_head[0x40] = {};
    alignas(8) uint8_t variable_nodes[2][0x40] = {};
    alignas(8) uint8_t moskva_head[0x40] = {};
    std::string long_variable = "a_variable_name_long_enough_for_the_heap";

    // Hours since 1 January -5000, the game's dates.
    static int32_t hours_of(int year, int month, int day) {
        static constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        int64_t days = int64_t{year} * 365 + day - 1;
        for (int m = 0; m < month - 1; ++m) days += kDays[m];
        return static_cast<int32_t>(43'800'000 + days * 24);
    }
    static void set_flags(uint8_t* flags, int16_t* ids, int32_t* dates, size_t n) {
        set(flags, 0x10, reinterpret_cast<uintptr_t>(ids));
        set(flags, 0x18, reinterpret_cast<uintptr_t>(ids + n));
        set(flags, 0x28, reinterpret_cast<uintptr_t>(dates));
        set(flags, 0x30, reinterpret_cast<uintptr_t>(dates + n));
    }
    void install_rulers(uint8_t* root, FakeEu4& image) {
        image.put(kNotQueenRegent, {0x32, 0xC0, 0xC3});
        image.put(kQueenRegent, {0xB0, 0x01, 0xC3});
        monarch_vtable[0x60 / 8] = image.address(kNotQueenRegent);
        for (uint8_t* m : {ruler, consort, null_heir, regent, tur_heir}) set(m, 0, reinterpret_cast<uintptr_t>(monarch_vtable));
        set_key(romanov + 8, "Romanov");
        set_key(osman + 8, "Osmanoglu");

        set(ruler, 0x10, kRulerId);
        set_short_string(ruler + 0x28, "Pyotr I");
        const int32_t skills[3] = {6, 4, 5};
        std::memcpy(ruler + 0x48, skills, sizeof skills);
        set(ruler, 0x68, reinterpret_cast<uintptr_t>(romanov));
        set(ruler, 0x70, hours_of(1672, 6, 9));
        set(ruler, 0x98, kLeaderId);
        set(consort, 0x10, uint64_t{0x0000123500000030});
        set_short_string(consort + 0x28, "Catherine");
        set(consort, 0x68, reinterpret_cast<uintptr_t>(romanov));
        consort[0x74] = 1;
        set(consort, 0x98, uint64_t{0x31});  // the type of a leader's id, without one
        set_short_string(null_heir + 0x28, "No Heir");
        set(rus, 0x1280, reinterpret_cast<uintptr_t>(ruler));
        set(rus, 0x1298, reinterpret_cast<uintptr_t>(null_heir));
        set(rus, 0x12B0, reinterpret_cast<uintptr_t>(consort));
        image.put_pointer(kNullHeir, reinterpret_cast<uintptr_t>(null_heir));
        image.put_pointer(kNullMonarch, 0);  // not made yet
        image.put_pointer(kNullConsort, 0);

        set_short_string(regent + 0x28, "Regency Council");
        set(regent, 0x68, reinterpret_cast<uintptr_t>(romanov));
        set(regent, 0x78, reinterpret_cast<uintptr_t>(regency));
        set_short_string(tur_heir + 0x28, "Mehmed");
        set(tur_heir, 0x68, reinterpret_cast<uintptr_t>(osman));
        set(tur_heir, 0x148, int32_t{75000});
        set(tur, 0x1280, reinterpret_cast<uintptr_t>(regent));
        set(tur, 0x1298, reinterpret_cast<uintptr_t>(tur_heir));

        // Flags: four names; RUS has 0 and 2, Moskva 1 and permanently 1 and 3,
        // the ruler 3, the world 2.
        for (int i = 0; i < 4; ++i) set_key(flag_names[i], flag_texts[i]);
        image.commit(kFlagNames & ~0xFFFu, PAGE_READWRITE);
        image.put_pointer(kFlagNames, reinterpret_cast<uintptr_t>(flag_names));
        image.put_pointer(kFlagNames + 8, reinterpret_cast<uintptr_t>(flag_names + 4));
        rus_flag_dates[0] = hours_of(1700, 1, 1);
        rus_flag_dates[1] = hours_of(1700, 8, 19);
        set_flags(rus + 0x270, rus_flags, rus_flag_dates, 2);
        moskva_dates[0] = hours_of(1701, 2, 3);
        moskva_permanent_dates[0] = hours_of(1650, 1, 1);
        moskva_permanent_dates[1] = hours_of(1651, 1, 1);
        set_flags(province(1) + 0x1B8, moskva_flags, moskva_dates, 1);
        set_flags(province(1) + 0x1F8, moskva_permanent, moskva_permanent_dates, 2);
        ruler_flag_dates[0] = hours_of(1697, 3, 9);
        set_flags(ruler + 0xA0, ruler_flags, ruler_flag_dates, 1);
        global_dates[0] = hours_of(1700, 8, 19);
        set_flags(root + 0xB38, global, global_dates, 1);

        // RUS: treasury_plan = 2.5, then the long name = -1.
        set(variable_head, 0, reinterpret_cast<uintptr_t>(variable_nodes[0]));
        set(variable_nodes[0], 0, reinterpret_cast<uintptr_t>(variable_nodes[1]));
        set(variable_nodes[1], 0, reinterpret_cast<uintptr_t>(variable_head));
        set_key(variable_nodes[0] + 0x10, "treasury_plan");
        set(variable_nodes[0], 0x30, int32_t{2500});
        set_key(variable_nodes[1] + 0x10, long_variable);
        set(variable_nodes[1], 0x30, int32_t{-1000});
        set(rus, 0x330 + 0x18, reinterpret_cast<uintptr_t>(variable_head));
        set(rus, 0x330 + 0x20, uint64_t{2});
        set(moskva_head, 0, reinterpret_cast<uintptr_t>(moskva_head));
        set(province(1), 0x238 + 0x18, reinterpret_cast<uintptr_t>(moskva_head));
    }

    // Timed modifiers (1.21.0): RUS has a hidden one with both dates and a ruler
    // modifier without dates, in that order; Moskva the hidden one too. The
    // province view shows Moskva in a shown window.
    static constexpr int32_t kUnsetHours = 43'808'760;
    static constexpr uint32_t kNever = 0x1FD149C;  // the global date of a modifier given for good
    static constexpr int32_t kNeverHours = 43'791'240;  // -1.1.1, as the save writes it
    std::string timed_texts[2] = {"obstacle_shipbuilding_industry", "tsars_reforms"};
    alignas(8) uint8_t static_modifiers[2][0x180] = {};
    alignas(8) uint8_t timed[3][0x50] = {};
    alignas(8) uint8_t timed_nodes[3][0x20] = {};
    uintptr_t moskva_timed[1] = {};
    // Province triggered modifiers (1.25.0): Moskva has two, in one of the game's arrays.
    std::string triggered_texts[2] = {"pr_mughal_tomb", "center_of_trade_modifier"};
    alignas(8) uint8_t triggered_modifiers[2][0x2E0] = {};
    uintptr_t moskva_triggered[2] = {};
    // Religion, culture and trade goods (1.26.0): Moskva and Russia orthodox
    // and russian, Moskva's goods grain; province 2 has none of them.
    alignas(8) uint8_t orthodox[0x100] = {};
    alignas(8) uint8_t russian[0x100] = {};
    alignas(8) uint8_t grain[0x80] = {};
    // Their groups (1.26.0): christian and east_slavic.
    alignas(8) uint8_t christian[0x80] = {};
    alignas(8) uint8_t east_slavic[0x80] = {};
    // Moskva's places (1.26.0): its area, region, superregion and continent.
    alignas(8) uint8_t moskva_area[0xA0] = {};
    alignas(8) uint8_t russia_region[0x108] = {};
    alignas(8) uint8_t europe_superregion[0xA0] = {};
    alignas(8) uint8_t europe[0x98] = {};
    // Moskva's trade node (1.26.0): novgorod.
    alignas(8) uint8_t novgorod_node[0x140] = {};
    alignas(8) uint8_t novgorod_definition[0xE8] = {};
    alignas(8) uint8_t selection_object[0x20] = {};
    alignas(8) uint8_t province_view[0x1000] = {};
    alignas(8) uint8_t view_window[0x200] = {};

    void install_timed(uint8_t* session, FakeEu4& image) {
        image.commit(kNever & ~0xFFFu, PAGE_READWRITE);
        std::memcpy(image.base + kNever, &kNeverHours, sizeof kNeverHours);
        // Two static modifiers for three timed ones: the third gets the first's below.
        for (int i = 0; i < 2; ++i) {
            set_key(static_modifiers[i] + 0x158, timed_texts[i]);
            set(timed[i], 0x30, reinterpret_cast<uintptr_t>(static_modifiers[i]));
        }
        for (int i = 0; i < 3; ++i) set(timed_nodes[i], 0, reinterpret_cast<uintptr_t>(timed[i]));
        set(timed[0], 0x40, hours_of(1715, 1, 1));
        set(timed[0], 0x44, hours_of(1725, 1, 1));
        timed[0][0x4B] = 1;
        set(timed[1], 0x40, kUnsetHours);
        set(timed[1], 0x44, kUnsetHours);
        timed[1][0x48] = 1;
        // A third, given for good: the same key as the first, ended at the date for never.
        set(timed[2], 0x30, reinterpret_cast<uintptr_t>(static_modifiers[0]));
        set(timed[2], 0x40, hours_of(1719, 3, 17));
        set(timed[2], 0x44, kNeverHours);
        set(timed_nodes[0], 0x10, reinterpret_cast<uintptr_t>(timed_nodes[1]));
        set(timed_nodes[1], 0x10, reinterpret_cast<uintptr_t>(timed_nodes[2]));
        set(rus, 0x1F0, reinterpret_cast<uintptr_t>(timed_nodes[0]));
        moskva_timed[0] = reinterpret_cast<uintptr_t>(timed[0]);
        set(province(1), 0x2F0, reinterpret_cast<uintptr_t>(moskva_timed));
        set(province(1), 0x2F8, reinterpret_cast<uintptr_t>(moskva_timed + 1));
        for (int i = 0; i < 2; ++i) {
            set_key(triggered_modifiers[i] + 0x158, triggered_texts[i]);
            moskva_triggered[i] = reinterpret_cast<uintptr_t>(triggered_modifiers[i]);
        }
        set(province(1), 0x310, reinterpret_cast<uintptr_t>(moskva_triggered));
        set_key(orthodox + 0x90, "orthodox");
        set_key(russian + 0x48, "russian");
        set_key(grain + 0x18, "grain");
        set_key(christian + 0x18, "christian");
        set_key(east_slavic + 0x38, "east_slavic");
        set(orthodox, 0xD8, reinterpret_cast<uintptr_t>(christian));
        set(russian, 0x88, reinterpret_cast<uintptr_t>(east_slavic));
        set_key(moskva_area + 0x48, "moskva_area");
        set_key(russia_region + 0x10, "russia_region");
        set_key(europe_superregion + 0x10, "eu_superregion");  // short: set_key keeps no long text
        set_key(europe + 0x28, "europe");
        set(moskva_area, 0x18, reinterpret_cast<uintptr_t>(russia_region));
        set(map[1], 0x40, reinterpret_cast<uintptr_t>(moskva_area));
        set(province(1), 0x558, reinterpret_cast<uintptr_t>(europe_superregion));
        set(province(1), 0x560, reinterpret_cast<uintptr_t>(europe));
        set_key(novgorod_definition + 0x10, "novgorod");
        set(novgorod_node, 0xA8, reinterpret_cast<uintptr_t>(novgorod_definition));
        set(province(1), 0xE8, reinterpret_cast<uintptr_t>(novgorod_node));
        set(province(1), 0x448, reinterpret_cast<uintptr_t>(orthodox));
        set(province(1), 0x440, reinterpret_cast<uintptr_t>(russian));
        set(province(1), 0x458, reinterpret_cast<uintptr_t>(grain));
        set(rus, 0xF30, reinterpret_cast<uintptr_t>(orthodox));
        set(rus, 0x1228, reinterpret_cast<uintptr_t>(russian));
        set(province(1), 0x31C, int32_t{2});

        set(session, 0x1220, reinterpret_cast<uintptr_t>(selection_object));
        set(selection_object, 0x10, reinterpret_cast<uintptr_t>(province_view));
        set(province_view, 0x958, reinterpret_cast<uintptr_t>(province(1)));
        set(province_view, 0xA0, reinterpret_cast<uintptr_t>(view_window));
        view_window[0x30 + 0xC5] = 1;
    }

    // Pending events (1.37.5 on Steam): four entries in the root's list. 5 and 8
    // wait for RUS (its own scope, then TUR's scope with RUS as the override), 6
    // for Moskva's owner (a province scope without a country), 7 for TUR,
    // hidden. Slot 4 is free for a test.
    alignas(8) uint8_t event_a[0xA68] = {};
    alignas(8) uint8_t event_b[0xA68] = {};
    uintptr_t options_a[3] = {1, 2, 3};
    uintptr_t options_b[1] = {1};
    alignas(8) uint8_t scopes[5][0xD0] = {};
    alignas(8) uint8_t entries[5][0x28] = {};
    std::string long_event_key = "an_event_key_long_enough_for_the_heap.1";
    // Statistics: income for RUS (two years) and TUR, an empty score series.
    alignas(8) uint8_t series_heads[4][0x10] = {};
    alignas(8) uint8_t series_nodes[2][0x90] = {};
    int32_t rus_income[2] = {0, 1584};
    int32_t rus_years[2] = {1717, 1718};
    int32_t tur_income[1] = {2210};
    int32_t tur_years[1] = {1718};

    void set_entry(int slot, int32_t id, uint8_t* event, uint8_t* scope, int32_t auto_select) {
        set(entries[slot], 0x10, reinterpret_cast<uintptr_t>(event));
        set(entries[slot], 0x18, reinterpret_cast<uintptr_t>(scope));
        set(entries[slot], 0x20, auto_select);
        set(entries[slot], 0x24, id);
    }
    void install_events(uint8_t* root) {
        set_key(event_a + 0x20, "flavor_rus.1");
        set_key(event_a + 0x7E0, "flavor_rus.1.t");
        set(event_a, 0x790, reinterpret_cast<uintptr_t>(options_a));
        set(event_a, 0x798, reinterpret_cast<uintptr_t>(options_a + 3));
        set_key(event_b + 0x20, long_event_key);
        set_key(event_b + 0x7E0, "EVTNAME732");
        set(event_b, 0x790, reinterpret_cast<uintptr_t>(options_b));
        set(event_b, 0x798, reinterpret_cast<uintptr_t>(options_b + 1));
        event_b[0xA61] = 1;
        set(scopes[0], 0x2C, game_tag("RUS", 0));
        set(scopes[1], 0x28, int32_t{1});  // a province event: Moskva, no country
        set(scopes[2], 0x2C, game_tag("TUR", 1));
        set(scopes[3], 0x2C, game_tag("TUR", 1));
        set(scopes[3], 0x44, game_tag("RUS", 0));
        scopes[3][0x4B] = 1;
        set(scopes[4], 0x2C, game_tag("TUR", 1));
        set_entry(0, 5, event_a, scopes[0], hours_of(1719, 7, 17));
        set_entry(1, 6, event_a, scopes[1], hours_of(1719, 7, 18));
        set_entry(2, 7, event_b, scopes[2], hours_of(1719, 3, 17));
        set_entry(3, 8, event_a, scopes[3], hours_of(1719, 7, 19));
        set(root, 0x1EA0, reinterpret_cast<uintptr_t>(entries));
        set(root, 0x1EAC, int32_t{4});

        for (int i = 0; i < 4; ++i) {
            set(series_heads[i], 0, reinterpret_cast<uintptr_t>(series_heads[i]));  // empty
            set(root, 0x1ED8 + i * 0x88 + 0x18, reinterpret_cast<uintptr_t>(series_heads[i]));
            set(root, 0x1ED8 + i * 0x88 + 0x20, uint64_t{0});
        }
        set(series_heads[0], 0, reinterpret_cast<uintptr_t>(series_nodes[0]));
        set(series_nodes[0], 0, reinterpret_cast<uintptr_t>(series_nodes[1]));
        set(series_nodes[1], 0, reinterpret_cast<uintptr_t>(series_heads[0]));
        set_key(series_nodes[0] + 0x10, "TUR");
        set(series_nodes[0], 0x60, reinterpret_cast<uintptr_t>(tur_income));
        set(series_nodes[0], 0x68, reinterpret_cast<uintptr_t>(tur_income + 1));
        set(series_nodes[0], 0x78, reinterpret_cast<uintptr_t>(tur_years));
        set(series_nodes[0], 0x80, reinterpret_cast<uintptr_t>(tur_years + 1));
        set_key(series_nodes[1] + 0x10, "RUS");
        set(series_nodes[1], 0x60, reinterpret_cast<uintptr_t>(rus_income));
        set(series_nodes[1], 0x68, reinterpret_cast<uintptr_t>(rus_income + 2));
        set(series_nodes[1], 0x78, reinterpret_cast<uintptr_t>(rus_years));
        set(series_nodes[1], 0x80, reinterpret_cast<uintptr_t>(rus_years + 2));
        set(root, 0x1ED8 + 0x20, uint64_t{2});
    }

    // Diplomacy (1.22.0, 1.37.5 on Steam): RUS and TUR are allied since
    // 1700.1.1, RUS guarantees TUR, has military access to it and holds it as a
    // vassal; TUR warns RUS until 1720.1.1. One relation object sits in both
    // countries' lists, keyed by the other's index. RUS's status for TUR and the
    // opinion caches (RUS of TUR -108, TUR of RUS -200) as in the Russia 1719 save.
    alignas(8) uint8_t relation[5][0x48] = {};  // alliance, guarantee, access, dependency, warning
    alignas(8) uint8_t vassal[0x30] = {};
    alignas(8) uint8_t rus_entries[5][0x10] = {};
    alignas(8) uint8_t tur_entries[5][0x10] = {};
    alignas(8) uint8_t rus_statuses[3][0x48] = {};
    alignas(8) uint8_t tur_statuses[2][0x48] = {};
    alignas(8) uint8_t rival_node[0x38] = {};
    uint64_t rus_subjects[1] = {game_tag("TUR", 1)};
    int16_t rus_opinions[4] = {0, -108, 0, 0};  // the cache holds three
    int16_t tur_opinions[4] = {-200, 0, 0, 0};  // and two

    static void set_relation_entry(uint8_t* entry, int32_t index, uint8_t* object) {
        set(entry, 0, index);
        set(entry, 8, reinterpret_cast<uintptr_t>(object));
    }
    static void set_relations(uint8_t* country, uint32_t data, uint8_t* entries, int32_t count) {
        set(country, 0x14F8 + data, reinterpret_cast<uintptr_t>(entries));
        set(country, 0x14F8 + data + 0xC, count);
    }
    void install_diplomacy() {
        set(tur, 0x1338, reinterpret_cast<uintptr_t>(owned + 1));
        set(tur, 0x1344, 1);  // TUR owns a province now
        const uint64_t first[5] = {game_tag("RUS", 0), game_tag("RUS", 0), game_tag("RUS", 0), game_tag("RUS", 0),
                                   game_tag("TUR", 1)};
        const uint64_t second[5] = {game_tag("TUR", 1), game_tag("TUR", 1), game_tag("TUR", 1), game_tag("TUR", 1),
                                    game_tag("RUS", 0)};
        for (int i = 0; i < 5; ++i) {
            set(relation[i], 0x10, first[i]);
            set(relation[i], 0x18, second[i]);
            set(relation[i], 0x20, kUnsetHours);
            set(relation[i], 0x24, kUnsetHours);
            set_relation_entry(rus_entries[i], 1, relation[i]);
            set_relation_entry(tur_entries[i], 0, relation[i]);
        }
        set(relation[0], 0x20, hours_of(1700, 1, 1));
        set(relation[4], 0x24, hours_of(1720, 1, 1));
        set_key(vassal + 0x10, "vassal");
        set(relation[3], 0x40, reinterpret_cast<uintptr_t>(vassal));
        set_relations(rus, 0x80, rus_entries[0], 1);   // alliance
        set_relations(rus, 0x1A0, rus_entries[1], 1);  // guarantee
        set_relations(rus, 0xB0, rus_entries[2], 1);   // military access: RUS is first
        set_relations(rus, 0x128, rus_entries[3], 1);  // dependency
        set_relations(rus, 0x1B8, rus_entries[4], 1);  // warning
        set_relations(tur, 0x80, tur_entries[0], 1);
        set_relations(tur, 0x1A0, tur_entries[1], 1);
        set_relations(tur, 0xC8, tur_entries[2], 1);   // giving military access: TUR is second
        set_relations(tur, 0x128, tur_entries[3], 1);
        set_relations(tur, 0x1B8, tur_entries[4], 1);

        const uint64_t rus_targets[3] = {game_tag("RUS", 0), game_tag("TUR", 1), game_tag("O00", 2, 7)};
        for (int i = 0; i < 3; ++i) {
            set(rus_statuses[i], 0, reinterpret_cast<uintptr_t>(rus + 0x14F8));
            set(rus_statuses[i], 0x10, rus_targets[i]);
            rus_statuses[i][0x1E] = 50;
        }
        set(rus_statuses[1], 0x1A, int16_t{-399});
        rus_statuses[1][0x1E] = 99;
        set(rus_statuses[1], 0x20, int32_t{37590});
        rus_statuses[1][0x45] = 0x3;  // the truce bit and another
        for (int i = 0; i < 2; ++i) {
            set(tur_statuses[i], 0, reinterpret_cast<uintptr_t>(tur + 0x14F8));
            set(tur_statuses[i], 0x10, rus_targets[i]);
            tur_statuses[i][0x1E] = 50;
            tur_statuses[i][0x45] = 0x2;  // not the truce bit
        }
        set(rus, 0x1510, reinterpret_cast<uintptr_t>(rus_statuses));
        set(rus, 0x1518, reinterpret_cast<uintptr_t>(rus_statuses + 3));
        set(tur, 0x1510, reinterpret_cast<uintptr_t>(tur_statuses));
        set(tur, 0x1518, reinterpret_cast<uintptr_t>(tur_statuses + 2));
        set(rus, 0x2380, reinterpret_cast<uintptr_t>(rus_opinions));
        set(rus, 0x2388, reinterpret_cast<uintptr_t>(rus_opinions + 3));
        set(tur, 0x2380, reinterpret_cast<uintptr_t>(tur_opinions));
        set(tur, 0x2388, reinterpret_cast<uintptr_t>(tur_opinions + 2));

        set(rival_node, 0x10, game_tag("TUR", 1));
        set(rus, 0x2248, reinterpret_cast<uintptr_t>(rival_node));
        set(tur, 0x18F0, game_tag("RUS", 0));
        set(rus, 0x18F0, game_tag("---", 0, 0, 0));
        set(rus, 0x1A18, reinterpret_cast<uintptr_t>(rus_subjects));
        set(rus, 0x1A20, reinterpret_cast<uintptr_t>(rus_subjects + 1));
    }

    template <class T>
    static void set(void* at, size_t offset, T value) {
        std::memcpy(static_cast<uint8_t*>(at) + offset, &value, sizeof(value));
    }
    uint8_t* province(int id) { return provinces.data() + id * kProvinceSize; }
    void set_name(int id, const std::string& name) {
        uint8_t* at = map[id] + 0x10;
        const uint64_t size = name.size();
        if (name.size() < 16) {
            std::memcpy(at, name.data(), name.size());
            set(at, 0x18, uint64_t{15});
        } else {
            set(at, 0, reinterpret_cast<uintptr_t>(name.data()));
            set(at, 0x18, size);
        }
        set(at, 0x10, size);
    }
    static void set_key(uint8_t* at, const std::string& key) {
        if (key.size() < 16) {
            std::memcpy(at, key.data(), key.size());
            set(at, 0x18, uint64_t{15});
        } else {
            set(at, 0, reinterpret_cast<uintptr_t>(key.data()));
            set(at, 0x18, uint64_t{key.size()});
        }
        set(at, 0x10, uint64_t{key.size()});
    }
    void add_country(uint8_t* country, uint64_t tag, uint16_t index) {
        set(country, 0x20, tag);
        countries[index] = reinterpret_cast<uintptr_t>(country);
        bucket_tags[anvil_game::tag_bucket(std::string_view(reinterpret_cast<const char*>(&tag), 3), 0x3F)].push_back(tag);
    }
    void install(uint8_t* root, FakeEu4& image) {
        for (int id = 0; id < kProvinces; ++id) {
            pointers[id] = reinterpret_cast<uintptr_t>(province(id));
            set(province(id), 0x20, id);
            set(province(id), 0x28, reinterpret_cast<uintptr_t>(map[id]));
        }
        set(root, 0x1C90, reinterpret_cast<uintptr_t>(pointers));
        set(root, 0x1C98, reinterpret_cast<uintptr_t>(pointers + kProvinces));
        set(root, 0x1CA8, reinterpret_cast<uintptr_t>(provinces.data()));
        // Moskva: RUS, core RUS and TUR, land.
        set(province(1), 0x468, game_tag("RUS", 0));
        set(province(1), 0x470, game_tag("TUR", 1));
        set(province(1), 0x490, reinterpret_cast<uintptr_t>(cores));
        set(province(1), 0x498, reinterpret_cast<uintptr_t>(cores + 2));
        set(province(1), 0x3E4, 15000);
        set(province(1), 0x3E8, 8000);
        set(province(1), 0x3E0, 9500);
        map[1][0x228] = 1 << 3;
        province(1)[0x958] = 1 << 4;  // a city, outside the Empire, inland
        set(province(1), 0x2E0, reinterpret_cast<uintptr_t>(&state));  // in a state
        set(province(1), 0x428, 10000);   // autonomy 10, kept at the minimum 25
        set(province(1), 0x2DF0, 25000);
        set(province(1), 0x2DF4, 100000);
        set(province(1), 0x42C, 12500);
        set(province(1), 0x890, 34567);
        set(province(2), 0x428, 90000);   // autonomy 90, kept at the maximum 75
        set(province(2), 0x2DF4, 75000);
        set_name(1, "Moskva");
        // A wasteland without an owner, with a long name in Windows-1252.
        set(province(2), 0x468, game_tag("---", 0, 0, 0));
        set(province(2), 0x470, game_tag("---", 0, 0, 0));
        map[2][0x228] = (1 << 3) | (1 << 6);  // coastal land
        map[2][0x229] = 1 << 3;
        province(2)[0x958] = 1 << 5;  // in the Empire, not a city
        set_name(2, long_name);
        // A sea with a name in UTF-8, as Mei keeps it.
        set_name(3, "\xE5\x8C\x97\xE4\xBA\xAC");
        add_country(rus, game_tag("RUS", 0), 0);
        add_country(tur, game_tag("TUR", 1), 1);
        add_country(observer, game_tag("O00", 2, 7), 2);
        set(rus, 0x14B8, 1);
        set(rus, 0x1338, reinterpret_cast<uintptr_t>(owned));
        set(rus, 0x1344, 2);
        set(rus, 0xBB0, 123456);
        set(rus, 0xBD8, 2000);
        set(rus, 0xCF8, -5500);
        set(rus, 0xDB8, 25000);
        set(rus, 0xE38, 9750);
        set(tur, 0x14B8, 99);  // no such province
        set(db, 0x118, reinterpret_cast<uintptr_t>(countries));
        set(db, 0x100, int32_t{3});
        for (int n = 0; n < 64; ++n) {
            set(db, 0x148 + n * 0x18, reinterpret_cast<uintptr_t>(bucket_tags[n].data()));
            set(db, 0x154 + n * 0x18, static_cast<int32_t>(bucket_tags[n].size()));
        }
        image.put_pointer(kCountriesDb, reinterpret_cast<uintptr_t>(db));
        // Three modifier definitions, and values for fake_modifier_value.
        set_key(definitions[0], "land_morale");
        set_key(definitions[1], tax_key);
        set_key(definitions[2], long_key);
        image.commit(kDefinitions & ~0xFFFu, PAGE_READWRITE);
        image.put_pointer(kDefinitions, reinterpret_cast<uintptr_t>(definitions));
        image.put_pointer(kDefinitions + 8, reinterpret_cast<uintptr_t>(definitions + 3));
        set(rus, 0x28C8, int32_t{2});
        set(rus, 0x28D0 + 0x20, int32_t{750});
        set(rus, 0x28D0 + 0x24, int32_t{-250});
        set(province(1), 0x998 + 0x24, int32_t{100});
        // The value function: after its 16 declared bytes (NOPs), a jump to the stand-in.
        image.jump(kModifierValue + 16, &fake_modifier_value);
        // The country text getters (53 and 41 declared bytes) and the localisation lookup (62).
        set_key(g_country_texts[0], "Russia");
        set_key(g_country_texts[1], tur_name);
        set_key(g_country_texts[2], "Russian");
        set_key(g_country_texts[3], "Ottoman");
        image.jump(0x2892A0 + 53, &fake_country_name);
        image.jump(0x289600 + 41, &fake_country_adjective);
        image.jump(0x16FD880 + 62, &fake_localise);
        // The Great War: RUS and O00 against TUR.
        set(war_a, 0x28 + 0x10, uint64_t{9});
        set(war_a, 0x28 + 0x18, uint64_t{15});
        std::memcpy(war_a + 0x28, "Great War", 9);
        set(war_a, 0x150, game_tag("RUS", 0));
        set(war_a, 0x158, game_tag("TUR", 1));
        set(war_a, 0x48, reinterpret_cast<uintptr_t>(attackers));
        set(war_a, 0x50, reinterpret_cast<uintptr_t>(attackers + 2));
        set(war_a, 0x78, reinterpret_cast<uintptr_t>(defenders));
        set(war_a, 0x80, reinterpret_cast<uintptr_t>(defenders + 1));
        // A second one, ready to start.
        set(war_b, 0x28 + 0x10, uint64_t{5});
        set(war_b, 0x28 + 0x18, uint64_t{15});
        std::memcpy(war_b + 0x28, "Small", 5);
        set(war_b, 0x150, game_tag("TUR", 1));
        set(war_b, 0x158, game_tag("RUS", 0));
        wars[0] = reinterpret_cast<uintptr_t>(war_a);
        wars[1] = reinterpret_cast<uintptr_t>(war_b);
        set(root, 0x1E30, reinterpret_cast<uintptr_t>(wars));
        set(root, 0x1E3C, int32_t{1});
    }
};

// A variable map laid out as the game keeps one (symbols variable_hash and
// variable_bucket): a list whose nodes of one bucket stand together, and per
// bucket its first and last node, the list's sentinel for both when empty.
struct FakeVariableMap {
    static constexpr size_t kBuckets = 64;
    struct alignas(8) Node {
        uint8_t bytes[0x40] = {};
    };
    std::vector<std::string> names;
    std::vector<int32_t> values;
    std::vector<Node> nodes;
    std::vector<size_t> order;  // the list: indices into nodes
    Node sentinel;
    std::vector<uintptr_t> buckets = std::vector<uintptr_t>(kBuckets * 2);

    static size_t bucket_of(const std::string& name) { return anvil_game::variable_name_hash(name) & (kBuckets - 1); }
    uintptr_t at(size_t i) { return reinterpret_cast<uintptr_t>(nodes[i].bytes); }

    // Installs the map at `variables` (a scope's variable set): the map at +0x10,
    // its list at +0x18, its count, its bucket array at +0x28, its mask at +0x40.
    void install(uint8_t* variables) {
        nodes.assign(names.size(), Node{});
        order.clear();
        const uintptr_t end = reinterpret_cast<uintptr_t>(sentinel.bytes);
        for (size_t b = 0; b < kBuckets; ++b) {
            buckets[b * 2] = buckets[b * 2 + 1] = end;
            for (size_t i = 0; i < names.size(); ++i) {
                if (bucket_of(names[i]) != b) continue;
                if (buckets[b * 2 + 1] == end) buckets[b * 2] = at(i);
                buckets[b * 2 + 1] = at(i);
                order.push_back(i);
            }
        }
        uintptr_t previous = end;
        for (const size_t i : order) {
            FakeWorld::set(reinterpret_cast<uint8_t*>(previous), 0, at(i));
            FakeWorld::set(nodes[i].bytes, 8, previous);
            FakeWorld::set_key(nodes[i].bytes + 0x10, names[i]);
            FakeWorld::set(nodes[i].bytes, 0x30, values[i]);
            previous = at(i);
        }
        FakeWorld::set(reinterpret_cast<uint8_t*>(previous), 0, end);
        FakeWorld::set(sentinel.bytes, 8, previous);
        FakeWorld::set(variables, 0x18, end);
        FakeWorld::set(variables, 0x20, uint64_t{names.size()});
        const uintptr_t begin = reinterpret_cast<uintptr_t>(buckets.data());
        FakeWorld::set(variables, 0x28, begin);
        FakeWorld::set(variables, 0x30, begin + kBuckets * 16);
        FakeWorld::set(variables, 0x38, begin + kBuckets * 16);
        FakeWorld::set(variables, 0x40, uint64_t{kBuckets - 1});
    }
    // A name the list cannot read: its heap pointer into the null page.
    void poison(size_t i) { FakeWorld::set(nodes[i].bytes, 0x10, uintptr_t{0x10}); }
    void heal(size_t i) { FakeWorld::set_key(nodes[i].bytes + 0x10, names[i]); }
};

// What a plugin hears of the campaign: "day 1 1719.3.18", "player RUS TUR".
inline void listen_campaign(const char* event, const void* payload, void* context) {
    auto* heard = static_cast<std::vector<std::string>*>(context);
    const std::string name = event;
    if (name == ANVIL_GAME_EVENT_PLAYER) {
        const auto* p = static_cast<const AnvilGamePlayerChange*>(payload);
        heard->push_back(std::string("player ") + p->previous.text + " " + p->tag.text);
        return;
    }
    if (name == ANVIL_GAME_EVENT_WAR) {
        const auto* w = static_cast<const AnvilGameWarChange*>(payload);
        heard->push_back(std::string(w->change == ANVIL_GAME_WAR_STARTED ? "war started " : "war ended ") + w->name + " " +
                         w->attacker.text + " " + w->defender.text);
        return;
    }
    if (name == ANVIL_GAME_EVENT_PEACE) {
        // "peace TUR O00 flags=1 terms=2 war=<id>"
        const auto* p = static_cast<const AnvilGamePeace*>(payload);
        CHECK((p->size == sizeof(AnvilGamePeace) && p->reserved == 0 && p->session != 0));
        heard->push_back(std::string("peace ") + p->giver.text + " " + p->taker.text + " flags=" +
                         std::to_string(p->flags) + " terms=" + std::to_string(p->terms) +
                         " war=" + std::to_string(p->war));
        return;
    }
    const auto* c = static_cast<const AnvilGameDateChange*>(payload);
    heard->push_back(name.substr(std::strlen("anvil-game.")) + " " + std::to_string(c->days) + " " +
                     std::to_string(c->date.year) + "." + std::to_string(c->date.month) + "." +
                     std::to_string(c->date.day));
}

// "1 TUR RUS", "2 RUS -": province 1 went from RUS to TUR, province 2 from none to RUS.
inline void listen_owner(const char*, const void* payload, void* context) {
    const auto* c = static_cast<const AnvilGameProvinceOwnerChange*>(payload);
    const auto text = [](const AnvilGameTag& t) { return t.text[0] != '\0' ? std::string(t.text) : std::string("-"); };
    CHECK((c->size == sizeof(AnvilGameProvinceOwnerChange) && c->session != 0));
    static_cast<std::vector<std::string>*>(context)->push_back(std::to_string(c->province) + " " + text(c->owner) + " " +
                                                               text(c->previous));
}

// "added 5 RUS", "removed 8 RUS": the pending changes a plugin hears.
inline void listen_pending(const char*, const void* payload, void* context) {
    const auto* c = static_cast<const AnvilGamePendingChange*>(payload);
    static_cast<std::vector<std::string>*>(context)->push_back(
        std::string(c->change == ANVIL_GAME_PENDING_ADDED ? "added " : "removed ") + std::to_string(c->pending_id) + " " +
        c->country.text);
}

// Runs in the handler of the frame event, then clears itself.
inline std::function<void()> g_in_frame_handler;
inline void run_in_frame_handler(const char*, const void*, void*) {
    if (g_in_frame_handler) {
        const auto work = std::move(g_in_frame_handler);
        g_in_frame_handler = nullptr;
        work();
    }
}

// Runs in the handler of every session event while it is set.
inline std::function<void(const AnvilGameSession&)> g_in_session_handler;
inline void run_in_session_handler(const char*, const void* payload, void*) {
    if (g_in_session_handler) g_in_session_handler(*static_cast<const AnvilGameSession*>(payload));
}

inline const AnvilGameService* g_service = nullptr;

// camera_pan (0x109EF10)(camera, pan, frame time, keys), as the camera case calls it.
struct FakePan {
    static inline void* camera = nullptr;
    static inline float vector[2] = {0, 0};
    static inline float time = 0;
    static inline bool keys = false;
    static inline int calls = 0;
    static inline bool fault = false;
    static void call(void* c, const float* v, float t, bool k) {
        if (fault) (void)*g_fault_at;
        camera = c;
        vector[0] = v[0];
        vector[1] = v[1];
        time = t;
        keys = k;
        ++calls;
    }
};

// What a plugin hears from anvil-game, in order.
struct Heard {
    // "ready", "frame <n>", "session <started|ended> <n> im=<0|1> mp=<0|1>", "main menu <0|1>"
    std::vector<std::string> events;
    std::vector<uint32_t> threads;
};

inline void listen(const char* event, const void* payload, void* context) {
    auto* h = static_cast<Heard*>(context);
    h->threads.push_back(GetCurrentThreadId());
    const std::string name = event;
    if (name == ANVIL_GAME_EVENT_READY) {
        h->events.push_back("ready");
    } else if (name == ANVIL_GAME_EVENT_FRAME) {
        const auto* f = static_cast<const AnvilGameFrame*>(payload);
        h->events.push_back("frame " + std::to_string(f->number));
    } else if (name == ANVIL_GAME_EVENT_SESSION) {
        const auto* s = static_cast<const AnvilGameSession*>(payload);
        h->events.push_back(std::string("session ") + (s->change == ANVIL_GAME_SESSION_STARTED ? "started " : "ended ") +
                            std::to_string(s->number) + " im=" + std::to_string(s->ironman) +
                            " mp=" + std::to_string(s->multiplayer));
    } else if (name == ANVIL_GAME_EVENT_MAIN_MENU) {
        h->events.push_back("main menu " + std::to_string(g_service->main_menu()));
    } else if (name == ANVIL_GAME_EVENT_IN_GAME_MENU) {
        h->events.push_back("in-game menu " + std::to_string(g_service->in_game_menu()));
    } else if (name == ANVIL_GAME_EVENT_OOS) {
        const auto* o = static_cast<const AnvilGameOosChange*>(payload);
        h->events.push_back("oos " + std::to_string(o->previous) + " to " + std::to_string(o->flags) + " in " +
                            std::to_string(o->session));
    } else if (name == ANVIL_GAME_EVENT_SAVE) {
        // "save 0 Russia1720 flags=12 1719.4.1": the status, the name, the flags and the date.
        const auto* v = static_cast<const AnvilGameSave*>(payload);
        CHECK((v->size == sizeof(AnvilGameSave) && v->reserved == 0 && v->name != nullptr));
        h->events.push_back("save " + std::to_string(v->status) + " " + v->name + " flags=" + std::to_string(v->flags) +
                            " " +
                            (v->date.size == 0 ? std::string("-")
                                               : std::to_string(v->date.year) + "." + std::to_string(v->date.month) +
                                                     "." + std::to_string(v->date.day)));
    } else if (name == ANVIL_GAME_EVENT_LOAD) {
        const auto* l = static_cast<const AnvilGameLoad*>(payload);
        CHECK((l->size == sizeof(AnvilGameLoad) && l->name != nullptr));
        h->events.push_back("load " + std::to_string(l->loaded) + " " + l->name);
    }
}

// The crash note's memory: the game root's global holds g_note_root's address.
inline std::uintptr_t g_note_global = 0;
alignas(8) inline std::uint8_t g_note_root[0x300] = {};
inline bool note_test_read(std::uintptr_t address, void* out, std::size_t size) {
    SIZE_T done = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), out, size, &done) != 0 &&
           done == size;
}

inline bool contains(const std::vector<std::string>& list, const std::string& item) {
    return std::find(list.begin(), list.end(), item) != list.end();
}

}  // namespace anvil_game_tests
