// anvil-game (plugins/anvil-game) end to end: the plugin DLL loads through the
// host table against a synthetic image laid out like eu4.exe 1.37.5 (same
// sections, the symbols of plugins/anvil-game/symbols.toml laid out at their
// RVAs), its frame hook runs on a callable stand-in of the frame function, and
// the gameplay policy listens to its session event as the core does. Also the
// session tracker and the work queue on their own.
// Usage: anvil_game_plugin_tests <folder with one folder per plugin>
// The stand-ins of eu4.exe that the anvil-game tests share: an image laid out like
// eu4.exe 1.37.5, its game objects, and the game functions the plugin calls.
#pragma once

#include "core/benchmark.hpp"
#include "control/anvil_control.h"
#include "plugin_set_fixture.hpp"
#include "synthetic_symbols.hpp"

#include "../../plugins/anvil-game/src/capabilities.hpp"
#include "../../plugins/anvil-game/src/commands.hpp"
#include "../../plugins/anvil-game/src/crash_hints.hpp"
#include "../../plugins/anvil-game/src/restart.hpp"
#include "../../plugins/anvil-game/src/session.hpp"
#include "../../plugins/anvil-game/src/user_dir.hpp"
#include "../../plugins/anvil-game/src/work_queue.hpp"
#include "../../plugins/anvil-game/src/world.hpp"
#include "../../plugins/anvil-game/src/world_window.h"

#include <anvil/anvil_game.h>
#include <anvil/anvil_plugin.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace anvil_game_tests {

using namespace anvil;

constexpr const char* kBuild = "eu4-1.37.5-steam-win64";

// The values of anvil-game's symbols that differ between builds, so that
// symbols.toml gives them no `is`: as they are on Steam (offsets, and the RVAs
// a rip_relative value points to). synthetic_plugin() writes them into the
// image; the fakes below lay out their objects at these offsets.
inline const synthetic::Values kSteamValues = {
    {"resign_check.resign", 0x12E9},
    {"ready_store.ready_flag", 0x233FF4E},
    {"root_and_date.root", 0x233FE78},
    {"console_manager_get.console_manager", 0x2357B58},
    {"speed_object.speed", 0x418},
    {"oos_handler.handler", 0x4D8},
    {"gui_text_receiver.gui", 0x23494F0},
    {"frontend_state.state", 0x900},
    {"sdl_dynapi_init.push_event", 0x1746B90},
    {"sdl_dynapi_init.push_event_slot", 0x1FB02C0},
    {"province_count.root", 0x233FE78},
    {"province_is_sea.root", 0x233FE78},
    {"province_is_wasteland.root", 0x233FE78},
    {"province_base_tax.countries_db", 0x233D8D0},
    {"player_country.countries_db", 0x233D8D0},
    {"country_exists.countries_db", 0x233D8D0},
    {"country_list.countries_db", 0x233D8D0},
    {"modifier_definitions.definitions_end", 0x2358088},
    {"modifier_definitions.definitions", 0x2358080},
    {"selection.input", 0x1B80},
    {"null_monarch.instance", 0x233FFA0},
    {"null_heir.instance", 0x233FFA8},
    {"null_consort.instance", 0x233FFB0},
    {"flag_names.names", 0x2357D80},
    {"global_flags.root", 0x233FE78},
    {"drill_button.game", 0x330},
    {"event_window.vtable", 0x1D590F8},
    {"popup_list_tail.tail", 0x80},
    {"speed_button.menu", 0x12F0},
    {"speed_button.game", 0x330},
    {"explore_button.game", 0x330},
    {"timed_modifier_never.never", 0x1FD149C},
    {"selection_holder.holder", 0x1220},
    {"map_of_session.graphical_map", 0x330},
    {"exploration_regions_free.free", 0x17394F0},
    {"game_map.map", 0x233FED8},
    {"camera_of_session.frame_time", 0x1658},
    {"camera_of_session.camera", 0x1200},
    {"camera_key_speed.divisor", 0x1DC18DC},
    {"camera_key_speed.lower", 0x1DC1604},
    {"camera_key_speed.upper", 0x1DC181C},
    {"camera_key_speed.settings", 0x242BDE8},
    {"camera_key_speed.factor", 0x1DC1764},
    {"camera_frame_time_cap.cap", 0x1DC15A8},
};

inline bool g_multiplayer = false;  // what the stand-in of the session's vtable slot 0x318 answers
inline bool fake_is_multiplayer_slot(void*) { return g_multiplayer; }

// Called by the stand-in of the frame function inside every frame, as the
// game draws there; a test sets it to look at anvil-game from inside a frame.
inline void (*g_inside_frame)() = nullptr;
inline void fake_frame_body() {
    if (g_inside_frame != nullptr) g_inside_frame();
}

// Game code that faults, as the game's would on memory torn down under it: the stand-ins read here.
inline volatile std::int32_t* g_fault_at = nullptr;

// What the stand-in of PHYSFS_getWriteDir answers. With g_write_dir_switch
// at n >= 0, its call n from now on (0 is the next) answers g_write_dir_later
// instead: PhysFS' folder changed between two of the plugin's calls. With
// g_write_dir_faults the call itself faults, as PhysFS' would with its lock held.
inline const char* g_write_dir = nullptr;
inline int g_write_dir_switch = -1;
inline const char* g_write_dir_later = nullptr;
inline bool g_write_dir_faults = false;
inline const char* fake_get_write_dir() {
    if (g_write_dir_faults) return reinterpret_cast<const char*>(static_cast<std::intptr_t>(*g_fault_at));
    if (g_write_dir_switch == 0) g_write_dir = g_write_dir_later;
    if (g_write_dir_switch >= 0) --g_write_dir_switch;
    return g_write_dir;
}
// What the stand-in of selectable_at_point (0x10A46C0) picks.
inline void* g_picked = nullptr;
inline void* fake_selectable(void*, const float*, void*, std::uint8_t, std::uint8_t) { return g_picked; }
// The stand-in of province_from_point (0x10A3DD0): the province under the
// point is its x; -1 while the root (the global at 0x233FE78) has no session.
inline std::uint8_t* g_image = nullptr;
inline std::int32_t fake_pick(void*, const float* point) {
    std::uint8_t* root = nullptr;
    std::memcpy(&root, g_image + 0x233FE78, sizeof root);
    void* session = nullptr;
    if (root != nullptr) std::memcpy(&session, root + 0x1E00, sizeof session);
    return session == nullptr ? -1 : static_cast<std::int32_t>(point[0]);
}

// Picks that fault, as the game's would on a map torn down under them: the stand-ins jump here.
inline std::int32_t faulting_pick(void*, const float*) { return *g_fault_at; }
inline void* faulting_pick_object(void*, const float*, void*, std::uint8_t, std::uint8_t) {
    return reinterpret_cast<void*>(static_cast<std::intptr_t>(*g_fault_at));
}

// The stand-in of exploration_regions (0x927C60), the naval mission's region lists: what it was
// called with, and the lists it appends, allocated as the game's vectors are
// (malloc, and a large block aligned with its start stored before the data).
inline const void* g_explore_country = nullptr;
inline const void* g_explore_navy = nullptr;
inline std::vector<std::int32_t> g_coast_list;
inline std::vector<std::int32_t> g_sea_list;
inline std::uint32_t g_sea_capacity = 0;  // in ints; 0 for the list's own size
inline int g_freed = 0;
inline std::vector<void*> g_blocks;  // what a free must get
inline void append_game_list(void* vector, const std::vector<std::int32_t>& values, std::uint32_t capacity) {
    auto** v = static_cast<std::int32_t**>(vector);
    if (capacity < values.size()) capacity = static_cast<std::uint32_t>(values.size());
    if (capacity == 0) return;
    const std::size_t bytes = capacity * sizeof(std::int32_t);
    std::int32_t* data = nullptr;
    if (bytes >= 0x1000) {
        auto* block = static_cast<std::uint8_t*>(std::malloc(bytes + 0x27));
        auto at = (reinterpret_cast<std::uintptr_t>(block) + 0x27) & ~std::uintptr_t{0x1F};
        reinterpret_cast<void**>(at)[-1] = block;
        data = reinterpret_cast<std::int32_t*>(at);
        g_blocks.push_back(block);
    } else {
        data = static_cast<std::int32_t*>(std::malloc(bytes));
        g_blocks.push_back(data);
    }
    std::copy(values.begin(), values.end(), data);
    v[0] = data;
    v[1] = data + values.size();
    v[2] = data + capacity;
}
inline void fake_explore_regions(const void* country, const void* navy, void* coast, void* sea) {
    g_explore_country = country;
    g_explore_navy = navy;
    append_game_list(coast, g_coast_list, 0);
    append_game_list(sea, g_sea_list, g_sea_capacity);
}
inline void fake_game_delete(void* block, std::size_t) {
    const auto it = std::find(g_blocks.begin(), g_blocks.end(), block);
    if (it == g_blocks.end()) return;  // not a block the stand-in gave: counted as not freed
    g_blocks.erase(it);
    std::free(block);
    ++g_freed;
}
inline void faulting_explore_regions(const void*, const void*, void*, void*) { (void)*g_fault_at; }

// Game code that raises something other than an access violation: a bug of its
// own, which the calls must leave to the crash handler (anvil#545, G4).
constexpr DWORD kNotAFault = 0xE0414E56;
inline std::int32_t raising_pick(void*, const float*) {
    RaiseException(kNotAFault, 0, 0, nullptr);
    return 0;
}
inline void raising_explore_regions(const void*, const void*, void*, void*) { RaiseException(kNotAFault, 0, 0, nullptr); }

// Whether `call` let kNotAFault go on to its caller. No objects with
// destructors here: the body runs under __try.
inline bool passes_on(void (*call)(void*), void* context) {
    __try {
        call(context);
        return false;
    } __except (GetExceptionCode() == kNotAFault ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return true;
    }
}

// Whether `call` let an access violation go on to its caller: a call that
// changes the game leaves a fault in it to the crash handler (docs/design.md
// §13.1, "Faults"). No objects with destructors here: the body runs under __try.
inline bool faults_through(void (*call)(void*), void* context) {
    __try {
        call(context);
        return false;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                                  : EXCEPTION_CONTINUE_SEARCH) {
        return true;
    }
}

// The types of the events the stand-in of SDL_PushEvent got, and its time stamp.
inline std::vector<uint32_t> g_pushed;
inline int fake_push_event_rest(const void* event) {
    uint32_t type = 0;
    std::memcpy(&type, event, sizeof(type));
    g_pushed.push_back(type);
    return 1;
}

// The stand-ins FakeEu4's functions jump to, each doing what the test needs
// of the game's function at that address.
template <class T> T at_offset(const void* object, size_t offset) {
    T value{};
    std::memcpy(&value, static_cast<const uint8_t*>(object) + offset, sizeof value);
    return value;
}
// frame (0x14C25A0): counts the frame at application+0x320 (frame_counter's
// offset) and draws, then answers 0.
inline uintptr_t fake_frame(uint8_t* app, uint8_t) {
    const uint64_t counter = at_offset<uint64_t>(app, 0x320) + 1;
    std::memcpy(app + 0x320, &counter, sizeof counter);
    fake_frame_body();
    return 0;
}
// set_session (0x756A30): stores the session at root+0x1E00.
inline void fake_set_session(uint8_t* root, void* session) { std::memcpy(root + 0x1E00, &session, sizeof session); }

// save_game (0x5CBDE0) and load_game (0x74B8A0): the game's answer, as the test sets it.
// A load runs g_fake_load_body first (the session the game puts into the root).
inline int32_t g_fake_save_status = 0;
inline int g_fake_saves = 0;
inline bool g_fake_load_answer = true;
inline int g_fake_loads = 0;
inline std::function<void()> g_fake_load_body;
// peace_execute (0x976730): the game runs the treaty; the test counts the calls.
inline int g_fake_peaces = 0;
inline void fake_peace_execute(void*) { ++g_fake_peaces; }
inline int32_t fake_save_game(const void*) {
    ++g_fake_saves;
    return g_fake_save_status;
}
inline bool fake_load_game(void*, void*) {
    ++g_fake_loads;
    if (g_fake_load_body) g_fake_load_body();
    return g_fake_load_answer;
}
// is_multiplayer (0x6EAA10): the answer of the session's vtable slot 0x318, and
// whether another player is in the game: a host alone answers false.
inline bool g_other_player = true;
inline bool fake_is_multiplayer(void* session) {
    const auto* vtable = at_offset<const uintptr_t*>(session, 0);
    return reinterpret_cast<bool (*)(void*)>(vtable[0x318 / 8])(session) && g_other_player;
}
// is_paused (0x7E01B0), on the speed object: paused by its flag at +0x48, or,
// outside multiplayer (is_multiplayer on the session at +0x50, called through
// the image so a hook there sees it), by a pause request in the list at +0.
inline bool fake_is_paused(const uint8_t* speed) {
    if (speed[0x48] != 0) return true;
    const auto is_multiplayer = reinterpret_cast<bool (*)(void*)>(g_image + 0x6EAA10);
    if (is_multiplayer(at_offset<void*>(speed, 0x50))) return false;
    return ((at_offset<uintptr_t>(speed, 8) - at_offset<uintptr_t>(speed, 0)) & ~uintptr_t{7}) != 0;
}
// SDL_PushEvent (0x1746B90): stamps the event with SDL_GetTicks (the test's
// code at 0x1761F20) at +4, then hands it on.
inline int fake_push_event(void* event) {
    const uint32_t ticks = reinterpret_cast<uint32_t (*)()>(g_image + 0x1761F20)();
    std::memcpy(static_cast<uint8_t*>(event) + 4, &ticks, sizeof ticks);
    return fake_push_event_rest(event);
}

// eu4.exe's size and sections, reserved; pages are committed where the test
// puts its own code and data. The plugin's symbols are laid out when it loads
// (tests/synthetic_symbols.hpp): each function's declared bytes become NOPs,
// and the functions the plugin runs end in a jump, just after their declared
// bytes, to a stand-in above that does what the game's function does:
//   .text  0x1000    code   frame, set_session, is_multiplayer, is_paused, sdl_push_event,
//                           save_game, load_game, peace_execute
//   .rdata 0x1B66000 read   the export table (PHYSFS_getWriteDir), the game session's
//                           vtable 0x1CB8460, the front end's 0x1D5A8C8
//   .data  0x1FB0000 write  root global 0x233FE78, ready flag 0x233FF4E
struct FakeEu4 {
    static constexpr uint32_t kSize = 0x25E0000;
    uint8_t* base = nullptr;

    FakeEu4() {
        base = static_cast<uint8_t*>(VirtualAlloc(nullptr, kSize, MEM_RESERVE, PAGE_NOACCESS));
        g_image = base;
        commit(0x0, PAGE_READWRITE);
        for (uint32_t page : {0x5CB000u, 0x6EA000u, 0x74B000u, 0x756000u, 0x7E0000u, 0x976000u, 0x14C2000u,
                              0x1746000u, 0x1761000u}) {
            commit(page, PAGE_EXECUTE_READWRITE);
        }
        commit(0x1B66000, PAGE_READWRITE);
        commit(0x1CB8000, PAGE_READWRITE);
        commit(0x1D57000, PAGE_READWRITE);
        commit(0x1D5A000, PAGE_READWRITE);
        commit(0x1FB0000, PAGE_READWRITE);
        commit(0x233D000, PAGE_READWRITE);
        commit(0x233F000, PAGE_READWRITE);
        write_headers();

        // The functions the plugin runs: their declared bytes (frame 26, set_session 22,
        // is_multiplayer 22, is_paused 79, sdl_push_event 17, save_game 18, load_game 16,
        // peace_execute 17),
        // then the jump to the stand-in.
        jump(0x14C25A0 + 26, &fake_frame);
        jump(0x756A30 + 22, &fake_set_session);
        jump(0x6EAA10 + 22, &fake_is_multiplayer);
        jump(0x7E01B0 + 79, &fake_is_paused);
        jump(0x1746B90 + 17, &fake_push_event);
        jump(0x5CBDE0 + 18, &fake_save_game);
        jump(0x74B8A0 + 16, &fake_load_game);
        jump(0x976730 + 17, &fake_peace_execute);
        // SDL's dynamic API: the init stores SDL_PushEvent in slot 88 (0x1FB02C0).
        put_pointer(0x1FB02C0, address(0x1746B90));
        put(0x1761F20, {0xB8, 0xD2, 0x04, 0x00, 0x00, 0xC3});  // SDL_GetTicks: mov eax,1234; ret
        // PHYSFS_getWriteDir, exported: mov rax, fake_get_write_dir; jmp rax.
        // Below SDL_GetTicks: FakeWorld's getters start at 0x1761F40.
        put(0x1761F00, {0x48, 0xB8});
        put_pointer(0x1761F02, reinterpret_cast<uintptr_t>(&fake_get_write_dir));
        put(0x1761F0A, {0xFF, 0xE0});
        IMAGE_EXPORT_DIRECTORY exports{};
        exports.Name = 0x1B661A0;
        exports.Base = 1;
        exports.NumberOfFunctions = 1;
        exports.NumberOfNames = 1;
        exports.AddressOfFunctions = 0x1B66140;
        exports.AddressOfNames = 0x1B66150;
        exports.AddressOfNameOrdinals = 0x1B66160;
        std::memcpy(base + 0x1B66100, &exports, sizeof(exports));
        const uint32_t function = 0x1761F00, name = 0x1B66170;
        std::memcpy(base + 0x1B66140, &function, sizeof(function));
        std::memcpy(base + 0x1B66150, &name, sizeof(name));
        std::memset(base + 0x1B66160, 0, 2);
        std::memcpy(base + 0x1B66170, "PHYSFS_getWriteDir", sizeof("PHYSFS_getWriteDir"));
        std::memcpy(base + 0x1B661A0, "eu4.exe", sizeof("eu4.exe"));
        // The game session's vtable: slot 0x100 = speed_object, slot 0x318 = the multiplayer answer.
        put_pointer(0x1CB8460 + 0x100, address(0x8024D0));
        put_pointer(0x1CB8460 + 0x318, reinterpret_cast<uintptr_t>(&fake_is_multiplayer_slot));
        // The front end's vtable: slot 0 = its destructor.
        put_pointer(0x1D5A8C8, address(0x10D2C00));
        // The graphical map's vtable, as graphical_map_vtable declares its first slot.
        put_pointer(0x1D57E38, address(0x10A3840));
        DWORD old = 0;
        VirtualProtect(base + 0x1CB8000, 0x1000, PAGE_READONLY, &old);
        VirtualProtect(base + 0x1D5A000, 0x1000, PAGE_READONLY, &old);
    }
    ~FakeEu4() { VirtualFree(base, 0, MEM_RELEASE); }

    void commit(uint32_t page, DWORD protect) { VirtualAlloc(base + page, 0x1000, MEM_COMMIT, protect); }
    uintptr_t address(uint32_t rva) const { return reinterpret_cast<uintptr_t>(base) + rva; }
    void put(uint32_t rva, std::initializer_list<uint8_t> bytes) {
        std::memcpy(base + rva, bytes.begin(), bytes.size());
        FlushInstructionCache(GetCurrentProcess(), base + rva, bytes.size());
    }
    void put_pointer(uint32_t rva, uintptr_t value) { std::memcpy(base + rva, &value, sizeof(value)); }
    // mov rax, target; jmp rax
    template <class F> void jump(uint32_t rva, F* target) {
        put(rva, {0x48, 0xB8});
        put_pointer(rva + 2, reinterpret_cast<uintptr_t>(target));
        put(rva + 10, {0xFF, 0xE0});
    }

    void write_headers() {
        IMAGE_DOS_HEADER dos{};
        dos.e_magic = IMAGE_DOS_SIGNATURE;
        dos.e_lfanew = 0x80;
        std::memcpy(base, &dos, sizeof(dos));
        IMAGE_NT_HEADERS64 nt{};
        nt.Signature = IMAGE_NT_SIGNATURE;
        nt.FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
        nt.FileHeader.NumberOfSections = 3;
        nt.FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
        nt.OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
        nt.OptionalHeader.ImageBase = reinterpret_cast<uintptr_t>(base);
        nt.OptionalHeader.SectionAlignment = 0x1000;
        nt.OptionalHeader.FileAlignment = 0x200;
        nt.OptionalHeader.SizeOfImage = kSize;
        nt.OptionalHeader.SizeOfHeaders = 0x400;
        nt.OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
        nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT] = {0x1B66100, 0x100};
        std::memcpy(base + 0x80, &nt, sizeof(nt));
        struct Layout {
            const char* name;
            uint32_t rva, size, flags;
        };
        const Layout sections[] = {
            {".text", 0x1000, 0x1B64D78, IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ},
            {".rdata", 0x1B66000, 0x44999A, IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ},
            {".data", 0x1FB0000, 0x4B4FB4, IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE},
        };
        uint32_t at = 0x80 + sizeof(IMAGE_NT_HEADERS64);
        for (const auto& l : sections) {
            IMAGE_SECTION_HEADER s{};
            std::memcpy(s.Name, l.name, std::strlen(l.name));
            s.VirtualAddress = l.rva;
            s.Misc.VirtualSize = l.size;
            s.Characteristics = l.flags;
            std::memcpy(base + at, &s, sizeof(s));
            at += sizeof(s);
        }
    }
};

// The game objects anvil-game reads: the application (frame counter, quit
// flags), the root (date, session, ironman) and a session of the game class.
struct GameObjects {
    alignas(16) uint8_t app[0x400] = {};
    alignas(16) uint8_t root[0x2500] = {};
    alignas(16) uint8_t session[0x1C00] = {};  // the map input's pointer is at +0x1B80
    alignas(16) uint8_t speed[0x60] = {};
    alignas(16) uint8_t oos_handler[0x50] = {};
    alignas(16) uint8_t frontend[0x910] = {};

    // is_paused asks the session behind the speed object (+0x50) whether the
    // game is multiplayer. The fake's code has no unwind data, so a fault
    // inside it could not be caught: the pointer is there from the start.
    GameObjects() {
        const auto s = reinterpret_cast<uintptr_t>(session);
        std::memcpy(speed + 0x50, &s, sizeof(s));
    }

    uint64_t frame_counter() const {
        uint64_t v = 0;
        std::memcpy(&v, app + 0x320, sizeof(v));
        return v;
    }
    void set_date(int32_t raw) { std::memcpy(root + 0x1DD0, &raw, sizeof(raw)); }
    void set_session(const void* p) {
        const auto v = reinterpret_cast<uintptr_t>(p);
        std::memcpy(root + 0x1E00, &v, sizeof(v));
    }
    void set_front_end_state(uint32_t state) { std::memcpy(frontend + 0x900, &state, sizeof(state)); }
};

// The country database's global, where province_base_tax points on Steam.
constexpr uint32_t kCountriesDb = 0x233D8D0;

// A tag as the game stores it: three characters, the country index, the kind, the valid byte.
inline uint64_t game_tag(const char* text, uint16_t index, uint8_t kind = 0, uint8_t valid = 1) {
    uint64_t tag = 0;
    std::memcpy(&tag, text, std::min<size_t>(std::strlen(text), 3));
    return tag | (uint64_t{index} << 32) | (uint64_t{kind} << 48) | (uint64_t{valid} << 56);
}

// A small world, laid out as eu4.exe 1.37.5 on Steam does: provinces 1-3 and
// the countries RUS, TUR and the observer.
// The stand-in of modifier_value (0x8E6BD0): the n-th int32 from +0x20, and a fault for type 2.
inline int32_t* fake_modifier_value(const uint8_t* modifier, int32_t* out, int32_t type) {
    const uint8_t* at = type == 2 ? nullptr : modifier + 0x20 + type * 4;
    *out = *reinterpret_cast<const volatile int32_t*>(at);
    return out;
}

// The stand-ins of the country name (0x2892A0) and adjective (0x289600) getters: the game's
// string for TUR, or RUS's for any other tag; with g_game_text_faults they fault, as on a
// database torn down under them. g_name_flags keeps the name getter's last three flags.
inline bool g_game_text_faults = false;
inline uint32_t g_name_flags = 0xFFFFFFFF;
alignas(8) inline uint8_t g_country_texts[4][0x20] = {};  // the names of RUS and TUR, then their adjectives
inline const void* country_text(const void* tag, int adjective) {
    if (g_game_text_faults) return reinterpret_cast<const void*>(static_cast<std::intptr_t>(*g_fault_at));
    return g_country_texts[adjective * 2 + (std::memcmp(tag, "TUR", 3) == 0 ? 1 : 0)];
}
inline const void* fake_country_name(const void* tag, uint8_t a, uint8_t b, uint8_t c) {
    g_name_flags = uint32_t{a} | uint32_t{b} << 8 | uint32_t{c} << 16;
    return country_text(tag, 0);
}
inline const void* fake_country_adjective(const void* tag) { return country_text(tag, 1); }

// The stand-in of the localisation lookup (0x16FD880): the text of a key it knows, else null.
inline const char* fake_localise(const char* key) {
    if (g_game_text_faults) return reinterpret_cast<const char*>(static_cast<std::intptr_t>(*g_fault_at));
    if (std::strcmp(key, "prestige") == 0) return "Prestige";
    if (std::strcmp(key, "SUMMER_WAR") == 0) return "Guerre d'\xE9t\xE9 \xA7Y$NAME$\xA7!";
    return nullptr;
}

}  // namespace anvil_game_tests
