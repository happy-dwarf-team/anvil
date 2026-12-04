// anvil-game (plugins/anvil-game) end to end: the plugin DLL loads through the
// host table against a synthetic image laid out like eu4.exe 1.37.5 (same
// sections, the symbols of plugins/anvil-game/symbols.toml laid out at their
// RVAs), its frame hook runs on a callable stand-in of the frame function, and
// the gameplay policy listens to its session event as the core does. Also the
// session tracker and the work queue on their own.
// Usage: anvil_game_plugin_tests <folder with one folder per plugin>
#include "core/benchmark.hpp"
#include "control/anvil_control.h"
#include "plugin_set_fixture.hpp"
#include "synthetic_symbols.hpp"

#include "../plugins/anvil-game/src/capabilities.hpp"
#include "../plugins/anvil-game/src/commands.hpp"
#include "../plugins/anvil-game/src/crash_hints.hpp"
#include "../plugins/anvil-game/src/restart.hpp"
#include "../plugins/anvil-game/src/session.hpp"
#include "../plugins/anvil-game/src/user_dir.hpp"
#include "../plugins/anvil-game/src/work_queue.hpp"
#include "../plugins/anvil-game/src/world.hpp"
#include "../plugins/anvil-game/src/world_window.h"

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

namespace {

using namespace anvil;

constexpr const char* kBuild = "eu4-1.37.5-steam-win64";

// The values of anvil-game's symbols that differ between builds, so that
// symbols.toml gives them no `is`: as they are on Steam (offsets, and the RVAs
// a rip_relative value points to). synthetic_plugin() writes them into the
// image; the fakes below lay out their objects at these offsets.
const synthetic::Values kSteamValues = {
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

bool g_multiplayer = false;  // what the stand-in of the session's vtable slot 0x318 answers
bool fake_is_multiplayer_slot(void*) { return g_multiplayer; }

// Called by the stand-in of the frame function inside every frame, as the
// game draws there; a test sets it to look at anvil-game from inside a frame.
void (*g_inside_frame)() = nullptr;
void fake_frame_body() {
    if (g_inside_frame != nullptr) g_inside_frame();
}

// Game code that faults, as the game's would on memory torn down under it: the stand-ins read here.
volatile std::int32_t* g_fault_at = nullptr;

// What the stand-in of PHYSFS_getWriteDir answers. With g_write_dir_switch
// at n >= 0, its call n from now on (0 is the next) answers g_write_dir_later
// instead: PhysFS' folder changed between two of the plugin's calls. With
// g_write_dir_faults the call itself faults, as PhysFS' would with its lock held.
const char* g_write_dir = nullptr;
int g_write_dir_switch = -1;
const char* g_write_dir_later = nullptr;
bool g_write_dir_faults = false;
const char* fake_get_write_dir() {
    if (g_write_dir_faults) return reinterpret_cast<const char*>(static_cast<std::intptr_t>(*g_fault_at));
    if (g_write_dir_switch == 0) g_write_dir = g_write_dir_later;
    if (g_write_dir_switch >= 0) --g_write_dir_switch;
    return g_write_dir;
}
// What the stand-in of selectable_at_point (0x10A46C0) picks.
void* g_picked = nullptr;
void* fake_selectable(void*, const float*, void*, std::uint8_t, std::uint8_t) { return g_picked; }
// The stand-in of province_from_point (0x10A3DD0): the province under the
// point is its x; -1 while the root (the global at 0x233FE78) has no session.
std::uint8_t* g_image = nullptr;
std::int32_t fake_pick(void*, const float* point) {
    std::uint8_t* root = nullptr;
    std::memcpy(&root, g_image + 0x233FE78, sizeof root);
    void* session = nullptr;
    if (root != nullptr) std::memcpy(&session, root + 0x1E00, sizeof session);
    return session == nullptr ? -1 : static_cast<std::int32_t>(point[0]);
}

// Picks that fault, as the game's would on a map torn down under them: the stand-ins jump here.
std::int32_t faulting_pick(void*, const float*) { return *g_fault_at; }
void* faulting_pick_object(void*, const float*, void*, std::uint8_t, std::uint8_t) {
    return reinterpret_cast<void*>(static_cast<std::intptr_t>(*g_fault_at));
}

// The stand-in of exploration_regions (0x927C60), the naval mission's region lists: what it was
// called with, and the lists it appends, allocated as the game's vectors are
// (malloc, and a large block aligned with its start stored before the data).
const void* g_explore_country = nullptr;
const void* g_explore_navy = nullptr;
std::vector<std::int32_t> g_coast_list;
std::vector<std::int32_t> g_sea_list;
std::uint32_t g_sea_capacity = 0;  // in ints; 0 for the list's own size
int g_freed = 0;
std::vector<void*> g_blocks;  // what a free must get
void append_game_list(void* vector, const std::vector<std::int32_t>& values, std::uint32_t capacity) {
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
void fake_explore_regions(const void* country, const void* navy, void* coast, void* sea) {
    g_explore_country = country;
    g_explore_navy = navy;
    append_game_list(coast, g_coast_list, 0);
    append_game_list(sea, g_sea_list, g_sea_capacity);
}
void fake_game_delete(void* block, std::size_t) {
    const auto it = std::find(g_blocks.begin(), g_blocks.end(), block);
    if (it == g_blocks.end()) return;  // not a block the stand-in gave: counted as not freed
    g_blocks.erase(it);
    std::free(block);
    ++g_freed;
}
void faulting_explore_regions(const void*, const void*, void*, void*) { (void)*g_fault_at; }

// Game code that raises something other than an access violation: a bug of its
// own, which the calls must leave to the crash handler (anvil#545, G4).
constexpr DWORD kNotAFault = 0xE0414E56;
std::int32_t raising_pick(void*, const float*) {
    RaiseException(kNotAFault, 0, 0, nullptr);
    return 0;
}
void raising_explore_regions(const void*, const void*, void*, void*) { RaiseException(kNotAFault, 0, 0, nullptr); }

// Whether `call` let kNotAFault go on to its caller. No objects with
// destructors here: the body runs under __try.
bool passes_on(void (*call)(void*), void* context) {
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
bool faults_through(void (*call)(void*), void* context) {
    __try {
        call(context);
        return false;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                                  : EXCEPTION_CONTINUE_SEARCH) {
        return true;
    }
}

// The types of the events the stand-in of SDL_PushEvent got, and its time stamp.
std::vector<uint32_t> g_pushed;
int fake_push_event_rest(const void* event) {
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
uintptr_t fake_frame(uint8_t* app, uint8_t) {
    const uint64_t counter = at_offset<uint64_t>(app, 0x320) + 1;
    std::memcpy(app + 0x320, &counter, sizeof counter);
    fake_frame_body();
    return 0;
}
// set_session (0x756A30): stores the session at root+0x1E00.
void fake_set_session(uint8_t* root, void* session) { std::memcpy(root + 0x1E00, &session, sizeof session); }

// save_game (0x5CBDE0) and load_game (0x74B8A0): the game's answer, as the test sets it.
// A load runs g_fake_load_body first (the session the game puts into the root).
int32_t g_fake_save_status = 0;
int g_fake_saves = 0;
bool g_fake_load_answer = true;
int g_fake_loads = 0;
std::function<void()> g_fake_load_body;
// peace_execute (0x976730): the game runs the treaty; the test counts the calls.
int g_fake_peaces = 0;
void fake_peace_execute(void*) { ++g_fake_peaces; }
int32_t fake_save_game(const void*) {
    ++g_fake_saves;
    return g_fake_save_status;
}
bool fake_load_game(void*, void*) {
    ++g_fake_loads;
    if (g_fake_load_body) g_fake_load_body();
    return g_fake_load_answer;
}
// is_multiplayer (0x6EAA10): the answer of the session's vtable slot 0x318.
bool fake_is_multiplayer(void* session) {
    const auto* vtable = at_offset<const uintptr_t*>(session, 0);
    return reinterpret_cast<bool (*)(void*)>(vtable[0x318 / 8])(session);
}
// is_paused (0x7E01B0), on the speed object: paused by its flag at +0x48, or,
// outside multiplayer (is_multiplayer on the session at +0x50, called through
// the image so a hook there sees it), by a pause request in the list at +0.
bool fake_is_paused(const uint8_t* speed) {
    if (speed[0x48] != 0) return true;
    const auto is_multiplayer = reinterpret_cast<bool (*)(void*)>(g_image + 0x6EAA10);
    if (is_multiplayer(at_offset<void*>(speed, 0x50))) return false;
    return ((at_offset<uintptr_t>(speed, 8) - at_offset<uintptr_t>(speed, 0)) & ~uintptr_t{7}) != 0;
}
// SDL_PushEvent (0x1746B90): stamps the event with SDL_GetTicks (the test's
// code at 0x1761F20) at +4, then hands it on.
int fake_push_event(void* event) {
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
uint64_t game_tag(const char* text, uint16_t index, uint8_t kind = 0, uint8_t valid = 1) {
    uint64_t tag = 0;
    std::memcpy(&tag, text, std::min<size_t>(std::strlen(text), 3));
    return tag | (uint64_t{index} << 32) | (uint64_t{kind} << 48) | (uint64_t{valid} << 56);
}

// A small world, laid out as eu4.exe 1.37.5 on Steam does: provinces 1-3 and
// the countries RUS, TUR and the observer.
// The stand-in of modifier_value (0x8E6BD0): the n-th int32 from +0x20, and a fault for type 2.
int32_t* fake_modifier_value(const uint8_t* modifier, int32_t* out, int32_t type) {
    const uint8_t* at = type == 2 ? nullptr : modifier + 0x20 + type * 4;
    *out = *reinterpret_cast<const volatile int32_t*>(at);
    return out;
}

// The stand-ins of the country name (0x2892A0) and adjective (0x289600) getters: the game's
// string for TUR, or RUS's for any other tag; with g_game_text_faults they fault, as on a
// database torn down under them. g_name_flags keeps the name getter's last three flags.
bool g_game_text_faults = false;
uint32_t g_name_flags = 0xFFFFFFFF;
alignas(8) uint8_t g_country_texts[4][0x20] = {};  // the names of RUS and TUR, then their adjectives
const void* country_text(const void* tag, int adjective) {
    if (g_game_text_faults) return reinterpret_cast<const void*>(static_cast<std::intptr_t>(*g_fault_at));
    return g_country_texts[adjective * 2 + (std::memcmp(tag, "TUR", 3) == 0 ? 1 : 0)];
}
const void* fake_country_name(const void* tag, uint8_t a, uint8_t b, uint8_t c) {
    g_name_flags = uint32_t{a} | uint32_t{b} << 8 | uint32_t{c} << 16;
    return country_text(tag, 0);
}
const void* fake_country_adjective(const void* tag) { return country_text(tag, 1); }

// The stand-in of the localisation lookup (0x16FD880): the text of a key it knows, else null.
const char* fake_localise(const char* key) {
    if (g_game_text_faults) return reinterpret_cast<const char*>(static_cast<std::intptr_t>(*g_fault_at));
    if (std::strcmp(key, "prestige") == 0) return "Prestige";
    if (std::strcmp(key, "SUMMER_WAR") == 0) return "Guerre d'\xE9t\xE9 \xA7Y$NAME$\xA7!";
    return nullptr;
}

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
void listen_campaign(const char* event, const void* payload, void* context) {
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
void listen_owner(const char*, const void* payload, void* context) {
    const auto* c = static_cast<const AnvilGameProvinceOwnerChange*>(payload);
    const auto text = [](const AnvilGameTag& t) { return t.text[0] != '\0' ? std::string(t.text) : std::string("-"); };
    CHECK((c->size == sizeof(AnvilGameProvinceOwnerChange) && c->session != 0));
    static_cast<std::vector<std::string>*>(context)->push_back(std::to_string(c->province) + " " + text(c->owner) + " " +
                                                               text(c->previous));
}

// "added 5 RUS", "removed 8 RUS": the pending changes a plugin hears.
void listen_pending(const char*, const void* payload, void* context) {
    const auto* c = static_cast<const AnvilGamePendingChange*>(payload);
    static_cast<std::vector<std::string>*>(context)->push_back(
        std::string(c->change == ANVIL_GAME_PENDING_ADDED ? "added " : "removed ") + std::to_string(c->pending_id) + " " +
        c->country.text);
}

// Runs in the handler of the frame event, then clears itself.
std::function<void()> g_in_frame_handler;
void run_in_frame_handler(const char*, const void*, void*) {
    if (g_in_frame_handler) {
        const auto work = std::move(g_in_frame_handler);
        g_in_frame_handler = nullptr;
        work();
    }
}

// Runs in the handler of every session event while it is set.
std::function<void(const AnvilGameSession&)> g_in_session_handler;
void run_in_session_handler(const char*, const void* payload, void*) {
    if (g_in_session_handler) g_in_session_handler(*static_cast<const AnvilGameSession*>(payload));
}

const AnvilGameService* g_service = nullptr;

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

void listen(const char* event, const void* payload, void* context) {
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
std::uintptr_t g_note_global = 0;
alignas(8) std::uint8_t g_note_root[0x300] = {};
bool note_test_read(std::uintptr_t address, void* out, std::size_t size) {
    SIZE_T done = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), out, size, &done) != 0 &&
           done == size;
}

bool contains(const std::vector<std::string>& list, const std::string& item) {
    return std::find(list.begin(), list.end(), item) != list.end();
}

// The game's side of anvil-game.commands for its rules alone: units by id, and
// what was made, handed to the session and freed, in order.
struct FakeCommands final : anvil_game::CommandBackend {
    std::map<uint64_t, anvil_game::CommandUnit> units;  // RUS's
    bool affects = true, suspended = false, is_open = true, hot = false, take = true;
    uint32_t absent = 0;
    int memory = -1;  // allocations left; -1: no end
    uint64_t frame_number = 0;
    std::vector<std::string> made;  // "drill 1001", "split 1001 2", "merge 1001 1002"
    std::vector<int> submitted, destroyed;  // indices into made

    bool caller(const AnvilPlugin* self, bool& a, bool& s) override {
        if (self != reinterpret_cast<const AnvilPlugin*>(this)) return false;
        a = affects;
        s = suspended;
        return true;
    }
    bool declared(uint32_t type) override { return type != absent; }
    bool open() override { return is_open; }
    bool hot_join() override { return hot; }
    uint64_t frame() override { return frame_number; }
    AnvilResult find(const AnvilGameUnitRef& ref, anvil_game::CommandUnit& out) override {
        if (std::strcmp(ref.country.text, "RUS") != 0) return ANVIL_ERROR_NOT_FOUND;
        const auto it = units.find(ref.id);
        if (it == units.end()) return ANVIL_ERROR_NOT_FOUND;
        out = it->second;
        return ANVIL_OK;
    }
    void* make(std::string what) {
        if (memory == 0) return nullptr;
        if (memory > 0) --memory;
        made.push_back(std::move(what));
        return reinterpret_cast<void*>(static_cast<uintptr_t>(made.size()));  // index + 1
    }
    static std::string hex(uintptr_t v) {
        char text[20];
        std::snprintf(text, sizeof text, "%llx", static_cast<unsigned long long>(v));
        return text;
    }
    void* make_drill(const anvil_game::CommandUnit& u) override { return make("drill " + hex(u.object)); }
    void* make_split(const anvil_game::CommandUnit& u, int32_t count) override {
        return make("split " + hex(u.object) + " " + std::to_string(count));
    }
    void* make_merge(const std::vector<anvil_game::CommandUnit>& list) override {
        std::string what = "merge";
        for (const auto& u : list) what += " " + hex(u.object);
        return make(what);
    }
    bool submit(void* command) override {
        if (!take) return false;
        submitted.push_back(static_cast<int>(reinterpret_cast<uintptr_t>(command)) - 1);
        return true;
    }
    void destroy(void* command) override { destroyed.push_back(static_cast<int>(reinterpret_cast<uintptr_t>(command)) - 1); }

    // Event windows by pending id: whether one waits, and its buttons by option (enabled or not).
    std::map<int32_t, bool> windows;
    std::map<int32_t, std::map<int32_t, bool>> buttons;
    bool post_ok = true;
    std::vector<std::string> chosen;  // "<pending> <option>"
    AnvilResult find_event_window(int32_t pending, int32_t option, anvil_game::EventWindow& out) override {
        const auto w = windows.find(pending);
        if (w == windows.end()) return ANVIL_ERROR_NOT_FOUND;
        out = {};
        out.object = 0x5000 + static_cast<uintptr_t>(pending);
        out.keep_alive = w->second;
        const auto b = buttons[pending].find(option);
        out.has_button = b != buttons[pending].end();
        out.enabled = out.has_button && b->second;
        return ANVIL_OK;
    }
    bool post_allowed() override { return post_ok; }
    void choose_option(const anvil_game::EventWindow& w, int32_t option) override {
        chosen.push_back(std::to_string(w.object - 0x5000) + " " + std::to_string(option));
        windows[static_cast<int32_t>(w.object - 0x5000)] = false;  // the option clears the window's keep-alive flag
    }

    // The game speed, 1 .. 5, and whether the speed bar's buttons act; readable = false: unreadable.
    int32_t speed = 3;
    bool buttons_act = true, readable = true;
    bool game_speed(int32_t& s, bool& act) override {
        s = speed;
        act = buttons_act;
        return readable;
    }
    void* make_speed_step(bool up) override { return make(up ? "speed up" : "speed down"); }
    void* make_explore(const anvil_game::CommandUnit& u, int32_t mission, int32_t target) override {
        return make("explore " + hex(u.object) + " " + std::to_string(mission) + " " + std::to_string(target));
    }
    bool stop_present = true;  // false: the build lacks the stop-mission command
    void* make_stop(const anvil_game::CommandUnit& u) override { return make("stop " + hex(u.object)); }
    bool stop_declared() override { return stop_present; }
    void* make_move(const anvil_game::CommandUnit& u, int32_t province, bool clear_previous) override {
        return make("move " + hex(u.object) + " " + std::to_string(province) + (clear_previous ? "" : " queue"));
    }
    std::vector<int32_t> illegal;  // provinces the fake's IsValid refuses
    std::vector<std::string> invalid;  // commands it refuses, by their text
    int32_t province_limit = 4942;  // as vanilla's map: ids 1 .. 4941
    bool province_exists(int32_t province) override { return province > 0 && province < province_limit; }
    // Map areas by province (0: none), and the areas the game says no to.
    std::map<int32_t, uintptr_t> areas;
    std::vector<uintptr_t> refused_areas;
    std::vector<std::string> toggled;  // "siege|suppress <unit> <area>"
    AnvilResult area_of(int32_t province, uintptr_t& area) override {
        const auto it = areas.find(province);
        if (it == areas.end() || it->second == 0) return ANVIL_ERROR_NOT_FOUND;
        area = it->second;
        return ANVIL_OK;
    }
    bool toggle_area(uint32_t type, const anvil_game::CommandUnit& u, uintptr_t area) override {
        toggled.push_back(std::string(type == ANVIL_GAME_COMMAND_SIEGE_AREA ? "siege " : "suppress ") + hex(u.object) +
                          " " + hex(area));
        for (const uintptr_t a : refused_areas) {
            if (a == area) return false;
        }
        return true;
    }
    bool valid(void* command) override {
        const std::string& what = made[reinterpret_cast<uintptr_t>(command) - 1];
        if (std::find(invalid.begin(), invalid.end(), what) != invalid.end()) return false;
        for (const int32_t p : illegal) {
            if (what.find(" " + std::to_string(p)) != std::string::npos) return false;
        }
        return true;
    }
    // The region lists by fleet id and intent, as exploration_regions() reads them;
    // regions_present false: the build lacks that read; region_answer: what the read answers.
    std::map<std::pair<uint64_t, int32_t>, std::vector<int32_t>> regions;
    bool regions_present = true;
    AnvilResult region_answer = ANVIL_OK;
    std::vector<uint64_t> region_reads;  // the fleets read, in order
    bool regions_declared() override { return regions_present; }
    AnvilResult exploration_regions(const anvil_game::CommandUnit& u, int32_t explore,
                                    std::vector<int32_t>& out) override {
        region_reads.push_back(u.id);
        if (region_answer != ANVIL_OK) return region_answer;
        out = regions[{u.id, explore}];
        return ANVIL_OK;
    }
};

// The game's side of anvil-game.commands in FakeEu4: its functions are
// overwritten with jumps here once the symbols verified. A command is 0x80
// bytes of the test's heap; slot 0 of its vtable frees it.
struct GameCommandsLog {
    std::vector<std::string> calls;  // "new 68", "drill <unit> 36", "split <unit> 2", "merge <units> (n)", "post <session>", "free 1"
    std::vector<void*> posted;
    bool allowed = true;  // what the stand-in of command_post answers
};
GameCommandsLog g_game_commands;
std::string pointer_text(const void* p) {
    char text[24];
    std::snprintf(text, sizeof text, "%p", p);
    return text;
}
void* fake_command_free(void* command, unsigned flags) {
    g_game_commands.calls.push_back("free " + std::to_string(flags));
    std::free(command);
    return command;
}
// Slot 8 (+0x40): the command's IsValid, as a move or a stop is asked before it is posted.
bool g_command_valid = true;
bool fake_command_is_valid(void*) {
    g_game_commands.calls.push_back("valid");
    return g_command_valid;
}
uintptr_t g_command_vtable[9] = {reinterpret_cast<uintptr_t>(&fake_command_free), 0, 0, 0, 0, 0, 0, 0,
                                 reinterpret_cast<uintptr_t>(&fake_command_is_valid)};
void* fake_command_new(size_t size) {
    char text[16];
    std::snprintf(text, sizeof text, "new %zx", size);
    g_game_commands.calls.push_back(text);
    void* p = std::calloc(1, 0x80);
    const uintptr_t vtable = reinterpret_cast<uintptr_t>(g_command_vtable);
    std::memcpy(p, &vtable, sizeof vtable);
    return p;
}
// anvil-game.primitives: stand-ins of the game's operator new and delete (command_new,
// memory_free), its std::string assign and clear (MSVC's layout) and the console's
// dispatcher, which answers "help", "echo <words>" and nothing else.
struct FakePrimitives {
    static inline int news = 0, deletes = 0, assigns = 0, clears = 0;
    static inline bool fault = false, bad_answer = false;
    static inline std::string line;  // the last line the dispatcher read, its tokens joined by spaces
    static inline void* manager = nullptr;
};
void* fake_operator_new(uint64_t size) {
    ++FakePrimitives::news;
    return std::malloc(size);
}
void fake_operator_delete(void* memory) {
    if (memory != nullptr) ++FakePrimitives::deletes;
    std::free(memory);
}
AnvilGameString* fake_string_assign(AnvilGameString* text, const char* chars, uint64_t count) {
    ++FakePrimitives::assigns;
    char* old = text->capacity >= 16 ? text->text.pointer : nullptr;
    if (count < 16) {
        char copy[16];
        std::memcpy(copy, chars, count);  // chars may lie in the old text
        std::memcpy(text->text.buffer, copy, count);
        text->text.buffer[count] = '\0';
        text->capacity = 15;
    } else {
        char* p = static_cast<char*>(std::malloc(count + 1));
        std::memcpy(p, chars, count);
        p[count] = '\0';
        text->text.pointer = p;
        text->capacity = count;
    }
    text->length = count;
    std::free(old);
    return text;
}
void fake_string_clear(AnvilGameString* text) {
    ++FakePrimitives::clears;
    if (text->capacity >= 16) std::free(text->text.pointer);
    text->text.buffer[0] = '\0';
    text->length = 0;
    text->capacity = 15;
}
struct FakeConsoleResult {
    uint8_t success;
    uint8_t padding[7];
    AnvilGameString text;
};
struct FakeTokens {
    const AnvilGameString* begin;
    const AnvilGameString* end;
    const AnvilGameString* capacity_end;
};
std::string fake_text(const AnvilGameString& s) {
    return std::string(s.capacity >= 16 ? s.text.pointer : s.text.buffer, static_cast<size_t>(s.length));
}
void* fake_console_dispatch(void* manager, FakeConsoleResult* result, const FakeTokens* tokens) {
    if (FakePrimitives::fault) *reinterpret_cast<volatile int*>(static_cast<uintptr_t>(8)) = 0;
    if (FakePrimitives::bad_answer) {
        std::memset(result, 0, sizeof *result);
        result->text.length = 99;  // longer than its capacity: not a string
        return result;
    }
    std::vector<std::string> words;
    for (const AnvilGameString* t = tokens->begin; t != tokens->end; ++t) words.push_back(fake_text(*t));
    FakePrimitives::line.clear();
    for (const std::string& w : words) FakePrimitives::line += (FakePrimitives::line.empty() ? "" : " ") + w;
    std::memset(result, 0, sizeof *result);
    result->text.capacity = 15;
    std::string answer;
    if (manager != FakePrimitives::manager) {
        answer = "wrong manager";
    } else if (words[0] == "help") {
        result->success = 1;
        answer = "\xA7GCommands\xA7!: help, echo";  // the game's colour codes
    } else if (words[0] == "echo") {
        result->success = 1;
        answer = FakePrimitives::line.substr(5);
    } else {
        answer = "Unknown command: " + words[0];
    }
    fake_string_assign(&result->text, answer.data(), answer.size());
    --FakePrimitives::assigns;  // the answer is the game's own, not one of the tokens
    return result;
}

void* fake_drill_command(void* command, const void* unit, uint8_t reason) {
    char text[64];
    std::snprintf(text, sizeof text, "drill %s %x", pointer_text(unit).c_str(), reason);
    g_game_commands.calls.push_back(text);
    return command;
}
void* fake_split_command(void* command, const void* unit, int32_t count) {
    g_game_commands.calls.push_back("split " + pointer_text(unit) + " " + std::to_string(count));
    return command;
}
// It walks the list as the merge command's constructor does: head, count, a node's unit and next.
void* fake_merge_command(void* command, const void* list) {
    std::string text = "merge";
    const auto* bytes = static_cast<const uint8_t*>(list);
    int32_t count = 0;
    std::memcpy(&count, bytes + 0x10, sizeof count);
    uintptr_t node = 0;
    std::memcpy(&node, bytes, sizeof node);
    for (int i = 0; i < count && node != 0; ++i) {
        uintptr_t unit = 0;
        std::memcpy(&unit, reinterpret_cast<const void*>(node), sizeof unit);
        text += " " + pointer_text(reinterpret_cast<const void*>(unit));
        std::memcpy(&node, reinterpret_cast<const void*>(node + 0x10), sizeof node);
    }
    g_game_commands.calls.push_back(text + " (" + std::to_string(count) + ")");
    return command;
}
// stop_mission_command (0xD6CD30), the default constructor: no unit, reason 1.
void* fake_stop_command(void* command) {
    g_game_commands.calls.push_back("stop");
    auto* bytes = static_cast<uint8_t*>(command);
    std::memset(bytes + 0x50, 0, 0x20);
    bytes[0x60] = 1;
    return command;
}
bool fake_command_post(void* session, void* command) {
    g_game_commands.calls.push_back("post " + pointer_text(session));
    if (!g_game_commands.allowed) return false;
    g_game_commands.posted.push_back(command);
    return true;
}

// The stand-in of option_selected (0x10BC2D0): what the button does, as far as the service sees it.
void fake_option_selected(void* window, int32_t option) {
    g_game_commands.calls.push_back("option " + pointer_text(window) + " " + std::to_string(option));
    static_cast<uint8_t*>(window)[0x124] = 0;
}

// What the world window's case hands to a captureless frame body.
void* g_set_session_address = nullptr;
void* g_window_root = nullptr;
void* g_window_session = nullptr;

// anvil.control's plugin_of, for one gameplay plugin and for anvil-script.
AnvilPlugin* g_command_caller = nullptr;
AnvilPlugin* g_script_plugin = nullptr;
int g_command_caller_suspended = 0;
int fake_plugin_of(const AnvilPlugin* plugin, AnvilControlPlugin* out) {
    if (plugin != nullptr && plugin == g_script_plugin) {
        out->id = "anvil-script";
        return 1;
    }
    if (plugin == nullptr || plugin != g_command_caller) return 0;
    out->affects_gameplay = 1;
    out->suspended = g_command_caller_suspended;
    return 1;
}

}  // namespace

anvil_test::Sequence main_sequence(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: anvil_game_tests <plugins folder>\n");
        co_return 2;
    }
    const std::filesystem::path plugins_dir = std::filesystem::absolute(argv[1]);

    co_yield "anvil-game: the session tracker";
    anvil_test::guarded([] {
        anvil_game::SessionTracker t;
        anvil_game::SessionView none;
        CHECK((t.update(none).count == 0 && !t.active()));
        anvil_game::SessionView a;
        a.running = true;
        a.session = 0x1000;
        auto c = t.update(a);
        CHECK((c.count == 1 && c.items[0].change == ANVIL_GAME_SESSION_STARTED && c.items[0].number == 1 &&
              c.items[0].size == sizeof(AnvilGameSession) && t.active()));
        CHECK(t.update(a).count == 0);
        // A read that faulted says nothing: the session goes on.
        anvil_game::SessionView fault;
        fault.readable = false;
        CHECK((t.update(fault).count == 0 && t.active()));
        // Another save loaded from the game: the old session ends, the new one starts.
        anvil_game::SessionView b = a;
        b.session = 0x2000;
        b.ironman = true;
        c = t.update(b);
        CHECK((c.count == 2 && c.items[0].change == ANVIL_GAME_SESSION_ENDED && c.items[0].number == 1 &&
              c.items[0].ironman == 0 && c.items[1].change == ANVIL_GAME_SESSION_STARTED && c.items[1].number == 2 &&
              c.items[1].ironman == 1));
        // A mode that changes within the same session object counts as a new session.
        anvil_game::SessionView b_mp = b;
        b_mp.multiplayer = true;
        c = t.update(b_mp);
        CHECK((c.count == 2 && c.items[1].multiplayer == 1 && c.items[1].number == 3));
        // A save loaded from the game menu: the game puts the same session object
        // back into the root, with the same flags; only the install count tells.
        anvil_game::SessionView reloaded = b_mp;
        reloaded.installs = b_mp.installs + 1;
        c = t.update(reloaded);
        CHECK((c.count == 2 && c.items[0].change == ANVIL_GAME_SESSION_ENDED && c.items[0].number == 3 &&
              c.items[1].change == ANVIL_GAME_SESSION_STARTED && c.items[1].number == 4 && c.items[1].ironman == 1 &&
              c.items[1].multiplayer == 1));
        CHECK(t.update(reloaded).count == 0);
        c = t.update(none);
        CHECK((c.count == 1 && c.items[0].change == ANVIL_GAME_SESSION_ENDED && c.items[0].ironman == 1 &&
              c.items[0].multiplayer == 1 && !t.active()));
    });

    co_yield "anvil-game: the pending tracker";
    anvil_test::guarded([] {
        using anvil_game::PendingKey;
        anvil_game::PendingTracker t;
        const PendingKey a{1, 0x100, 0x200}, b{2, 0x100, 0x300}, ai{3, 0x400, 0x500};
        const AnvilGameTag rus{"RUS"}, tur{"TUR"};
        CHECK(!t.counts(a));
        // A session's first list counts whole, and the player's first call is a baseline.
        t.see(1, {a});
        CHECK(t.counts(a));
        CHECK(t.player(1, rus, {a}).added.empty());
        // A new entry counts at the next frame; an AI's that leaves at once never.
        t.see(1, {a, b, ai});
        CHECK((t.counts(a) && !t.counts(b) && !t.counts(ai)));
        CHECK(t.player(1, rus, {a}).added.empty());
        t.see(1, {a, b});
        CHECK((t.counts(b) && !t.counts(ai)));
        auto c = t.player(1, rus, {a, b});
        CHECK((c.added.size() == 1 && c.added[0] == b && c.removed.empty()));
        // An id given again to another entry is a new entry.
        const PendingKey b2{2, 0x100, 0x600};
        t.see(1, {a, b2});
        CHECK(!t.counts(b2));
        c = t.player(1, rus, {a});
        CHECK((c.removed.size() == 1 && c.removed[0] == b && c.added.empty()));
        // Another country of the player, or another session: a new baseline.
        CHECK(t.player(1, tur, {}).removed.empty());
        t.see(2, {b2});
        CHECK((t.counts(b2) && !t.counts(a)));
        CHECK(t.player(2, tur, {b2}).added.empty());
        t.forget();
        CHECK(!t.counts(b2));
    });

    co_yield "anvil-game: dates decode as the game counts them";
    anvil_test::guarded([] {
        const auto is = [](int32_t raw, int32_t year, uint32_t month, uint32_t day) {
            const AnvilGameDate d = anvil_game::decode_date(raw);
            return d.size == sizeof(AnvilGameDate) && d.year == year && d.month == month && d.day == day &&
                   d.session == 0;
        };
        constexpr int32_t kDay = 24;
        constexpr int32_t k1444 = 43'800'000 + 1444 * 365 * kDay;  // 1 January 1444, hour 0
        CHECK(is(k1444, 1444, 1, 1));
        CHECK(is(k1444 + 314 * kDay, 1444, 11, 11));
        CHECK(is(k1444 + 59 * kDay, 1444, 3, 1));  // no 29 February
        CHECK((is(k1444 + 364 * kDay + 23, 1444, 12, 31) && is(k1444 + 365 * kDay, 1445, 1, 1)));
        CHECK(is(58'860'240, 1719, 3, 17));
        CHECK((is(anvil_game::kUnsetDate, 1, 1, 1) && is(0, -5000, 1, 1) && is(-1, -5001, 12, 31)));
    });

    co_yield "anvil-game: the date's events";
    anvil_test::guarded([] {
        constexpr int32_t kDay = 24;
        constexpr int32_t k31Jan = 43'800'000 + 1719 * 365 * kDay + 30 * kDay;
        const auto kinds = [](const anvil_game::DateEvents& e) {
            return std::string(e.day ? "d" : "") + (e.month ? "m" : "") + (e.year ? "y" : "");
        };
        anvil_game::DateTracker t;
        CHECK(kinds(t.update(true, 1, k31Jan)).empty());      // the first date of a session
        CHECK(kinds(t.update(true, 1, k31Jan)).empty());      // a frame without a new day
        CHECK(kinds(t.update(true, 1, k31Jan + 5)).empty());  // hours are not days
        const auto day = t.update(true, 1, k31Jan + kDay);    // 1 February
        CHECK((kinds(day) == "dm" && day.change.days == 1 && day.change.size == sizeof(AnvilGameDateChange) &&
              day.change.date.month == 2 && day.change.date.day == 1 && day.change.date.session == 1 &&
              day.change.previous.month == 1 && day.change.previous.day == 31 && day.change.previous.session == 1));
        CHECK(kinds(t.update(true, 1, k31Jan + 2 * kDay)) == "d");
        // Three days in one frame, across a year.
        CHECK(kinds(t.update(true, 1, k31Jan + 334 * kDay)) == "dm");  // 31 December
        const auto year = t.update(true, 1, k31Jan + 337 * kDay);      // 3 January
        CHECK((kinds(year) == "dmy" && year.change.days == 3 && year.change.date.year == 1720));
        // A date that goes back, a new session, leaving: only a new baseline.
        CHECK(kinds(t.update(true, 1, k31Jan)).empty());
        CHECK(kinds(t.update(true, 1, k31Jan + kDay)) == "dm");
        CHECK(kinds(t.update(true, 2, k31Jan + 100 * kDay)).empty());
        CHECK(kinds(t.update(false, 0, 0)).empty());
        CHECK(kinds(t.update(true, 2, k31Jan + 101 * kDay)).empty());
    });

    co_yield "anvil-game: text and tags of the world";
    anvil_test::guarded([] {
        using anvil_game::game_text_to_utf8;
        CHECK(game_text_to_utf8("Moskva") == "Moskva");
        CHECK(game_text_to_utf8("S\xE3o") == "S\xC3\xA3o");                       // Windows-1252
        CHECK(game_text_to_utf8("\x80") == "\xE2\x82\xAC");                       // the euro sign
        CHECK(game_text_to_utf8("\xA7Ygold\xA7!") == "gold");                      // colour codes
        CHECK(game_text_to_utf8("\xE5\x8C\x97\xE4\xBA\xAC") == "\xE5\x8C\x97\xE4\xBA\xAC");  // UTF-8 stays
        CHECK(game_text_to_utf8("\xED\xA0\x80") != "\xED\xA0\x80");              // a surrogate is not UTF-8
        CHECK((anvil_game::fit_utf8("abc", 4) == 3 && anvil_game::fit_utf8("abc", 3) == 2 &&
              anvil_game::fit_utf8("abc", 1) == 0 && anvil_game::fit_utf8("abc", 0) == 0));
        CHECK(anvil_game::fit_utf8("\xE5\x8C\x97\xE4\xBA\xAC", 5) == 3);  // never half a character
        CHECK((anvil_game::tag_bucket("RUS", 0x3F) == (('R' + 'U' + 'S') & 0x3Fu) &&
              anvil_game::tag_bucket("rus", 0x3F) == anvil_game::tag_bucket("RUS", 0x3F)));
    });

    co_yield "anvil-game: the wars' changes";
    anvil_test::guarded([] {
        const auto war = [](uint64_t id, const char* name) {
            anvil_game::WarSeen w;
            w.id = id;
            w.name = name;
            return w;
        };
        anvil_game::OosTracker oos;
        CHECK((!oos.update(false, 0, 3).changed && oos.flags() == 0));  // no session
        CHECK(!oos.update(true, 1, 0).changed);
        const auto detected = oos.update(true, 1, ANVIL_GAME_OOS_DETECTED);
        CHECK((detected.changed && detected.event.size == sizeof(AnvilGameOosChange) &&
              detected.event.flags == ANVIL_GAME_OOS_DETECTED && detected.event.previous == 0 && detected.event.session == 1));
        CHECK(!oos.update(true, 1, ANVIL_GAME_OOS_DETECTED).changed);  // once per change
        const auto next = oos.update(true, 2, ANVIL_GAME_OOS_DETECTED);  // a new session starts from 0
        CHECK((next.changed && next.event.previous == 0 && next.event.session == 2));
        CHECK(!oos.update(true, 2, ANVIL_GAME_OOS_DETECTED).changed);
        CHECK((!oos.update(false, 0, 0).changed && oos.flags() == 0));  // its end says nothing

        anvil_game::WarTracker t;
        CHECK(t.find(1, 1) == nullptr);
        auto c = t.update(1, {war(1, "a")});  // the baseline
        CHECK((c.started.empty() && c.ended.empty() && t.find(1, 1) != nullptr && t.find(2, 1) == nullptr));
        c = t.update(1, {war(1, "a"), war(2, "b")});
        CHECK((c.started.size() == 1 && c.started[0].name == "b" && c.ended.empty()));
        c = t.update(1, {war(2, "b")});
        CHECK((c.ended.size() == 1 && c.ended[0].name == "a" && c.started.empty()));
        c = t.update(2, {war(3, "c")});  // another session: a new baseline
        CHECK((c.started.empty() && c.ended.empty()));

        anvil_game::OwnerTracker owners;
        CHECK((!owners.known(1) && owners.update(1, {0, 10, 20, 30}).empty() && owners.known(1)));  // the baseline
        auto changed = owners.update(1, {0, 10, 21, 30});
        CHECK((changed.size() == 1 && changed[0].province == 2 && changed[0].owner == 21 && changed[0].previous == 20));
        CHECK(owners.update(1, {0, 10, 21, 30}).empty());
        CHECK(owners.update(1, {0, 10, 21, 30, 40}).empty());  // another length: a new baseline
        changed = owners.update(1, {0, 11, 21, 30, 41});
        CHECK((changed.size() == 2 && changed[0].province == 1 && changed[1].province == 4));
        CHECK((owners.update(2, {0, 12, 22, 32, 42}).empty() && owners.known(2) && !owners.known(1)));  // another session
    });

    co_yield "anvil-game: a new war at a reused address (anvil#538)";
    anvil_test::guarded([] {
        const auto tag = [](const char* text) {
            AnvilGameTag t{};
            std::memcpy(t.text, text, 3);
            return t;
        };
        const auto war = [&](uint64_t id, std::int32_t start, const char* attacker, const char* defender,
                             const char* name) {
            anvil_game::WarSeen w;
            w.id = id;
            w.start = start;
            w.attacker = tag(attacker);
            w.defender = tag(defender);
            w.name = name;
            return w;
        };
        const std::int32_t day = 24;
        const std::int32_t start = anvil_game::kUnsetDate + 1718 * 365 * day;
        anvil_game::WarTracker t;
        auto c = t.update(1, {war(0x1000, start, "RUS", "SWE", "old")});  // the baseline
        CHECK((c.started.empty() && c.ended.empty()));
        c = t.update(1, {war(0x1000, start, "RUS", "SWE", "old")});  // the same war the next day
        CHECK((c.started.empty() && c.ended.empty()));

        // The same address and sides, another start date: the old war ended, a new one started.
        c = t.update(1, {war(0x1000, start + 30 * day, "RUS", "SWE", "new")});
        CHECK((c.ended.size() == 1 && c.ended[0].name == "old" && c.ended[0].start == start));
        CHECK((c.started.size() == 1 && c.started[0].name == "new" && c.started[0].id == 0x1000));

        // The same address and start date, another attacker; then another defender.
        c = t.update(1, {war(0x1000, start + 30 * day, "POL", "SWE", "attacker")});
        CHECK((c.ended.size() == 1 && c.ended[0].name == "new" && c.started.size() == 1 &&
              c.started[0].name == "attacker"));
        c = t.update(1, {war(0x1000, start + 30 * day, "POL", "DAN", "defender")});
        CHECK((c.ended.size() == 1 && c.ended[0].name == "attacker" && c.started.size() == 1 &&
              c.started[0].name == "defender"));

        // Only the name changed: the same war, nothing reported.
        c = t.update(1, {war(0x1000, start + 30 * day, "POL", "DAN", "renamed")});
        CHECK((c.started.empty() && c.ended.empty()));

        const anvil_game::WarSeen a = war(0x1000, start, "RUS", "SWE", "a");
        CHECK(anvil_game::same_war(a, war(0x1000, start, "RUS", "SWE", "b")));
        CHECK(!anvil_game::same_war(a, war(0x2000, start, "RUS", "SWE", "a")));
        CHECK(!anvil_game::same_war(a, war(0x1000, start + day, "RUS", "SWE", "a")));
        CHECK(!anvil_game::same_war(a, war(0x1000, start, "SWE", "SWE", "a")));
        CHECK(!anvil_game::same_war(a, war(0x1000, start, "RUS", "RUS", "a")));
    });

    co_yield "anvil-game: the crash note names a province ID past the map and an idea loop on the stack";
    anvil_test::guarded([] {
        namespace ch = anvil_game::crash_hints;
        constexpr std::uint32_t kSize = 0x2E10;
        constexpr std::int64_t kCount = 4942;  // vanilla: provinces 1 to 4941
        const std::uintptr_t array = 0x46300000020;  // never read: only the address is compared
        const std::uintptr_t begin = 0x10000;
        const std::uintptr_t end = begin + kCount * 8;
        std::memcpy(g_note_root + 0x100, &begin, 8);
        std::memcpy(g_note_root + 0x108, &end, 8);
        std::memcpy(g_note_root + 0x200, &array, 8);
        g_note_global = reinterpret_cast<std::uintptr_t>(g_note_root);
        ch::ProvinceLayout l;
        l.root = reinterpret_cast<std::uintptr_t>(&g_note_global);
        l.provinces = 0x100;
        l.provinces_end = 0x108;
        l.pointer_shift = 3;
        l.province_array = 0x200;
        l.province_size = kSize;
        char out[4096];
        const auto note = [&](const ch::Crash& c, std::uintptr_t base = 0, std::uintptr_t idea = 0) {
            return std::string(out, ch::write_note(l, base, idea, c, &note_test_read, out, sizeof out));
        };
        ch::Crash c;
        c.access_violation = true;
        // anvil#426: owns = 5075 reads the owner at +0x468 of an entry past the map.
        c.address = array + 5075 * kSize + 0x468;
        std::string text = note(c);
        CHECK(text.find("The game read 0x46303912BB8, where the entry of province 5075 would be (0x468 into it), "
                        "but this map has provinces 1 to 4941.\n") == 0);
        CHECK((text.find("(such as owns = 5075)") != std::string::npos && text.find("anvil#426") != std::string::npos));
        CHECK(text.back() == '\n');
        c.write = true;
        CHECK(note(c).find("The game wrote to 0x") == 0);
        c.write = false;
        // The first entry past the map, and one before the array (a negative ID).
        CHECK(ch::province_entry(array, kCount, kSize, array + kCount * kSize).id == kCount);
        const ch::ProvinceEntry before = ch::province_entry(array, kCount, kSize, array - 8);
        CHECK((before.found && before.id == -1 && before.offset == kSize - 8));
        CHECK(ch::province_entry(array, kCount, kSize, array - ch::kReach * kSize).id == -ch::kReach);
        // Inside the map, or farther than kReach entries: nothing.
        for (const std::uintptr_t a : {array + 100 * kSize + 8, array + 0x10, array + (kCount + ch::kReach) * kSize,
                                       array - ch::kReach * kSize - 1, std::uintptr_t{0x10}}) {
            c.address = a;
            CHECK((!ch::province_entry(array, kCount, kSize, a).found && note(c).empty()));
        }
        // Not an access violation, or no game root yet: nothing.
        c.address = array + 5075 * kSize;
        c.access_violation = false;
        CHECK(note(c).empty());
        c.access_violation = true;
        g_note_global = 0;
        CHECK(note(c).empty());
        g_note_global = reinterpret_cast<std::uintptr_t>(g_note_root);
        // A cut note stays within its buffer.
        CHECK(ch::write_note(l, 0, 0, c, &note_test_read, out, 10) == 10);

        // A DEP fault ran code there.
        c.execute = true;
        CHECK(note(c).find("The game ran code at 0x") == 0);
        c.execute = false;

        // From an older core, the idea loop's return address anywhere on the
        // stack, here a buffer standing in for it.
        const std::uintptr_t base = 0x7FF600000000, idea = base + 0x930FE4;
        std::vector<std::uintptr_t> stack(3000, 0);
        stack[2500] = idea;
        ch::Crash s;
        s.access_violation = true;
        s.address = 0x10;
        s.rsp = reinterpret_cast<std::uintptr_t>(stack.data()) + 3;  // rounded down to 8
        s.stack_high = reinterpret_cast<std::uintptr_t>(stack.data() + stack.size());
        text = note(s, base, idea);
        CHECK(text.find("The stack holds a return address of the loop that adds up a country's idea modifiers "
                        "(eu4.exe+0x930FE4, CalcTechAndIdeaModifiers), maybe left over from an earlier call.\n") == 0);
        CHECK(text.find("active_idea_groups") != std::string::npos);
        stack[2500] = 0;
        CHECK(note(s, base, idea).empty());
        // Below rsp it does not count, and an unknown address looks for nothing.
        stack[0] = idea;
        s.rsp = reinterpret_cast<std::uintptr_t>(stack.data() + 1);
        CHECK(note(s, base, idea).empty());
        stack[1] = idea;
        CHECK((note(s, base, 0).empty() && !note(s, base, idea).empty()));

        // anvil#603: with the core's unwound frames, a copy left on the stack
        // by an earlier call does not count; a frame does.
        std::uintptr_t frames[] = {base + 0x100000, base + 0x200000, base + 0x300000};
        s.frames_known = true;
        s.frames = frames;
        s.frame_count = 3;
        CHECK(note(s, base, idea).empty());
        frames[1] = idea;
        CHECK(note(s, base, idea).find("The crashed call came from the loop that adds up a country's idea modifiers "
                                       "(eu4.exe+0x930FE4, CalcTechAndIdeaModifiers).\n") == 0);
        s.frame_count = 1;  // the walk ended before it
        CHECK(note(s, base, idea).empty());
        s.frames = nullptr;
        s.frame_count = 0;
        CHECK(note(s, base, idea).empty());
        // The loop's own read of an idea past the group's end: rip is in the loop.
        for (const std::uintptr_t rip : {idea - ch::kIdeaLoopCall, idea - 9, idea - 1}) {
            s.rip = rip;
            CHECK(note(s, base, idea).find("The crash is in the loop that adds up a country's idea modifiers "
                                           "(eu4.exe+0x930FE4, CalcTechAndIdeaModifiers).\n") == 0);
        }
        s.rip = idea;
        CHECK(note(s, base, idea).empty());
        s.rip = idea - 1;
        CHECK(note(s, base, 0).empty());

        // The crash as each core's scope gives it: 1.25 the stack, 1.26 the
        // exception, 1.27 the frames, each read only when the size covers it.
        CONTEXT context{};
        context.Rip = base + 0x100000;
        context.Rsp = reinterpret_cast<std::uintptr_t>(stack.data() + 1);
        EXCEPTION_RECORD record{};
        record.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
        record.NumberParameters = 2;
        record.ExceptionInformation[0] = 8;
        record.ExceptionInformation[1] = 0x10;
        std::uintptr_t unwound[] = {base + 0x100000, base + 0x200000};
        AnvilControlCrashScope scope{sizeof(AnvilControlCrashScope), &context, 0, s.stack_high, &record, unwound, 2};
        ch::Crash got;
        CHECK((ch::crash_from_scope(&scope, got) && got.rip == context.Rip && got.rsp == context.Rsp &&
              got.stack_high == s.stack_high && got.access_violation && got.execute && !got.write &&
              got.address == 0x10 && got.frames_known && got.frames == unwound && got.frame_count == 2));
        // stack[1] still holds a copy of the loop's return address: with the frames it does not count.
        CHECK(note(got, base, idea).empty());
        scope.size = offsetof(AnvilControlCrashScope, frames);  // 1.26
        CHECK((ch::crash_from_scope(&scope, got) && got.access_violation && !got.frames_known));
        CHECK(note(got, base, idea).find("maybe left over from an earlier call") != std::string::npos);
        scope.size = offsetof(AnvilControlCrashScope, exception);  // 1.25
        CHECK((ch::crash_from_scope(&scope, got) && !got.access_violation && got.rsp == context.Rsp));
        scope.size = offsetof(AnvilControlCrashScope, stack_high);  // too short
        CHECK(!ch::crash_from_scope(&scope, got));
        scope.size = sizeof(AnvilControlCrashScope);
        scope.context = nullptr;
        CHECK((!ch::crash_from_scope(&scope, got) && !ch::crash_from_scope(nullptr, got)));
        scope.context = &context;
        scope.frames = nullptr;  // a core with no frames to give
        CHECK((ch::crash_from_scope(&scope, got) && got.frames_known && got.frame_count == 0));
    });

    co_yield "anvil-game: the work queue";
    anvil_test::guarded([] {
        anvil_game::WorkQueue q;
        static std::vector<int> ran;
        ran.clear();
        static anvil_game::WorkQueue* queue = &q;
        q.push([](void* c) { ran.push_back(static_cast<int>(reinterpret_cast<intptr_t>(c))); }, reinterpret_cast<void*>(1));
        // Work queued by work waits for the next run.
        q.push([](void*) {
            ran.push_back(2);
            queue->push([](void*) { ran.push_back(3); }, nullptr);
        }, nullptr);
        CHECK((q.pending() == 2 && q.run() == 2 && (ran == std::vector<int>{1, 2}) && q.pending() == 1));
        CHECK((q.run() == 1 && (ran == std::vector<int>{1, 2, 3}) && q.run() == 0));

        // An item that throws: the others still run, each once, and none of
        // them runs again after the next push.
        ran.clear();
        q.push([](void*) { ran.push_back(4); }, nullptr);
        q.push([](void*) { throw std::runtime_error("a plugin's work item"); }, nullptr);
        q.push([](void*) { ran.push_back(5); }, nullptr);
        std::size_t failed = 0;
        CHECK((q.run(&failed) == 3 && failed == 1 && (ran == std::vector<int>{4, 5})));
        q.push([](void*) { ran.push_back(6); }, nullptr);
        CHECK((q.pending() == 1 && q.run(&failed) == 1 && failed == 0 && (ran == std::vector<int>{4, 5, 6})));
        CHECK(q.run() == 0);
    });

    co_yield "anvil-game: the restart's rules (ADR 0012)";
    anvil_test::guarded([] {
        using anvil_game::RestartAction;
        using anvil_game::RestartState;
        constexpr uint32_t kClose = ANVIL_GAME_RESTART_CLOSE_CAMPAIGN;
        RestartState menu;
        menu.ready = menu.front_end = menu.main_menu = true;
        RestartState campaign;
        campaign.ready = campaign.session = true;
        campaign.number = 4;
        RestartState multiplayer = campaign;
        multiplayer.multiplayer = true;
        RestartState loading;  // neither a session nor the front end
        loading.ready = true;

        // At the call.
        CHECK((anvil_game::check_restart(menu, 0) == ANVIL_OK && anvil_game::check_restart(menu, kClose) == ANVIL_OK));
        CHECK(anvil_game::check_restart(RestartState{}, 0) == ANVIL_ERROR_WRONG_PHASE);
        CHECK(anvil_game::check_restart(campaign, 0) == ANVIL_ERROR_WRONG_PHASE);
        CHECK(anvil_game::check_restart(campaign, kClose) == ANVIL_OK);
        CHECK(anvil_game::check_restart(multiplayer, kClose) == ANVIL_ERROR_WRONG_PHASE);
        CHECK(anvil_game::check_restart(menu, 0x2) == ANVIL_ERROR_INVALID_ARGUMENT);

        // The front end: the flags in the first frame.
        anvil_game::RestartRequests r;
        CHECK((!r.busy() && r.step(menu, 0).action == RestartAction::None));
        r.ask(0, "overlay");
        CHECK(r.busy());
        auto step = r.step(menu, 0);
        CHECK((step.action == RestartAction::ApplicationFlags && step.caller == "overlay" && !r.busy()));
        RestartState setup = menu;  // the nation selection
        setup.main_menu = false;
        r.ask(0, "overlay");
        CHECK(r.step(setup, 0).action == RestartAction::ApplicationFlags);

        // Checked again in the frame it acts in: a campaign that started meanwhile is not closed.
        r.ask(0, "overlay");
        step = r.step(campaign, 0);
        CHECK((step.action == RestartAction::Dropped && !r.busy()));
        r.ask(kClose, "overlay");
        CHECK(r.step(multiplayer, 0).action == RestartAction::Dropped);
        r.ask(kClose, "overlay");
        CHECK(r.step(RestartState{}, 0).action == RestartAction::Dropped);

        // A campaign: the game's Exit to Menu, then nothing while it runs.
        r.ask(kClose, "overlay");
        CHECK((r.step(campaign, 0).action == RestartAction::Resign && r.busy()));
        CHECK(r.step(campaign, 0).action == RestartAction::None);
        // A later call while it is under way changes nothing.
        r.ask(0, "other");
        // With a plugin that returns to the menu: the flags after 30 frames of the main menu.
        CHECK(r.step(loading, 1000).action == RestartAction::None);
        for (uint32_t i = 1; i < anvil_game::kRestartMenuFrames; ++i) CHECK(r.step(menu, 1000).action == RestartAction::None);
        step = r.step(menu, 1000);
        CHECK((step.action == RestartAction::ApplicationFlags && step.caller == "overlay" && !r.busy()));

        // A frame off the main menu starts the count again.
        r.ask(kClose, "overlay");
        CHECK(r.step(campaign, 0).action == RestartAction::Resign);
        for (uint32_t i = 0; i < 10; ++i) r.step(menu, 0);
        r.step(loading, 0);
        uint32_t frames = 0;
        while (r.step(menu, 0).action == RestartAction::None) ++frames;
        CHECK(frames == anvil_game::kRestartMenuFrames - 1);

        // The game does not leave the campaign: the flag is taken back.
        r.ask(kClose, "overlay");
        CHECK(r.step(campaign, 0).action == RestartAction::Resign);
        for (uint32_t i = 0; i < anvil_game::kRestartResignFrames; ++i) CHECK(r.step(campaign, 0).action == RestartAction::None);
        CHECK((r.step(campaign, 0).action == RestartAction::ClearResign && !r.busy()));

        // Another session, a session before the menu, no menu in time: dropped.
        RestartState other = campaign;
        other.number = 5;
        r.ask(kClose, "overlay");
        r.step(campaign, 0);
        CHECK(r.step(other, 0).action == RestartAction::Dropped);
        r.ask(kClose, "overlay");
        r.step(campaign, 0);
        r.step(loading, 0);
        CHECK(r.step(other, 0).action == RestartAction::Dropped);
        r.ask(kClose, "overlay");
        r.step(campaign, 0);
        r.step(loading, 5000);
        CHECK(r.step(menu, 5000 + anvil_game::kRestartMenuMs + 1).action == RestartAction::Dropped);

        // Neither a session nor the front end for too long.
        r.ask(0, "overlay");
        for (uint32_t i = 0; i < anvil_game::kRestartWaitFrames; ++i) CHECK(r.step(loading, 0).action == RestartAction::None);
        CHECK(r.step(loading, 0).action == RestartAction::Dropped);

        r.ask(0, "overlay");
        r.cancel();
        CHECK(!r.busy());
    });

    co_yield "anvil-game.commands: the rules, with a fake game";
    anvil_test::guarded([] {
        FakeCommands game;
        anvil_game::CommandPoster poster;
        const auto* self = reinterpret_cast<const AnvilPlugin*>(&game);
        const AnvilGameUnitRef army = {1, {"RUS"}, ANVIL_GAME_UNIT_ARMY};    // drilling
        const AnvilGameUnitRef army2 = {2, {"RUS"}, ANVIL_GAME_UNIT_ARMY};   // idle, with Moskva's 1st Army
        const AnvilGameUnitRef navy = {3, {"RUS"}, ANVIL_GAME_UNIT_NAVY};
        const AnvilGameUnitRef foreign = {9, {"TUR"}, ANVIL_GAME_UNIT_ARMY};
        const AnvilGameUnitRef gone = {7, {"RUS"}, ANVIL_GAME_UNIT_ARMY};
        game.units[1] = {0x1001, 1, ANVIL_GAME_UNIT_ARMY, 1, true, 3};
        game.units[2] = {0x1002, 2, ANVIL_GAME_UNIT_ARMY, 1, false, 1};
        game.units[3] = {0x1003, 3, ANVIL_GAME_UNIT_NAVY, 5, false, 4};
        const auto command = [](uint32_t type, uint32_t flags, std::vector<AnvilGameUnitRef>& refs) {
            AnvilGameCommand c{};
            c.size = sizeof(c);
            c.type = type;
            c.flags = flags;
            c.count = static_cast<uint32_t>(refs.size());
            c.units = refs.data();
            return c;
        };
        AnvilGameCommandResult out{};
        out.size = sizeof(out);

        // Start over a mixed selection: only the idle army; stop: only the drilling one.
        std::vector<AnvilGameUnitRef> both = {army, army2};
        AnvilGameCommand c = command(ANVIL_GAME_COMMAND_DRILL, ANVIL_GAME_COMMAND_START, both);
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1 && out.skipped == 1 && out.refused == 0 &&
              out.size == sizeof(out)));
        CHECK(((game.made == std::vector<std::string>{"drill 1002"}) && (game.submitted == std::vector<int>{0})));
        c.flags = 0;
        CHECK((poster.post(game, self, &c, nullptr) == ANVIL_OK && game.made.back() == "drill 1001"));
        // A caller built against a shorter result gets only that much.
        AnvilGameCommandResult shorter{};
        shorter.size = offsetof(AnvilGameCommandResult, skipped);
        shorter.skipped = 77;
        CHECK((poster.post(game, self, &c, &shorter) == ANVIL_OK && shorter.posted == 1 && shorter.skipped == 77 &&
              shorter.size == offsetof(AnvilGameCommandResult, skipped)));
        // A caller built against a longer one: its size comes back as what was written.
        struct Newer {
            AnvilGameCommandResult known;
            uint32_t later;
        } newer{};
        newer.known.size = sizeof(newer);
        newer.later = 77;
        CHECK((poster.post(game, self, &c, &newer.known) == ANVIL_OK && newer.known.posted == 1 &&
              newer.known.size == sizeof(AnvilGameCommandResult) && newer.later == 77));

        // Split: half, rounded up; merge: the units in one province, into the first.
        std::vector<AnvilGameUnitRef> one = {army};
        c = command(ANVIL_GAME_COMMAND_SPLIT, 0, one);
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1 && game.made.back() == "split 1001 2"));
        CHECK((anvil_game::split_count(2) == 1 && anvil_game::split_count(3) == 2 && anvil_game::split_count(40) == 20));
        c = command(ANVIL_GAME_COMMAND_MERGE, 0, both);
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1 && game.made.back() == "merge 1001 1002"));

        // Nothing posted for a bad call.
        const size_t made = game.made.size();
        const auto refused = [&](AnvilGameCommand call, AnvilResult expected) {
            return poster.post(game, self, &call, &out) == expected;
        };
        std::vector<AnvilGameUnitRef> list = {army, foreign};
        CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, list), ANVIL_ERROR_NOT_FOUND));
        list = {army, gone};
        CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, list), ANVIL_ERROR_NOT_FOUND));
        list = {navy};
        CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, ANVIL_GAME_COMMAND_START, list), ANVIL_ERROR_INVALID_ARGUMENT));
        list = {{1, {"RUS"}, ANVIL_GAME_UNIT_NAVY}};  // the army, called a navy
        CHECK(refused(command(ANVIL_GAME_COMMAND_SPLIT, 0, list), ANVIL_ERROR_INVALID_ARGUMENT));
        list = {army, army};
        CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, list), ANVIL_ERROR_INVALID_ARGUMENT));
        list = {army2};  // one regiment
        CHECK(refused(command(ANVIL_GAME_COMMAND_SPLIT, 0, list), ANVIL_ERROR_INVALID_ARGUMENT));
        CHECK(refused(command(ANVIL_GAME_COMMAND_SPLIT, 0, both), ANVIL_ERROR_INVALID_ARGUMENT));
        CHECK(refused(command(ANVIL_GAME_COMMAND_MERGE, 0, one), ANVIL_ERROR_INVALID_ARGUMENT));
        list = {army, navy};
        CHECK(refused(command(ANVIL_GAME_COMMAND_MERGE, 0, list), ANVIL_ERROR_INVALID_ARGUMENT));
        CHECK(refused(command(ANVIL_GAME_COMMAND_MERGE, ANVIL_GAME_COMMAND_START, both), ANVIL_ERROR_INVALID_ARGUMENT));
        CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0x2, both), ANVIL_ERROR_INVALID_ARGUMENT));
        CHECK(refused(command(4, 0, both), ANVIL_ERROR_INVALID_ARGUMENT));
        list.clear();
        CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, list), ANVIL_ERROR_INVALID_ARGUMENT));
        AnvilGameCommand small = command(ANVIL_GAME_COMMAND_DRILL, 0, both);
        small.size = offsetof(AnvilGameCommand, units);
        CHECK(refused(small, ANVIL_ERROR_INVALID_ARGUMENT));
        CHECK(poster.post(game, self, nullptr, &out) == ANVIL_ERROR_INVALID_ARGUMENT);
        AnvilGameCommandResult no_size{};
        c = command(ANVIL_GAME_COMMAND_DRILL, 0, both);
        CHECK(poster.post(game, self, &c, &no_size) == ANVIL_ERROR_INVALID_ARGUMENT);
        std::vector<AnvilGameUnitRef> many(65, army);
        CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, many), ANVIL_ERROR_LIMIT));
        CHECK(game.made.size() == made);

        // The caller: not a gameplay plugin, no plugin at all, suspended.
        game.affects = false;
        CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, both), ANVIL_ERROR_UNSUPPORTED));
        game.affects = true;
        CHECK(poster.post(game, nullptr, &c, &out) == ANVIL_ERROR_UNSUPPORTED);
        game.suspended = true;
        CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, both), ANVIL_ERROR_SUSPENDED));
        game.suspended = false;
        // The moment: off the main thread or between sessions, in a hot-join.
        game.is_open = false;
        CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, both), ANVIL_ERROR_WRONG_PHASE));
        game.is_open = true;
        game.hot = true;
        CHECK(refused(command(ANVIL_GAME_COMMAND_DRILL, 0, both), ANVIL_ERROR_WRONG_PHASE));
        game.hot = false;
        // A type this build lacks; the others still work.
        game.absent = ANVIL_GAME_COMMAND_SPLIT;
        CHECK(refused(command(ANVIL_GAME_COMMAND_SPLIT, 0, one), ANVIL_ERROR_NOT_DECLARED));
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1));
        game.absent = 0;
        CHECK(game.made.size() == made + 1);

        // A refused post is freed, once, and counted.
        game.take = false;
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 0 && out.refused == 1 &&
              game.destroyed.size() == 1 && game.destroyed[0] == static_cast<int>(game.made.size()) - 1));
        game.take = true;
        // No memory: what was posted before stays posted, and is told.
        game.memory = 1;
        list = {army, {4, {"RUS"}, ANVIL_GAME_UNIT_ARMY}};
        game.units[4] = {0x1004, 4, ANVIL_GAME_UNIT_ARMY, 1, true, 2};
        AnvilGameCommand two = command(ANVIL_GAME_COMMAND_DRILL, 0, list);
        CHECK((poster.post(game, self, &two, &out) == ANVIL_ERROR_OUT_OF_MEMORY && out.posted == 1));
        game.memory = -1;

        // 256 commands a frame for every caller together, then the next frame.
        std::vector<AnvilGameUnitRef> drilling;
        for (uint64_t id = 100; id < 164; ++id) {
            game.units[id] = {0x2000 + id, id, ANVIL_GAME_UNIT_ARMY, 1, true, 2};
            drilling.push_back({id, {"RUS"}, ANVIL_GAME_UNIT_ARMY});
        }
        game.frame_number = 50;
        c = command(ANVIL_GAME_COMMAND_DRILL, 0, drilling);
        for (int i = 0; i < 4; ++i) CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 64));
        const size_t full = game.made.size();
        CHECK((refused(command(ANVIL_GAME_COMMAND_SPLIT, 0, one), ANVIL_ERROR_LIMIT) && game.made.size() == full));
        game.frame_number = 51;
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 64));
    });

    co_yield "anvil-game.commands: the game speed, with a fake game (version 3)";
    anvil_test::guarded([] {
        FakeCommands game;
        anvil_game::CommandPoster poster;
        const auto* self = reinterpret_cast<const AnvilPlugin*>(&game);
        AnvilGameCommand c{};
        c.size = sizeof(c);
        c.type = ANVIL_GAME_COMMAND_SPEED;
        c.speed = 5;
        AnvilGameCommandResult out{};
        out.size = sizeof(out);
        // From 3 to 5: two steps up, each its own command, as two clicks on +.
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 2 && out.skipped == 0 && out.refused == 0));
        CHECK(((game.made == std::vector<std::string>{"speed up", "speed up"}) && game.submitted.size() == 2));
        // Down to 1: two steps down from 3 (the fake keeps its speed: the game changes it when it runs them).
        c.speed = 1;
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 2));
        CHECK((game.made.size() == 4 && game.made[2] == "speed down" && game.made[3] == "speed down"));
        // At the speed already: skipped, nothing made.
        c.speed = 3;
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 0 && out.skipped == 1 && game.made.size() == 4));
        // The buttons would do nothing (the in-game menu, or a multiplayer client): refused, nothing made.
        game.buttons_act = false;
        c.speed = 4;
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 0 && out.refused == 1 && game.made.size() == 4));
        game.buttons_act = true;
        // The session refuses a step: freed, counted.
        game.take = false;
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 0 && out.refused == 1));
        CHECK(game.destroyed == std::vector<int>{4});
        game.take = true;
        // Arguments: a speed outside 1 .. 5, flags, units, a caller of version 2 (size without `speed`).
        const auto refused = [&](AnvilGameCommand bad, AnvilResult expected) {
            const size_t before = game.made.size();
            return poster.post(game, self, &bad, &out) == expected && game.made.size() == before;
        };
        AnvilGameCommand bad = c;
        bad.speed = 0;
        CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
        bad.speed = 6;
        CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
        bad = c;
        bad.flags = ANVIL_GAME_COMMAND_START;
        CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
        const AnvilGameUnitRef army = {1, {"RUS"}, ANVIL_GAME_UNIT_ARMY};
        bad = c;
        bad.count = 1;
        bad.units = &army;
        CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
        bad = c;
        bad.size = offsetof(AnvilGameCommand, speed);
        CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
        // The usual gates: a suspended caller, a build without the symbols, a hot-join, an unreadable speed.
        game.suspended = true;
        CHECK(refused(c, ANVIL_ERROR_SUSPENDED));
        game.suspended = false;
        game.absent = ANVIL_GAME_COMMAND_SPEED;
        CHECK(refused(c, ANVIL_ERROR_NOT_DECLARED));
        game.absent = 0;
        game.hot = true;
        CHECK(refused(c, ANVIL_ERROR_WRONG_PHASE));
        game.hot = false;
        game.readable = false;
        CHECK(refused(c, ANVIL_ERROR_INTERNAL));
        game.readable = true;
        // Bounded per frame like the other types.
        game.frame_number = 70;
        game.speed = 1;
        c.speed = 5;
        int posted = 0;
        while (poster.post(game, self, &c, &out) == ANVIL_OK) posted += static_cast<int>(out.posted);
        CHECK(posted == 256);
    });

    co_yield "anvil-game.commands: exploring and moving, with a fake game (version 3)";
    anvil_test::guarded([] {
        FakeCommands game;
        anvil_game::CommandPoster poster;
        const auto* self = reinterpret_cast<const AnvilPlugin*>(&game);
        game.units[1] = {0x1001, 1, ANVIL_GAME_UNIT_ARMY, 33, false, 3, ANVIL_GAME_MISSION_NONE};
        game.units[2] = {0x1002, 2, ANVIL_GAME_UNIT_ARMY, 34, false, 3, ANVIL_GAME_MISSION_EXPLORE_LAND};
        game.units[3] = {0x1003, 3, ANVIL_GAME_UNIT_NAVY, 1300, false, 4, ANVIL_GAME_MISSION_NONE};
        game.units[4] = {0x1004, 4, ANVIL_GAME_UNIT_NAVY, 1301, false, 4, ANVIL_GAME_MISSION_CIRCUMNAVIGATE};
        std::vector<AnvilGameUnitRef> armies = {{1, {"RUS"}, ANVIL_GAME_UNIT_ARMY}, {2, {"RUS"}, ANVIL_GAME_UNIT_ARMY}};
        std::vector<AnvilGameUnitRef> navies = {{3, {"RUS"}, ANVIL_GAME_UNIT_NAVY}, {4, {"RUS"}, ANVIL_GAME_UNIT_NAVY}};
        const auto command = [](uint32_t type, std::vector<AnvilGameUnitRef>& refs) {
            AnvilGameCommand c{};
            c.size = sizeof(c);
            c.type = type;
            c.count = static_cast<uint32_t>(refs.size());
            c.units = refs.data();
            return c;
        };
        AnvilGameCommandResult out{};
        out.size = sizeof(out);
        // Land: the army that does not explore gets the button's command, aimed at its province.
        AnvilGameCommand c = command(ANVIL_GAME_COMMAND_EXPLORE, armies);
        c.explore = ANVIL_GAME_EXPLORE_LAND;
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1 && out.skipped == 1));
        CHECK(game.made == std::vector<std::string>{"explore 1001 1 33"});
        // Circumnavigation: the fleet not on one.
        c = command(ANVIL_GAME_COMMAND_EXPLORE, navies);
        c.explore = ANVIL_GAME_EXPLORE_CIRCUMNAVIGATE;
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1 && out.skipped == 1));
        CHECK(game.made.back() == "explore 1003 4 0");
        // Stop: only the units that explore, each with the game's stop-mission command (the
        // explore command's own check refuses mission 0, anvil#787), asked first as a move is.
        std::vector<AnvilGameUnitRef> all = {armies[0], armies[1], navies[0], navies[1]};
        c = command(ANVIL_GAME_COMMAND_EXPLORE, all);
        c.explore = ANVIL_GAME_EXPLORE_STOP;
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 2 && out.skipped == 2 && out.refused == 0));
        CHECK((game.made.size() == 4 && game.made[2] == "stop 1002" && game.made[3] == "stop 1004"));
        CHECK((game.submitted.size() == 4 && game.submitted[3] == 3));
        // One the game's check refuses (a fleet whose exploration cannot be cancelled): freed, not posted.
        game.invalid = {"stop 1004"};
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1 && out.refused == 1 && out.skipped == 2));
        CHECK((game.made.size() == 6 && game.destroyed == std::vector<int>{5} && game.submitted.back() == 4));
        game.invalid.clear();
        // Wrong kinds and values: nothing made.
        const auto refused = [&](AnvilGameCommand bad, AnvilResult expected) {
            const size_t before = game.made.size();
            return poster.post(game, self, &bad, &out) == expected && game.made.size() == before;
        };
        // A build without the stop-mission command: STOP is not declared, the rest still goes.
        game.stop_present = false;
        CHECK(refused(c, ANVIL_ERROR_NOT_DECLARED));
        game.stop_present = true;
        // Running out of memory while building one: nothing more is built.
        game.memory = 0;
        CHECK((poster.post(game, self, &c, &out) == ANVIL_ERROR_OUT_OF_MEMORY && out.posted == 0));
        game.memory = -1;
        c = command(ANVIL_GAME_COMMAND_EXPLORE, navies);
        c.explore = ANVIL_GAME_EXPLORE_LAND;
        CHECK(refused(c, ANVIL_ERROR_INVALID_ARGUMENT));
        c = command(ANVIL_GAME_COMMAND_EXPLORE, armies);
        c.explore = ANVIL_GAME_EXPLORE_CIRCUMNAVIGATE;
        CHECK(refused(c, ANVIL_ERROR_INVALID_ARGUMENT));
        for (const int32_t value : {2, 3, 5, -1}) {  // an army explores no sea or coast; 5 and -1 are no value
            c.explore = value;
            CHECK(refused(c, ANVIL_ERROR_INVALID_ARGUMENT));
        }
        c.explore = ANVIL_GAME_EXPLORE_STOP;
        c.flags = ANVIL_GAME_COMMAND_START;
        CHECK(refused(c, ANVIL_ERROR_INVALID_ARGUMENT));
        c = command(ANVIL_GAME_COMMAND_EXPLORE, armies);
        c.size = offsetof(AnvilGameCommand, explore);
        CHECK(refused(c, ANVIL_ERROR_INVALID_ARGUMENT));

        // Move: one command a unit, its path replaced, or added to with QUEUE.
        const size_t before = game.made.size();
        c = command(ANVIL_GAME_COMMAND_MOVE, all);
        c.province = 50;
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 4 && out.skipped == 0 && out.refused == 0));
        CHECK((game.made.size() == before + 4 && game.made[before] == "move 1001 50" && game.made[before + 3] == "move 1004 50"));
        c = command(ANVIL_GAME_COMMAND_MOVE, armies);
        c.province = 51;
        c.flags = ANVIL_GAME_COMMAND_QUEUE;
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 2));
        CHECK(game.made.back() == "move 1002 51 queue");
        // A move the command's IsValid refuses is freed and counted, not posted.
        game.illegal = {52};
        c.province = 52;
        const size_t submitted = game.submitted.size();
        const size_t destroyed = game.destroyed.size();
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 0 && out.refused == 2));
        CHECK((game.submitted.size() == submitted && game.destroyed.size() == destroyed + 2));
        c.province = 0;
        CHECK(refused(c, ANVIL_ERROR_INVALID_ARGUMENT));
        // A province the map does not have (a mod's 5075 on a 4942-province map): the game
        // would index its province array with it unchecked, so nothing is made.
        for (const int32_t value : {4942, 5075, INT32_MAX}) {
            c.province = value;
            CHECK(refused(c, ANVIL_ERROR_NOT_FOUND));
        }
        c.province = 4941;
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 2));
        c.province = 53;
        c.flags = ANVIL_GAME_COMMAND_START;
        CHECK(refused(c, ANVIL_ERROR_INVALID_ARGUMENT));
        c.flags = 0;
        c.size = offsetof(AnvilGameCommand, province);
        CHECK(refused(c, ANVIL_ERROR_INVALID_ARGUMENT));
        c.size = sizeof(c);
        game.absent = ANVIL_GAME_COMMAND_MOVE;
        CHECK(refused(c, ANVIL_ERROR_NOT_DECLARED));
        game.absent = 0;
        std::vector<AnvilGameUnitRef> foreign = {{9, {"TUR"}, ANVIL_GAME_UNIT_ARMY}};
        c = command(ANVIL_GAME_COMMAND_MOVE, foreign);
        c.province = 53;
        CHECK(refused(c, ANVIL_ERROR_NOT_FOUND));
    });

    co_yield "anvil-game.commands: a fleet's sea and coast exploration of a listed region (1.29.0)";
    anvil_test::guarded([] {
        FakeCommands game;
        anvil_game::CommandPoster poster;
        const auto* self = reinterpret_cast<const AnvilPlugin*>(&game);
        game.units[1] = {0x1001, 1, ANVIL_GAME_UNIT_ARMY, 33, false, 3, ANVIL_GAME_MISSION_NONE};
        game.units[3] = {0x1003, 3, ANVIL_GAME_UNIT_NAVY, 1300, false, 4, ANVIL_GAME_MISSION_NONE};
        game.units[4] = {0x1004, 4, ANVIL_GAME_UNIT_NAVY, 1301, false, 4, ANVIL_GAME_MISSION_EXPLORE};
        // Fleet 3's coast list has 84 and 85, its sea list 82; fleet 4's coast list only 85.
        game.regions[{3, ANVIL_GAME_EXPLORE_COAST}] = {84, 85};
        game.regions[{3, ANVIL_GAME_EXPLORE_SEA}] = {82};
        game.regions[{4, ANVIL_GAME_EXPLORE_COAST}] = {85};
        std::vector<AnvilGameUnitRef> navies = {{3, {"RUS"}, ANVIL_GAME_UNIT_NAVY}, {4, {"RUS"}, ANVIL_GAME_UNIT_NAVY}};
        std::vector<AnvilGameUnitRef> one = {navies[0]};
        std::vector<AnvilGameUnitRef> army = {{1, {"RUS"}, ANVIL_GAME_UNIT_ARMY}};
        const auto command = [](std::vector<AnvilGameUnitRef>& refs, int32_t explore, int32_t region) {
            AnvilGameCommand c{};
            c.size = sizeof(c);
            c.type = ANVIL_GAME_COMMAND_EXPLORE;
            c.count = static_cast<uint32_t>(refs.size());
            c.units = refs.data();
            c.explore = explore;
            c.region = region;
            return c;
        };
        AnvilGameCommandResult out{};
        out.size = sizeof(out);
        // A region both fleets list: one command each, the region as the target; the
        // fleet that explores already gets it too (the game replaces its mission).
        AnvilGameCommand c = command(navies, ANVIL_GAME_EXPLORE_COAST, 85);
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 2 && out.skipped == 0 && out.refused == 0));
        CHECK((game.made == std::vector<std::string>{"explore 1003 3 85", "explore 1004 3 85"}));
        CHECK((game.region_reads == std::vector<uint64_t>{3, 4}));
        // The sea list is its own.
        c = command(one, ANVIL_GAME_EXPLORE_SEA, 82);
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1));
        CHECK(game.made.back() == "explore 1003 2 82");
        // Refused by the session: freed, as for the other types.
        game.take = false;
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 0 && out.refused == 1));
        CHECK(game.destroyed.size() == 1);
        game.take = true;

        const auto refused = [&](AnvilGameCommand bad, AnvilResult expected) {
            const size_t before = game.made.size();
            return poster.post(game, self, &bad, &out) == expected && game.made.size() == before;
        };
        // A region one fleet does not list: nothing for either fleet.
        CHECK(refused(command(navies, ANVIL_GAME_EXPLORE_COAST, 84), ANVIL_ERROR_NOT_FOUND));
        // A region of the other list, one of no list, a negative index.
        CHECK(refused(command(one, ANVIL_GAME_EXPLORE_SEA, 84), ANVIL_ERROR_NOT_FOUND));
        CHECK(refused(command(one, ANVIL_GAME_EXPLORE_COAST, 82), ANVIL_ERROR_NOT_FOUND));
        CHECK(refused(command(one, ANVIL_GAME_EXPLORE_COAST, 4000), ANVIL_ERROR_NOT_FOUND));
        CHECK(refused(command(one, ANVIL_GAME_EXPLORE_COAST, -1), ANVIL_ERROR_NOT_FOUND));
        // An empty list (a country the dialog offers nothing).
        game.regions[{3, ANVIL_GAME_EXPLORE_COAST}] = {};
        CHECK(refused(command(one, ANVIL_GAME_EXPLORE_COAST, 84), ANVIL_ERROR_NOT_FOUND));
        game.regions[{3, ANVIL_GAME_EXPLORE_COAST}] = {84, 85};
        // The read's own answer, unchanged.
        game.region_answer = ANVIL_ERROR_INTERNAL;
        CHECK(refused(command(one, ANVIL_GAME_EXPLORE_COAST, 84), ANVIL_ERROR_INTERNAL));
        game.region_answer = ANVIL_OK;
        // An army, a struct without `region`, flags.
        CHECK(refused(command(army, ANVIL_GAME_EXPLORE_SEA, 82), ANVIL_ERROR_INVALID_ARGUMENT));
        AnvilGameCommand bad = command(one, ANVIL_GAME_EXPLORE_COAST, 84);
        bad.size = offsetof(AnvilGameCommand, region);
        CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
        bad = command(one, ANVIL_GAME_EXPLORE_COAST, 84);
        bad.flags = ANVIL_GAME_COMMAND_START;
        CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
        // A caller built before `region` still explores land, circumnavigates and stops.
        std::vector<AnvilGameUnitRef> other = {navies[1]};
        bad = command(other, ANVIL_GAME_EXPLORE_STOP, 0);
        bad.size = offsetof(AnvilGameCommand, region);
        CHECK((poster.post(game, self, &bad, &out) == ANVIL_OK && out.posted == 1));
        // A build without the region read, or without EXPLORE: not declared, nothing read.
        const size_t reads = game.region_reads.size();
        game.regions_present = false;
        CHECK(refused(command(one, ANVIL_GAME_EXPLORE_COAST, 84), ANVIL_ERROR_NOT_DECLARED));
        game.regions_present = true;
        game.absent = ANVIL_GAME_COMMAND_EXPLORE;
        CHECK(refused(command(one, ANVIL_GAME_EXPLORE_COAST, 84), ANVIL_ERROR_NOT_DECLARED));
        CHECK(game.region_reads.size() == reads);
    });

    co_yield "anvil-game.commands: siege and rebel suppression by area, with a fake game (version 3)";
    anvil_test::guarded([] {
        FakeCommands game;
        anvil_game::CommandPoster poster;
        const auto* self = reinterpret_cast<const AnvilPlugin*>(&game);
        game.units[1] = {0x1001, 1, ANVIL_GAME_UNIT_ARMY, 33, false, 3};
        game.units[2] = {0x1002, 2, ANVIL_GAME_UNIT_ARMY, 34, false, 3};
        game.units[3] = {0x1003, 3, ANVIL_GAME_UNIT_NAVY, 1300, false, 4};
        game.areas = {{33, 0xA33}, {34, 0xA34}, {1300, 0}};
        std::vector<AnvilGameUnitRef> armies = {{1, {"RUS"}, ANVIL_GAME_UNIT_ARMY}, {2, {"RUS"}, ANVIL_GAME_UNIT_ARMY}};
        AnvilGameCommand c{};
        c.size = sizeof(c);
        c.type = ANVIL_GAME_COMMAND_SIEGE_AREA;
        c.count = 2;
        c.units = armies.data();
        c.province = 34;
        AnvilGameCommandResult out{};
        out.size = sizeof(out);
        // Each army's click on the area of province 34; the game posts.
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 2 && out.refused == 0));
        CHECK((game.toggled == std::vector<std::string>{"siege 1001 a34", "siege 1002 a34"}));
        CHECK((game.made.empty() && game.submitted.empty()));  // the game's function builds and posts them
        // The game says no for an area: refused.
        game.refused_areas = {0xA33};
        c.type = ANVIL_GAME_COMMAND_SUPPRESS_AREA;
        c.province = 33;
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 0 && out.refused == 2));
        CHECK(game.toggled.back() == "suppress 1002 a33");
        // No area, a navy, flags, a short struct, an absent type: nothing toggled.
        const auto refused = [&](AnvilGameCommand bad, AnvilResult expected) {
            const size_t before = game.toggled.size();
            return poster.post(game, self, &bad, &out) == expected && game.toggled.size() == before;
        };
        AnvilGameCommand bad = c;
        bad.province = 1300;
        CHECK(refused(bad, ANVIL_ERROR_NOT_FOUND));
        bad.province = 0;
        CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
        std::vector<AnvilGameUnitRef> navy = {{3, {"RUS"}, ANVIL_GAME_UNIT_NAVY}};
        bad = c;
        bad.count = 1;
        bad.units = navy.data();
        CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
        bad = c;
        bad.flags = ANVIL_GAME_COMMAND_QUEUE;
        CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
        bad = c;
        bad.size = offsetof(AnvilGameCommand, province);
        CHECK(refused(bad, ANVIL_ERROR_INVALID_ARGUMENT));
        game.absent = ANVIL_GAME_COMMAND_SIEGE_AREA;
        bad = c;
        bad.type = ANVIL_GAME_COMMAND_SIEGE_AREA;
        CHECK(refused(bad, ANVIL_ERROR_NOT_DECLARED));
    });

    co_yield "anvil-game: supports answers for this build's symbols (ADR 0024)";
    anvil_test::guarded([] {
        // The commands: a type under its own number, while this build declares it.
        FakeCommands game;
        for (uint32_t type = ANVIL_GAME_COMMANDS_CAN_DRILL; type <= ANVIL_GAME_COMMANDS_CAN_SUPPRESS_AREA; ++type) {
            CHECK(anvil_game::command_supported(game, type));
        }
        // The fake declares any number; supports only knows the types.
        CHECK((!anvil_game::command_supported(game, 0) && !anvil_game::command_supported(game, 10) &&
              !anvil_game::command_supported(game, 0xFF) && !anvil_game::command_supported(game, 0x102)));
        game.absent = ANVIL_GAME_COMMAND_SIEGE_AREA;
        CHECK((!anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_SIEGE_AREA) &&
              anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_SUPPRESS_AREA)));
        // Sea and coast: EXPLORE and the region read.
        CHECK((anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_EXPLORE_SEA) &&
              anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_EXPLORE_COAST)));
        game.regions_present = false;
        CHECK((!anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_EXPLORE_SEA) &&
              !anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_EXPLORE_COAST) &&
              anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_EXPLORE)));
        game.regions_present = true;
        game.absent = ANVIL_GAME_COMMAND_EXPLORE;
        CHECK((!anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_EXPLORE_SEA) &&
              !anvil_game::command_supported(game, ANVIL_GAME_COMMANDS_CAN_EXPLORE_COAST)));

        // The province flags: the world has them all, or is not there.
        CHECK((anvil_game::province_flag_supported(ANVIL_GAME_WORLD_CAN_PROVINCE_HRE) &&
              anvil_game::province_flag_supported(ANVIL_GAME_WORLD_CAN_PROVINCE_STATE) &&
              !anvil_game::province_flag_supported(0) && !anvil_game::province_flag_supported(5)));

        // The events: the session's own always, the others with their symbols.
        using anvil_game::event_supported;
        const anvil_game::EventSymbols none;
        for (const uint32_t e : {ANVIL_GAME_CAN_EVENT_READY, ANVIL_GAME_CAN_EVENT_FRAME, ANVIL_GAME_CAN_EVENT_SESSION,
                                 ANVIL_GAME_CAN_EVENT_MAIN_MENU, ANVIL_GAME_CAN_EVENT_DAY, ANVIL_GAME_CAN_EVENT_MONTH,
                                 ANVIL_GAME_CAN_EVENT_YEAR}) {
            CHECK(event_supported(none, e));
        }
        CHECK((!event_supported(none, ANVIL_GAME_CAN_EVENT_OOS) && !event_supported(none, ANVIL_GAME_CAN_EVENT_PLAYER) &&
              !event_supported(none, ANVIL_GAME_CAN_EVENT_WAR) && !event_supported(none, ANVIL_GAME_CAN_EVENT_PENDING)));
        CHECK(!event_supported(none, ANVIL_GAME_CAN_EVENT_PROVINCE_OWNER));
        CHECK((!event_supported(none, ANVIL_GAME_CAN_EVENT_SAVE) && !event_supported(none, ANVIL_GAME_CAN_EVENT_LOAD)));
        CHECK(!event_supported(none, ANVIL_GAME_CAN_EVENT_PEACE));
        CHECK((!event_supported(none, 0) && !event_supported(none, 16)));
        // The save and load hooks, each on its own.
        anvil_game::EventSymbols hooks;
        hooks.saves = true;
        CHECK((event_supported(hooks, ANVIL_GAME_CAN_EVENT_SAVE) && !event_supported(hooks, ANVIL_GAME_CAN_EVENT_LOAD)));
        hooks.saves = false;
        hooks.loads = true;
        CHECK((!event_supported(hooks, ANVIL_GAME_CAN_EVENT_SAVE) && event_supported(hooks, ANVIL_GAME_CAN_EVENT_LOAD) &&
              !event_supported(hooks, ANVIL_GAME_CAN_EVENT_PLAYER)));
        // The peace hook tells only with the world, whose tags and wars it reads.
        hooks.peace = true;
        CHECK(!event_supported(hooks, ANVIL_GAME_CAN_EVENT_PEACE));
        hooks.world = true;
        CHECK(event_supported(hooks, ANVIL_GAME_CAN_EVENT_PEACE));
        anvil_game::EventSymbols world;
        world.world = true;
        CHECK((event_supported(world, ANVIL_GAME_CAN_EVENT_PLAYER) && event_supported(world, ANVIL_GAME_CAN_EVENT_PROVINCE_OWNER) &&
              !event_supported(world, ANVIL_GAME_CAN_EVENT_WAR) &&
              !event_supported(world, ANVIL_GAME_CAN_EVENT_PENDING) && !event_supported(world, ANVIL_GAME_CAN_EVENT_OOS)));
        // A war list or a pending list without the world publishes nothing.
        anvil_game::EventSymbols lists;
        lists.wars = lists.pending = true;
        CHECK((!event_supported(lists, ANVIL_GAME_CAN_EVENT_WAR) && !event_supported(lists, ANVIL_GAME_CAN_EVENT_PENDING)));
        lists.world = lists.oos = true;
        CHECK((event_supported(lists, ANVIL_GAME_CAN_EVENT_WAR) && event_supported(lists, ANVIL_GAME_CAN_EVENT_PENDING) &&
              event_supported(lists, ANVIL_GAME_CAN_EVENT_OOS)));
    });

    co_yield "anvil-game.commands: choosing an event option, with a fake game";
    anvil_test::guarded([] {
        FakeCommands game;
        anvil_game::CommandPoster poster;
        const auto* self = reinterpret_cast<const AnvilPlugin*>(&game);
        game.windows[41] = true;
        game.buttons[41] = {{0, true}, {2, false}};  // option 1 has no button: its trigger is false
        AnvilGameCommand c{};
        c.size = sizeof(c);
        c.type = ANVIL_GAME_COMMAND_EVENT_OPTION;
        c.pending_event_id = 41;
        AnvilGameCommandResult out{};
        out.size = sizeof(out);
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 1 && out.skipped == 0 && out.refused == 0));
        CHECK((game.chosen == std::vector<std::string>{"41 0"}));
        // The same frame again: the window is there, already chosen.
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.posted == 0 && out.skipped == 1 && game.chosen.size() == 1));
        game.windows[41] = true;
        c.option_index = 1;
        CHECK(poster.post(game, self, &c, &out) == ANVIL_ERROR_INVALID_ARGUMENT);  // no button
        c.option_index = 2;
        CHECK(poster.post(game, self, &c, &out) == ANVIL_ERROR_WRONG_PHASE);  // disabled
        c.option_index = -1;
        CHECK(poster.post(game, self, &c, &out) == ANVIL_ERROR_INVALID_ARGUMENT);
        c.option_index = 0;
        c.pending_event_id = 42;
        CHECK(poster.post(game, self, &c, &out) == ANVIL_ERROR_NOT_FOUND);
        c.pending_event_id = 41;
        // The post's conditions fail: refused, the window left alone.
        game.post_ok = false;
        CHECK((poster.post(game, self, &c, &out) == ANVIL_OK && out.refused == 1 && out.posted == 0 && game.chosen.size() == 1 &&
              game.windows[41]));
        game.post_ok = true;
        // Bad calls: units, flags, a version 1 size; the moment and the build.
        AnvilGameUnitRef unit = {1, {"RUS"}, ANVIL_GAME_UNIT_ARMY};
        AnvilGameCommand bad = c;
        bad.count = 1;
        bad.units = &unit;
        CHECK(poster.post(game, self, &bad, &out) == ANVIL_ERROR_INVALID_ARGUMENT);
        bad = c;
        bad.flags = ANVIL_GAME_COMMAND_START;
        CHECK(poster.post(game, self, &bad, &out) == ANVIL_ERROR_INVALID_ARGUMENT);
        bad = c;
        bad.size = offsetof(AnvilGameCommand, pending_event_id);
        CHECK(poster.post(game, self, &bad, &out) == ANVIL_ERROR_INVALID_ARGUMENT);
        game.hot = true;
        CHECK(poster.post(game, self, &c, &out) == ANVIL_ERROR_WRONG_PHASE);
        game.hot = false;
        game.suspended = true;
        CHECK(poster.post(game, self, &c, &out) == ANVIL_ERROR_SUSPENDED);
        game.suspended = false;
        game.absent = ANVIL_GAME_COMMAND_EVENT_OPTION;
        CHECK(poster.post(game, self, &c, &out) == ANVIL_ERROR_NOT_DECLARED);
        game.absent = 0;
        CHECK(game.chosen.size() == 1);
        // A caller built against version 1 still posts its types.
        game.units[1] = {0x1001, 1, ANVIL_GAME_UNIT_ARMY, 1, true, 3};
        AnvilGameCommand v1{};
        v1.size = offsetof(AnvilGameCommand, pending_event_id);
        v1.type = ANVIL_GAME_COMMAND_DRILL;
        v1.count = 1;
        v1.units = &unit;
        CHECK((poster.post(game, self, &v1, &out) == ANVIL_OK && out.posted == 1));
    });

    // As in the game, the image, the host and the policy outlive the plugin
    // (the DLL's handles use them while it detaches).
    FakeEu4& image = *new FakeEu4;
    GameObjects& game = *new GameObjects;
    TestStart& start = *new TestStart(image.address(0), FakeEu4::kSize, kBuild);
    ChangeRegistry& changes = start.changes;
    ServiceBus& bus = start.bus;
    std::vector<std::string>& log = start.log;
    const AnvilHost& host = start.host;
    GameplayPolicy& policy = start.policy;
    // A benchmark start, as the core registers it before any plugin loads.
    Benchmark& bench = *new Benchmark(true, [&log](const AnvilPlugin& p, const std::string& m) {
        log.push_back(p.name + ": " + m);
    });
    bus.register_service("anvil", ANVIL_BENCHMARK_SERVICE, ANVIL_BENCHMARK_SERVICE_VERSION, bench.service());
    Heard& heard = *new Heard;
    std::vector<std::string>& campaign = *new std::vector<std::string>;
    for (const char* event : {ANVIL_GAME_EVENT_DAY, ANVIL_GAME_EVENT_MONTH, ANVIL_GAME_EVENT_YEAR, ANVIL_GAME_EVENT_PLAYER,
                              ANVIL_GAME_EVENT_WAR, ANVIL_GAME_EVENT_PEACE}) {
        bus.subscribe("listener", event, listen_campaign, &campaign);
    }
    bus.subscribe("listener", ANVIL_GAME_EVENT_FRAME, run_in_frame_handler, nullptr);
    bus.subscribe("listener", ANVIL_GAME_EVENT_SESSION, run_in_session_handler, nullptr);
    std::vector<std::string> pending_heard;
    bus.subscribe("listener", ANVIL_GAME_EVENT_PENDING, listen_pending, &pending_heard);
    std::vector<std::string>& owners_heard = *new std::vector<std::string>;
    bus.subscribe("listener", ANVIL_GAME_EVENT_PROVINCE_OWNER, listen_owner, &owners_heard);
    for (const char* event : {ANVIL_GAME_EVENT_READY, ANVIL_GAME_EVENT_FRAME, ANVIL_GAME_EVENT_SESSION,
                              ANVIL_GAME_EVENT_MAIN_MENU, ANVIL_GAME_EVENT_OOS, ANVIL_GAME_EVENT_SAVE,
                              ANVIL_GAME_EVENT_LOAD}) {
        bus.subscribe("listener", event, listen, &heard);
    }
    volatile uint8_t* const ready_flag = image.base + 0x233FF4E;
    const auto frame = reinterpret_cast<uintptr_t (*)(void*, uint8_t)>(image.address(0x14C25A0));
    AnvilPlugin* plugin = nullptr;
    const AnvilGameService* service = nullptr;

    co_yield "anvil-game: symbols verify and the plugin loads";
    anvil_test::guarded([&] {
        const auto dir = plugins_dir / ANVIL_GAME_ID;
        const auto parsed = load_manifest(dir);
        CHECK((parsed.manifest && parsed.manifest->phase == Phase::Early && !parsed.manifest->affects_gameplay));
        if (!parsed.manifest) return;
        // The map camera's constants, read at load: where camera_key_speed and
        // camera_frame_time_cap point on Steam, with the game's values.
        image.commit(0x1DC1000, PAGE_READWRITE);
        for (const auto& [rva, value] : {std::pair{0x1DC18DCu, 150.0f}, std::pair{0x1DC1604u, 1.0f},
                                         std::pair{0x1DC181Cu, 10.0f}, std::pair{0x1DC1764u, 2.5f},
                                         std::pair{0x1DC15A8u, 0.7f}}) {
            std::memcpy(image.base + rva, &value, sizeof(value));
        }
        // Its symbols verify as the start checks them; after it in load order,
        // a plugin that affects gameplay (one byte patch, below, as the policy
        // sees it) and one that tries to publish anvil-game's events. The
        // symbols are laid out in the image first, with the values that differ
        // between builds (no `is`) as they are on Steam.
        const std::filesystem::path laid_out = synthetic::synthetic_plugin(dir, image.base, FakeEu4::kSize, kBuild, kSteamValues);
        CHECK(!laid_out.empty());
        if (laid_out.empty()) return;
        CHECK(start.add(laid_out) != nullptr);
        std::string gp_toml = plugin_toml("gp");
        gp_toml.replace(gp_toml.find("affects_gameplay = false"), 24, "affects_gameplay = true");
        start.add(gp_toml);
        start.add(plugin_toml("other"));
        start.make();
        CHECK(start.plugin(ANVIL_GAME_ID).symbols().size() == 227);
        AnvilPlugin* p = start.load(ANVIL_GAME_ID);
        CHECK(p != nullptr);
        if (p == nullptr) return;
        CHECK(changes.count(p->owner) == 5);
        CHECK(changes.chain_at(image.address(0x14C25A0)) == std::vector<OwnerId>{p->owner});
        CHECK(changes.chain_at(image.address(0x756A30)) == std::vector<OwnerId>{p->owner});
        CHECK(changes.chain_at(image.address(0x5CBDE0)) == std::vector<OwnerId>{p->owner});
        CHECK(changes.chain_at(image.address(0x74B8A0)) == std::vector<OwnerId>{p->owner});
        CHECK(changes.chain_at(image.address(0x976730)) == std::vector<OwnerId>{p->owner});
        plugin = p;
        service = static_cast<const AnvilGameService*>(bus.get_service(ANVIL_GAME_SERVICE, ANVIL_GAME_SERVICE_VERSION));
        CHECK((service != nullptr && service->size == sizeof(AnvilGameService) && ANVIL_GAME_HAS(service, date) &&
              ANVIL_GAME_HAS(service, main_menu)));
        // This build has the symbols of every event (ADR 0024); numbers past the list are no.
        if (service != nullptr) {
            for (uint32_t e = ANVIL_GAME_CAN_EVENT_READY; e <= ANVIL_GAME_CAN_EVENT_PEACE; ++e) {
                CHECK(ANVIL_GAME_SUPPORTS(service, e));
            }
            CHECK((!ANVIL_GAME_SUPPORTS(service, 0) && !ANVIL_GAME_SUPPORTS(service, ANVIL_GAME_CAN_EVENT_PEACE + 1)));
            // A caller built before the rule sees a table without it.
            AnvilGameService older = *service;
            older.size = static_cast<uint32_t>(offsetof(AnvilGameService, supports));
            CHECK(!ANVIL_GAME_SUPPORTS(&older, ANVIL_GAME_CAN_EVENT_READY));
        }
        CHECK(contains(log, "anvil-game: frame hook staged; events anvil-game.ready, anvil-game.frame, "
                            "anvil-game.session, anvil-game.main_menu; service anvil-game.game v1"));
        CHECK(contains(log, "anvil-game: save and load hooks staged; events anvil-game.save, anvil-game.load"));
        CHECK(contains(log, "anvil-game: peace hook staged; event anvil-game.peace"));
        CHECK(contains(log, "anvil-game: service anvil-game.world v1 to v2; events anvil-game.day, anvil-game.month, "
                            "anvil-game.year, anvil-game.player, anvil-game.war, anvil-game.province_owner, "
                            "anvil-game.pending_event"));
        g_service = service;
    });
    if (plugin == nullptr || service == nullptr) {
        for (const auto& l : log) std::printf("    log: %s\n", l.c_str());
        co_return 1;
    }

    co_yield "anvil-game: frames before readiness, nested frames, other threads";
    anvil_test::guarded([&] {
        CHECK((service->ready() == 0 && service->main_thread_id() == 0 && service->frame_number() == 0));
        // A nested frame (outer = 0) runs the game's frame and nothing else.
        CHECK((frame(game.app, 0) == 0 && game.frame_counter() == 1 && heard.events.empty() &&
              service->main_thread_id() == 0));
        // The first outer frame names the main thread.
        frame(game.app, 1);
        CHECK((game.frame_counter() == 2 && service->main_thread_id() == GetCurrentThreadId()));
        CHECK((heard.events == std::vector<std::string>{"frame 2"} && service->frame_number() == 2 && service->ready() == 0));
        // An outer frame on another thread is passed on, unreported.
        std::thread([&] { frame(game.app, 1); }).join();
        CHECK((game.frame_counter() == 3 && heard.events.size() == 1));
    });

    co_yield "anvil-game: readiness once, from the game's ready flag";
    anvil_test::guarded([&] {
        *ready_flag = 1;
        frame(game.app, 1);
        frame(game.app, 1);
        CHECK((heard.events == std::vector<std::string>{"frame 2", "ready", "frame 4", "frame 5"}));
        CHECK((service->ready() == 1 && contains(log, "anvil-game: game ready (frame 4)")));
        CHECK(std::all_of(heard.threads.begin(), heard.threads.end(),
                          [](uint32_t t) { return t == GetCurrentThreadId(); }));
    });

    co_yield "anvil-game: work runs on the main thread after the next frame, before its event";
    anvil_test::guarded([&] {
        static std::vector<std::string>* events = &heard.events;
        static std::atomic<uint32_t> ran_on{0};
        heard.events.clear();
        std::thread([&] {
            CHECK(service->run_on_main_thread([](void* c) {
                ran_on = GetCurrentThreadId();
                events->push_back(std::string("work ") + static_cast<const char*>(c));
            }, const_cast<char*>("a")) == ANVIL_OK);
        }).join();
        CHECK(service->run_on_main_thread(nullptr, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(heard.events.empty());
        frame(game.app, 1);
        CHECK(((heard.events == std::vector<std::string>{"work a", "frame 6"}) && ran_on == GetCurrentThreadId()));
        // Quitting: no work, no events.
        service->run_on_main_thread([](void*) { events->push_back("late work"); }, nullptr);
        game.app[0x2F8] = 1;
        frame(game.app, 1);
        game.app[0x2F8] = 0;
        game.app[0x83] = 1;
        frame(game.app, 1);
        CHECK((heard.events.size() == 2 && game.frame_counter() == 8));
        game.app[0x83] = 0;
        frame(game.app, 1);
        CHECK((heard.events == std::vector<std::string>{"work a", "frame 6", "late work", "frame 9"}));
    });

    // A plugin that affects gameplay, with one byte patch, as the policy sees it.
    const OwnerId gp = start.handle("gp")->owner;
    {
        const uint8_t patch[1] = {0x90};
        const ChangeTarget target{image.address(0x205000), true, nullptr, nullptr, 0};
        CHECK(changes.patch_bytes(gp, target, patch, 1) == ChangeStatus::Ok);
    }

    co_yield "anvil-game: sessions from the game root; the policy suspends in ironman and multiplayer";
    anvil_test::guarded([&] {
        heard.events.clear();
        // No root yet, then a root with a menu session (another class).
        frame(game.app, 1);
        const uintptr_t root = reinterpret_cast<uintptr_t>(game.root);
        std::memcpy(image.base + 0x233FE78, &root, sizeof(root));
        game.set_date(43'800'000 + 365 * 24);
        alignas(16) static uint8_t menu_session[0x420] = {};
        game.set_session(menu_session);
        frame(game.app, 1);
        AnvilGameDate d{};
        CHECK((service->session(nullptr) == 0 && heard.events.size() == 2));
        CHECK((service->date(&d) == 0 && d.size == 0 && service->date(nullptr) == 0));  // the main menu

        // A game session: the class's vtable, a speed object, a date.
        const uintptr_t vtable = image.address(0x1CB8460);
        std::memcpy(game.session, &vtable, sizeof(vtable));
        const uintptr_t speed = reinterpret_cast<uintptr_t>(game.speed);
        std::memcpy(game.session + 0x418, &speed, sizeof(speed));
        game.set_session(game.session);
        frame(game.app, 1);
        CHECK(service->session(nullptr) == 0);  // the date is still unset: loading
        CHECK(service->date(&d) == 0);
        game.set_date(58'860'240);  // 17 March 1719
        frame(game.app, 1);
        AnvilGameSession s{};
        CHECK((service->session(&s) == 1 && s.number == 1 && s.ironman == 0 && s.multiplayer == 0));
        CHECK((service->date(&d) == 1 && d.size == sizeof(AnvilGameDate) && d.year == 1719 && d.month == 3 &&
              d.day == 17 && d.session == 1 && service->date(nullptr) == 1));
        CHECK((heard.events[3] == "session started 1 im=0 mp=0" && heard.events[4] == "frame 13"));
        CHECK((image.base[0x205000] == 0x90 && !changes.suspended(gp)));

        // The player loads an ironman save: the old session ends, the new one starts, gp goes.
        alignas(16) static uint8_t second[0x420] = {};
        std::memcpy(second, game.session, sizeof(second));
        game.set_session(second);
        game.root[0x24D0] = 1;
        heard.events.clear();
        frame(game.app, 1);
        CHECK((heard.events == std::vector<std::string>{"session ended 1 im=0 mp=0", "session started 2 im=1 mp=0",
                                                        "frame 14"}));
        CHECK((changes.suspended(gp) && image.base[0x205000] != 0x90 && policy.suspended(gp)));
        CHECK(contains(log, "anvil: game session started (ironman): 1 gameplay plugin(s) or module(s) suspended, "
                            "0 allowed by the player"));
        CHECK((service->date(&d) == 1 && d.year == 1719 && d.day == 17 && d.session == 2));

        // Multiplayer as well (the game's own check through vtable slot 0x318).
        g_multiplayer = true;
        heard.events.clear();
        frame(game.app, 1);
        CHECK((heard.events[1] == "session started 3 im=1 mp=1" && changes.suspended(gp)));

        // Back to the menu: the session ends and gp comes back.
        game.set_session(menu_session);
        heard.events.clear();
        frame(game.app, 1);
        CHECK((heard.events == std::vector<std::string>{"session ended 3 im=1 mp=1", "frame 16"}));
        CHECK((!changes.suspended(gp) && image.base[0x205000] == 0x90 && service->session(&s) == 0));
        CHECK(service->date(&d) == 0);
        CHECK(contains(log, "anvil-game: session 3 ended (ironman, multiplayer)"));
    });

    co_yield "anvil-game: a fault while reading the session changes nothing";
    anvil_test::guarded([&] {
        game.set_session(game.session);
        g_multiplayer = false;
        game.root[0x24D0] = 0;
        frame(game.app, 1);
        CHECK(service->session(nullptr) == 1);
        heard.events.clear();
        // A session pointer into reserved, uncommitted memory of the image.
        game.set_session(image.base + 0x10000);
        frame(game.app, 1);
        CHECK((service->session(nullptr) == 1 && (heard.events == std::vector<std::string>{"frame 18"})));
        AnvilGameDate d{};
        CHECK((service->date(&d) == 1 && d.day == 17 && d.session == 4));  // the last date read
        game.set_session(game.session);
    });

    co_yield "anvil-game: a save loaded from the game menu ends the session and starts the next";
    anvil_test::guarded([&] {
        const auto set_session = reinterpret_cast<void (*)(void*, void*)>(image.address(0x756A30));
        // As in the game: inside one frame of the main loop the root's session is
        // taken out, the save is read and the same session object is put back
        // through the setter, five times.
        const auto load_in_game = [&] {
            game.set_session(nullptr);
            for (int i = 0; i < 5; ++i) set_session(game.root, game.session);
        };
        const auto session_events = [&](uint64_t ended, int ironman_before, int ironman_after) {
            return std::vector<std::string>{
                "session ended " + std::to_string(ended) + " im=" + std::to_string(ironman_before) + " mp=0",
                "session started " + std::to_string(ended + 1) + " im=" + std::to_string(ironman_after) + " mp=0"};
        };
        AnvilGameSession s{};
        CHECK((service->session(&s) == 1 && s.ironman == 0 && !changes.suspended(gp)));

        // A save of the same mode: the session events come, nothing to suspend.
        heard.events.clear();
        load_in_game();
        frame(game.app, 1);
        CHECK((heard.events.size() == 3 && std::equal(heard.events.begin(), heard.events.begin() + 2,
                                                     session_events(s.number, 0, 0).begin())));
        CHECK((service->session(&s) == 1 && !changes.suspended(gp) && image.base[0x205000] == 0x90));
        heard.events.clear();
        frame(game.app, 1);
        CHECK(heard.events.size() == 1);  // the next frame: no session event

        // Days pass inside game updates; the date shows each after the next frame.
        AnvilGameDate d{};
        CHECK((service->date(&d) == 1 && d.session == s.number && d.day == 17));
        for (int day = 1; day <= 3; ++day) {
            game.set_date(58'860'240 + day * 24);
            frame(game.app, 1);
        }
        CHECK((service->date(&d) == 1 && d.year == 1719 && d.month == 3 && d.day == 20 && d.session == s.number));
        game.set_date(58'860'240 + 15 * 24);  // 1 April, before the next frame: still 20 March
        CHECK((service->date(&d) == 1 && d.month == 3 && d.day == 20));
        frame(game.app, 1);
        CHECK((service->date(&d) == 1 && d.month == 4 && d.day == 1));

        // An ironman save: gp is suspended.
        heard.events.clear();
        load_in_game();
        game.root[0x24D0] = 1;
        frame(game.app, 1);
        CHECK((heard.events.size() == 3 && std::equal(heard.events.begin(), heard.events.begin() + 2,
                                                     session_events(s.number, 0, 1).begin())));
        CHECK((service->session(&s) == 1 && changes.suspended(gp) && image.base[0x205000] != 0x90));

        // Another ironman save: gp stays suspended once both events are out.
        heard.events.clear();
        load_in_game();
        frame(game.app, 1);
        CHECK((heard.events.size() == 3 && std::equal(heard.events.begin(), heard.events.begin() + 2,
                                                     session_events(s.number, 1, 1).begin())));
        CHECK((service->session(&s) == 1 && changes.suspended(gp) && policy.suspended(gp) &&
              image.base[0x205000] != 0x90));

        // Back to a normal save: gp comes back.
        heard.events.clear();
        load_in_game();
        game.root[0x24D0] = 0;
        frame(game.app, 1);
        CHECK((heard.events.size() == 3 && std::equal(heard.events.begin(), heard.events.begin() + 2,
                                                     session_events(s.number, 1, 0).begin())));
        CHECK((service->session(&s) == 1 && !changes.suspended(gp) && image.base[0x205000] == 0x90));
    });

    co_yield "anvil-game.save and .load: the game's own save and load, told after the outer frame";
    anvil_test::guarded([&] {
        const auto save = reinterpret_cast<int32_t (*)(const void*)>(image.address(0x5CBDE0));
        const auto load = reinterpret_cast<bool (*)(void*, void*)>(image.address(0x74B8A0));
        const auto set_session = reinterpret_cast<void (*)(void*, void*)>(image.address(0x756A30));
        // The game's save parameters: the name (an MSVC std::string), then a byte per flag:
        // ironman +0x20, cloud +0x21, compress +0x22, binary +0x23, backup +0x24, autosave +0x25.
        alignas(8) static uint8_t params[0x48];
        static std::string long_name;
        const auto put_name = [](uint8_t* at, const std::string& text) {
            AnvilGameString g{};
            g.length = text.size();
            if (text.size() < 16) {
                g.capacity = 15;
                std::memcpy(g.text.buffer, text.data(), text.size());
            } else {
                long_name = text;
                g.capacity = long_name.size();
                g.text.pointer = long_name.data();
            }
            std::memcpy(at, &g, sizeof g);
        };
        const auto flags = [](std::initializer_list<int> on) {
            std::memset(params + 0x20, 0, 6);
            for (const int at : on) params[0x20 + at] = 1;
        };
        AnvilGameSession s{};
        CHECK((service->session(&s) == 1 && ANVIL_GAME_SUPPORTS(service, ANVIL_GAME_CAN_EVENT_SAVE) &&
              ANVIL_GAME_SUPPORTS(service, ANVIL_GAME_CAN_EVENT_LOAD)));
        const DWORD main_thread = GetCurrentThreadId();

        // An autosave: the game's function runs at once; the event comes after the outer
        // frame, before the frame's own event, with the session's date.
        heard.events.clear();
        put_name(params, "autosave");
        flags({2, 5});  // compress, autosave
        g_fake_save_status = 0;
        const int saves = g_fake_saves;
        CHECK((save(params) == 0 && g_fake_saves == saves + 1 && heard.events.empty()));
        frame(game.app, 1);
        CHECK((heard.events.size() == 2 && heard.events[0] == "save 0 autosave flags=12 1719.4.1" &&
              heard.events[1].rfind("frame ", 0) == 0));
        heard.events.clear();
        frame(game.app, 1);
        CHECK(heard.events.size() == 1);  // told once

        // A long name with a Windows-1252 byte, an ironman cloud save the game could not
        // write (2: no space on the drive), and the game's answer goes back to its caller.
        heard.events.clear();
        put_name(params, "Moskovskoe tsarstvo \xE9 1720");
        flags({0, 1, 3});  // ironman, cloud, binary
        g_fake_save_status = 2;
        CHECK(save(params) == 2);
        // Two saves in one frame: two events, in order.
        put_name(params, "second");
        flags({});
        g_fake_save_status = 0;
        CHECK(save(params) == 0);
        frame(game.app, 1);
        CHECK((heard.events.size() == 3 && heard.events[0] == "save 2 Moskovskoe tsarstvo \xC3\xA9 1720 flags=19 1719.4.1" &&
              heard.events[1] == "save 0 second flags=0 1719.4.1"));

        // A name the hook cannot read (its pointer in the null page): the game still saves,
        // nobody is told.
        heard.events.clear();
        AnvilGameString bad{};
        bad.length = 20;
        bad.capacity = 31;
        bad.text.pointer = reinterpret_cast<char*>(uintptr_t{0x10});
        std::memcpy(params, &bad, sizeof bad);
        const int before = g_fake_saves;
        CHECK((save(params) == 0 && g_fake_saves == before + 1));
        frame(game.app, 1);
        CHECK(heard.events.size() == 1);

        // A save on another thread is told on the main thread.
        heard.events.clear();
        heard.threads.clear();
        put_name(params, "elsewhere");
        std::thread([&] { CHECK(save(params) == 0); }).join();
        frame(game.app, 1);
        CHECK((heard.events.size() == 2 && heard.events[0] == "save 0 elsewhere flags=0 1719.4.1" &&
              heard.threads[0] == main_thread));

        // A load, as the game loads from the menu: inside it the session is taken out and
        // put back five times; after the frame the load comes first, then the session's end
        // and start.
        alignas(8) static uint8_t file[0x38];
        alignas(8) static uint8_t loader[0x30];
        put_name(file + 0x18, "save games/mp_Russia1719_03_17.eu4");
        const uint8_t* file_at = file;
        std::memcpy(loader, &file_at, sizeof file_at);
        g_fake_load_body = [&] {
            game.set_session(nullptr);
            for (int i = 0; i < 5; ++i) set_session(game.root, game.session);
        };
        g_fake_load_answer = true;
        heard.events.clear();
        CHECK(load(game.root, loader));
        frame(game.app, 1);
        CHECK((heard.events.size() == 4 && heard.events[0] == "load 1 save games/mp_Russia1719_03_17.eu4" &&
              heard.events[1] == "session ended " + std::to_string(s.number) + " im=0 mp=0" &&
              heard.events[2] == "session started " + std::to_string(s.number + 1) + " im=0 mp=0"));

        // A load the game refuses: told, and no session event.
        g_fake_load_body = nullptr;
        g_fake_load_answer = false;
        heard.events.clear();
        CHECK(!load(game.root, loader));
        frame(game.app, 1);
        CHECK((heard.events.size() == 2 && heard.events[0] == "load 0 save games/mp_Russia1719_03_17.eu4"));

        // A loader without a file: the game's answer still goes back, nobody is told.
        alignas(8) static uint8_t empty_loader[0x30] = {};
        g_fake_load_answer = true;
        heard.events.clear();
        CHECK(load(game.root, empty_loader));
        frame(game.app, 1);
        CHECK(heard.events.size() == 1);

        // A load in work queued with run_on_main_thread runs after the frame's session
        // events: it is told in the next frame, before the session it began.
        g_fake_load_body = [&] {
            game.set_session(nullptr);
            for (int i = 0; i < 5; ++i) set_session(game.root, game.session);
        };
        static const auto load_in_work = load;
        static uint8_t* work_loader = loader;
        static uint8_t* work_root = game.root;
        CHECK(service->run_on_main_thread([](void*) { load_in_work(work_root, work_loader); }, nullptr) == ANVIL_OK);
        heard.events.clear();
        frame(game.app, 1);
        CHECK(heard.events.size() == 1);  // the work ran after the frame's events
        heard.events.clear();
        frame(game.app, 1);
        CHECK((heard.events.size() == 4 && heard.events[0] == "load 1 save games/mp_Russia1719_03_17.eu4" &&
              heard.events[1].rfind("session ended ", 0) == 0 && heard.events[2].rfind("session started ", 0) == 0));
        g_fake_load_body = nullptr;
    });

    co_yield "anvil-game: the main menu from the front end's state, not over a loading screen";
    anvil_test::guarded([&] {
        static const AnvilGameService* svc = service;
        static std::vector<int>* inside = new std::vector<int>;
        const uintptr_t vtable = image.address(0x1D5A8C8);
        std::memcpy(game.frontend, &vtable, sizeof(vtable));
        game.set_front_end_state(0);
        // Leaving the game for the menu: the session ends, the front end is the root's session.
        game.set_session(game.frontend);
        heard.events.clear();
        frame(game.app, 1);
        CHECK((heard.events.size() == 3 && heard.events[0].starts_with("session ended") && heard.events[1] == "main menu 1"));
        CHECK((service->main_menu() == 1 && contains(log, "anvil-game: main menu shown")));
        heard.events.clear();
        frame(game.app, 1);
        CHECK(heard.events.size() == 1);  // no change, no event

        // What is drawn inside an outer frame is the menu; inside a nested one (a save
        // loading, a game update) it is not, and afterwards it is again.
        g_inside_frame = [] { inside->push_back(svc->main_menu()); };
        frame(game.app, 1);
        frame(game.app, 0);
        g_inside_frame = nullptr;
        CHECK(((*inside == std::vector<int>{1, 0}) && service->main_menu() == 1));

        // The nation selection (state 3), and back.
        heard.events.clear();
        game.set_front_end_state(3);
        frame(game.app, 1);
        CHECK((heard.events.size() == 2 && heard.events[0] == "main menu 0" && service->main_menu() == 0));
        CHECK(contains(log, "anvil-game: main menu left (front end state 3)"));
        game.set_front_end_state(0);
        frame(game.app, 1);
        CHECK(service->main_menu() == 1);

        // A front end that cannot be read is not the menu.
        game.set_session(image.base + 0x10000);
        frame(game.app, 1);
        CHECK((service->main_menu() == 0 && contains(log, "anvil-game: main menu left (no front end)")));

        // A game: the front end is not read at all.
        game.set_session(game.frontend);
        frame(game.app, 1);
        CHECK(service->main_menu() == 1);
        heard.events.clear();
        game.set_session(game.session);
        frame(game.app, 1);
        CHECK((heard.events.size() == 3 && heard.events[0].starts_with("session started") && heard.events[1] == "main menu 0"));
        CHECK(service->main_menu() == 0);
    });

    co_yield "anvil-game: restart() writes the game's own flags after the next frame (ADR 0012)";
    anvil_test::guarded([&] {
        CHECK(ANVIL_GAME_HAS(service, restart));
        if (!ANVIL_GAME_HAS(service, restart)) return;
        constexpr uint32_t kClose = ANVIL_GAME_RESTART_CLOSE_CAMPAIGN;
        const auto flags = [&](uint8_t v) { return game.app[0x83] == v && game.app[0x84] == v; };
        // A single-player game, as the test before left it.
        game.set_session(game.session);
        frame(game.app, 1);
        AnvilGameSession s{};
        CHECK((service->session(&s) == 1 && !s.multiplayer));
        CHECK(service->restart(nullptr, 0) == ANVIL_ERROR_WRONG_PHASE);
        CHECK(service->restart(nullptr, 0x2) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(contains(log, "anvil-game: restart asked by an unknown caller: refused, a campaign runs, and closing it was not asked for"));
        frame(game.app, 1);
        CHECK((game.session[0x12E9] == 0 && flags(0)));

        // Multiplayer: refused, also with the flag.
        g_multiplayer = true;
        frame(game.app, 1);
        CHECK(service->restart(nullptr, kClose) == ANVIL_ERROR_WRONG_PHASE);
        g_multiplayer = false;
        frame(game.app, 1);

        // With the flag: the in-game loop's resign flag (+0x12E9) after the next frame, the application's flags untouched.
        AnvilGameSession closed{};
        CHECK(service->session(&closed) == 1);
        CHECK(service->restart(nullptr, kClose) == ANVIL_OK);
        CHECK(game.session[0x12E9] == 0);  // only queued
        frame(game.app, 1);
        CHECK((game.session[0x12E9] == 1 && flags(0)));
        CHECK(contains(log, "anvil-game: restart asked by an unknown caller: the game's Exit to Menu (session " +
                                std::to_string(closed.number) + ")"));

        // A plugin that turns Exit to Menu into a return: the main menu, then after
        // 30 frames of it the application's flags, and the main loop stops.
        game.session[0x12E9] = 0;
        const uintptr_t vtable = image.address(0x1D5A8C8);
        std::memcpy(game.frontend, &vtable, sizeof(vtable));
        game.set_front_end_state(0);
        game.set_session(game.frontend);
        for (uint32_t i = 0; i < anvil_game::kRestartMenuFrames; ++i) {
            CHECK(flags(0));
            frame(game.app, 1);
        }
        CHECK(flags(1));
        CHECK(contains(log, "anvil-game: restart asked by an unknown caller: application flags set (the main menu after the campaign); the game quits and starts again"));
        const uint64_t frames = game.frame_counter();
        const uint64_t published = service->frame_number();
        frame(game.app, 1);
        CHECK((game.frame_counter() == frames + 1 && service->frame_number() == published));  // quitting: nothing runs
        game.app[0x83] = game.app[0x84] = 0;

        // The nation selection: the flags in the next frame.
        game.set_front_end_state(3);
        frame(game.app, 1);
        CHECK(service->restart(nullptr, 0) == ANVIL_OK);
        frame(game.app, 1);
        CHECK((flags(1) && contains(log, "anvil-game: restart asked by an unknown caller: application flags set (no session); the game quits and starts again")));
        game.app[0x83] = game.app[0x84] = 0;
        game.set_front_end_state(0);
        frame(game.app, 1);
    });

    co_yield "anvil-game: out of sync from the handler and the game-speed object";
    anvil_test::guarded([&] {
        CHECK(ANVIL_GAME_HAS(service, out_of_sync));
        const auto oos_events = [&] {
            return std::count_if(heard.events.begin(), heard.events.end(), [](const std::string& e) { return e.starts_with("oos"); });
        };
        const uintptr_t root = reinterpret_cast<uintptr_t>(game.root);
        std::memcpy(image.base + 0x233FE78, &root, sizeof(root));
        game.set_session(game.session);
        game.set_date(58'860'240);
        frame(game.app, 1);
        AnvilGameSession s{};
        CHECK(service->session(&s) == 1);
        const std::string number = std::to_string(s.number);
        heard.events.clear();

        // The session has no handler yet, then one in sync.
        CHECK(service->out_of_sync() == 0);
        const uintptr_t handler = reinterpret_cast<uintptr_t>(game.oos_handler);
        std::memcpy(game.session + 0x4D8, &handler, sizeof(handler));
        frame(game.app, 1);
        CHECK((service->out_of_sync() == 0 && oos_events() == 0));

        game.oos_handler[8] = 1;
        frame(game.app, 1);
        CHECK(service->out_of_sync() == ANVIL_GAME_OOS_DETECTED);
        CHECK((contains(heard.events, "oos 0 to 1 in " + number) && oos_events() == 1));
        CHECK(contains(log, "anvil-game: out of sync: detected true, paused false (session " + number + ")"));
        frame(game.app, 1);
        CHECK(oos_events() == 1);

        game.speed[0x19] = 1;
        frame(game.app, 1);
        CHECK(service->out_of_sync() == (ANVIL_GAME_OOS_DETECTED | ANVIL_GAME_OOS_PAUSED));
        CHECK(contains(heard.events, "oos 1 to 3 in " + number));

        // The session ends with the flags up: the service says 0 and no event comes.
        heard.events.clear();
        alignas(16) static uint8_t other_session[0x4E0] = {};
        game.set_session(other_session);
        frame(game.app, 1);
        CHECK((service->out_of_sync() == 0 && service->session(nullptr) == 0 && oos_events() == 0));

        game.oos_handler[8] = 0;
        game.speed[0x19] = 0;
        std::memset(game.session + 0x4D8, 0, sizeof(handler));
        game.set_session(game.session);
        frame(game.app, 1);
        CHECK((service->session(nullptr) == 1 && service->out_of_sync() == 0));
    });

    co_yield "anvil-game: the game's write folder from PhysFS, once it is set";
    anvil_test::guarded([&] {
        CHECK(ANVIL_GAME_HAS(service, user_dir));
        if (!ANVIL_GAME_HAS(service, user_dir)) return;
        // PhysFS' call takes its state lock: a fault inside it goes on to the crash handler,
        // since a swallowed one would leave the lock held.
        g_write_dir_faults = true;
        CHECK(faults_through([](void* s) { (void)static_cast<const AnvilGameService*>(s)->user_dir(); },
                             const_cast<AnvilGameService*>(service)));
        g_write_dir_faults = false;
        // The string it answers is read under SEH: one that cannot be read costs the answer.
        g_write_dir = reinterpret_cast<const char*>(std::uintptr_t{0x10});
        CHECK(service->user_dir() == nullptr);
        g_write_dir = nullptr;
        CHECK(service->user_dir() == nullptr);
        g_write_dir = "";
        CHECK(service->user_dir() == nullptr);
        // A folder longer than MAX_PATH (-userdir with long paths on): given whole.
        static const std::string written =
            "C:/Users/Zo\xC3\xAB/Documents/Paradox Interactive/" + std::string(1200, 'd') + "/";
        static const std::string shorter =
            "C:/Users/Zo\xC3\xAB/Documents/Paradox Interactive/" + std::string(1100, 'd') + "/";
        // It grew between the measure and the copy: not given, asked again next time.
        g_write_dir = "D:/x/";
        g_write_dir_later = written.c_str();
        g_write_dir_switch = 1;
        CHECK(service->user_dir() == nullptr);
        CHECK((g_write_dir == written.c_str() && g_write_dir_switch == -1));
        // It got shorter: given at its copied length, not padded to the measured one (no NULs
        // after it, the trailing slash removed).
        g_write_dir_later = shorter.c_str();
        g_write_dir_switch = 1;
        const wchar_t* dir = service->user_dir();
        CHECK((g_write_dir == shorter.c_str() && g_write_dir_switch == -1));
        CHECK((dir != nullptr && std::wstring(dir) == L"C:\\Users\\Zo\u00EB\\Documents\\Paradox Interactive\\" + std::wstring(1100, L'd')));
        // Given once, it stays: the same string, whatever PhysFS says later.
        g_write_dir = "D:/other/";
        CHECK(service->user_dir() == dir);
        std::wstring from_thread;
        std::thread([&] { from_thread = service->user_dir(); }).join();
        CHECK(from_thread == dir);
        g_write_dir = nullptr;
        CHECK(service->user_dir() == dir);
    });

    co_yield "anvil-game: the write folder's path";
    anvil_test::guarded([&] {
        using anvil_game::user_dir_path;
        CHECK(user_dir_path("").empty());
        CHECK(user_dir_path("C:\\Games\\EU4\\\\") == L"C:\\Games\\EU4");
        CHECK(user_dir_path("C:/") == L"C:\\");
        CHECK(user_dir_path("\\\\server\\share/eu4") == L"\\\\server\\share\\eu4");
        CHECK(user_dir_path("C:/\xE6\x97\xA5\xE6\x9C\xAC") == L"C:\\\u65E5\u672C");
        // Not UTF-8: the ANSI code page, whatever it is, gives one character for the byte.
        CHECK(user_dir_path("C:/Zo\xEB").size() == 6);
    });

    co_yield "anvil-game: the speed from the root and the pause from the game-speed object";
    anvil_test::guarded([&] {
        CHECK((ANVIL_GAME_HAS(service, speed) && ANVIL_GAME_HAS(service, paused)));
        if (!ANVIL_GAME_HAS(service, paused)) return;
        const uintptr_t root = reinterpret_cast<uintptr_t>(game.root);
        std::memcpy(image.base + 0x233FE78, &root, sizeof(root));
        game.set_session(game.session);
        game.set_date(58'860'240);
        const auto set_speed = [&](int32_t value) { std::memcpy(game.root + 0x1E08, &value, sizeof(value)); };
        set_speed(1);
        frame(game.app, 1);
        int32_t speed = 0;
        uint32_t flags = 0xFF;
        CHECK((service->speed(&speed) == 1 && speed == 2 && service->speed(nullptr) == 1));
        CHECK((service->paused(&flags) == 0 && flags == 0 && service->paused(nullptr) == 0));

        // The player's pause keeps the speed.
        game.speed[0x48] = 1;
        frame(game.app, 1);
        CHECK((service->paused(&flags) == 1 && flags == ANVIL_GAME_PAUSE_PLAYER && service->paused(nullptr) == 1));
        CHECK((service->speed(&speed) == 1 && speed == 2));
        game.speed[0x48] = 0;

        // An entry in the game's pause list pauses a single-player game; multiplayer ignores the list.
        alignas(8) static uint8_t entry[8] = {};
        const uintptr_t begin = reinterpret_cast<uintptr_t>(entry), end = begin + sizeof(entry);
        std::memcpy(game.speed, &begin, sizeof(begin));
        std::memcpy(game.speed + 8, &end, sizeof(end));
        set_speed(4);
        frame(game.app, 1);
        CHECK((service->paused(&flags) == 1 && flags == ANVIL_GAME_PAUSE_GAME));
        CHECK((service->speed(&speed) == 1 && speed == 5));
        // Both pauses at once: one reason, the player's (the header's contract).
        game.speed[0x48] = 1;
        frame(game.app, 1);
        CHECK((service->paused(&flags) == 1 && flags == ANVIL_GAME_PAUSE_PLAYER));
        game.speed[0x48] = 0;
        frame(game.app, 1);
        CHECK((service->paused(&flags) == 1 && flags == ANVIL_GAME_PAUSE_GAME));
        g_multiplayer = true;
        frame(game.app, 1);
        CHECK((service->paused(&flags) == 0 && flags == 0 && service->speed(&speed) == 1 && speed == 5));
        g_multiplayer = false;
        std::memset(game.speed, 0, 16);

        // A value off the speed bar is no speed.
        set_speed(7);
        frame(game.app, 1);
        speed = -1;
        CHECK((service->speed(&speed) == 0 && speed == -1));

        // Without a session both answer 0, whatever the memory says.
        alignas(16) static uint8_t menu[0x420] = {};
        game.set_session(menu);
        set_speed(2);
        game.speed[0x48] = 1;
        frame(game.app, 1);
        flags = 0xFF;
        CHECK((service->speed(&speed) == 0 && speed == -1 && service->paused(&flags) == 0 && flags == 0));
        game.speed[0x48] = 0;
        set_speed(0);
        game.set_session(game.session);
        frame(game.app, 1);
    });

    co_yield "anvil-game: the GUI's keyboard from its text receiver and the shortcut editor";
    anvil_test::guarded([&] {
        CHECK(ANVIL_GAME_HAS(service, keyboard));
        if (!ANVIL_GAME_HAS(service, keyboard)) return;
        // The interface root's global, where gui_text_receiver points on Steam.
        constexpr uint32_t kGui = 0x23494F0;
        image.commit(kGui & ~0xFFFu, PAGE_READWRITE);
        uint32_t flags = 0xFF;
        image.put_pointer(kGui, 0);
        CHECK((service->keyboard(&flags) == 1 && flags == 0));
        alignas(16) static uint8_t gui[0x278] = {};
        image.put_pointer(kGui, reinterpret_cast<uintptr_t>(gui));
        CHECK((service->keyboard(&flags) == 1 && flags == 0 && service->keyboard(nullptr) == 1));
        const uintptr_t receiver = reinterpret_cast<uintptr_t>(gui + 0x100);
        std::memcpy(gui + 0x210, &receiver, sizeof(receiver));
        CHECK((service->keyboard(&flags) == 1 && flags == ANVIL_GAME_KEYBOARD_TEXT));
        // The shortcut editor on, but with no listener yet, takes nothing.
        gui[0x230] = 1;
        CHECK((service->keyboard(&flags) == 1 && flags == ANVIL_GAME_KEYBOARD_TEXT));
        const uint64_t listeners = 1;
        std::memcpy(gui + 0x248, &listeners, sizeof(listeners));
        CHECK((service->keyboard(&flags) == 1 && flags == (ANVIL_GAME_KEYBOARD_TEXT | ANVIL_GAME_KEYBOARD_SHORTCUT)));
        std::memset(gui + 0x210, 0, sizeof(receiver));
        gui[0x230] = 0;
        CHECK((service->keyboard(&flags) == 1 && flags == 0));
        // A pointer to nowhere is caught.
        image.put_pointer(kGui, 0x10);
        CHECK((service->keyboard(&flags) == 1 && flags == 0));
        image.put_pointer(kGui, 0);
    });

    co_yield "anvil-game.camera: the map camera, and a pan as the arrow keys make it";
    anvil_test::guarded([&] {
        const auto* cam = static_cast<const AnvilGameCameraService*>(
            bus.get_service(ANVIL_GAME_CAMERA_SERVICE, ANVIL_GAME_CAMERA_SERVICE_VERSION));
        CHECK((cam != nullptr && cam->size == sizeof(AnvilGameCameraService) && ANVIL_GAME_CAMERA_HAS(cam, view) &&
              ANVIL_GAME_CAMERA_HAS(cam, pan)));
        if (cam == nullptr) return;
        CHECK(contains(log, "anvil-game: service anvil-game.camera v1: arrows' speed scroll * 2.5 * clamp(height / 150, "
                            "1, 10), frame time at most 0.7"));
        // camera_pan's first bytes jump to a stand-in that records the call.
        using Pan = FakePan;
        uint8_t jump[12] = {0x48, 0xB8};  // mov rax, imm64; jmp rax
        const auto target = reinterpret_cast<uintptr_t>(&Pan::call);
        std::memcpy(jump + 2, &target, sizeof(target));
        jump[10] = 0xFF;
        jump[11] = 0xE0;
        std::memcpy(image.base + 0x109EF10, jump, sizeof(jump));
        FlushInstructionCache(GetCurrentProcess(), image.base + 0x109EF10, sizeof(jump));
        const auto put_float = [](uint8_t* at, float v) { std::memcpy(at, &v, sizeof(v)); };
        const auto close_to = [](float a, float b) { return std::fabs(a - b) < 1e-4f; };
        // The settings object's global, where camera_key_speed points on Steam; the scroll speed at +0xC8.
        constexpr uint32_t kSettings = 0x242BDE8;
        image.commit(kSettings & ~0xFFFu, PAGE_READWRITE);
        alignas(16) static uint8_t settings[0x100] = {};
        put_float(settings + 0xC8, 2.0f);
        image.put_pointer(kSettings, reinterpret_cast<uintptr_t>(settings));
        // The camera: its position +0x67C (its height +0x680), the point it looks at +0x688, the lock flag +0x758;
        // the idler holds it at +0x1200 and the frame time at +0x1658.
        alignas(16) static uint8_t camera[0x760] = {};
        for (int i = 0; i < 3; ++i) {
            put_float(camera + 0x67C + 4 * i, std::array{10.0f, 300.0f, 20.0f}[i]);
            put_float(camera + 0x688 + 4 * i, std::array{10.0f, 0.0f, 40.0f}[i]);
        }
        const auto set_camera = [&](uintptr_t c) { std::memcpy(game.session + 0x1200, &c, sizeof(c)); };
        set_camera(reinterpret_cast<uintptr_t>(camera));
        put_float(game.session + 0x1658, 0.016f);
        const uintptr_t root = reinterpret_cast<uintptr_t>(game.root);
        std::memcpy(image.base + 0x233FE78, &root, sizeof(root));
        game.set_session(game.session);
        game.set_date(58'860'240);
        frame(game.app, 1);
        CHECK(service->session(nullptr) == 1);

        // Off the moment: between frames, and arguments that are wrong anywhere.
        AnvilGameCameraView view{};
        view.size = sizeof(view);
        CHECK((cam->view(&view) == ANVIL_ERROR_WRONG_PHASE && cam->pan(1, 0) == ANVIL_ERROR_WRONG_PHASE));
        CHECK(cam->view(nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
        AnvilGameCameraView tiny{};
        tiny.size = 8;
        CHECK(cam->view(&tiny) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK((cam->pan(std::nanf(""), 0) == ANVIL_ERROR_INVALID_ARGUMENT &&
              cam->pan(0, INFINITY) == ANVIL_ERROR_INVALID_ARGUMENT));
        CHECK(Pan::calls == 0);

        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            AnvilGameCameraView now{};
            now.size = sizeof(now);
            CHECK((cam->view(&now) == ANVIL_OK && now.size == sizeof(now) && now.flags == 0));
            CHECK((now.position[0] == 10.0f && now.position[1] == 300.0f && now.position[2] == 20.0f));
            CHECK((now.look_at[0] == 10.0f && now.look_at[1] == 0.0f && now.look_at[2] == 40.0f));
            // A struct of an older header gets what its size covers.
            AnvilGameCameraView old{};
            old.size = offsetof(AnvilGameCameraView, look_at);
            old.look_at[0] = -1;
            old.flags = 77;
            CHECK((cam->view(&old) == ANVIL_OK && old.size == offsetof(AnvilGameCameraView, look_at)));
            CHECK((old.position[1] == 300.0f && old.look_at[0] == -1 && old.flags == 77));
            // A struct of a newer header: its size comes back as what was written.
            struct Newer {
                AnvilGameCameraView known;
                uint32_t later;
            } newer{};
            newer.known.size = sizeof(newer);
            newer.later = 77;
            CHECK((cam->view(&newer.known) == ANVIL_OK && newer.known.size == sizeof(AnvilGameCameraView) &&
                  newer.known.position[1] == 300.0f && newer.later == 77));
            std::thread([&] { CHECK(cam->view(&now) == ANVIL_ERROR_WRONG_PHASE); }).join();
            std::thread([&] { CHECK(cam->pan(1, 0) == ANVIL_ERROR_WRONG_PHASE); }).join();

            // (0, 0) does nothing; the right arrow at height 300 is scroll 2 * 2.5 * 300 / 150.
            CHECK((cam->pan(0, 0) == ANVIL_OK && Pan::calls == 0));
            CHECK((cam->pan(1, 0) == ANVIL_OK && Pan::calls == 1));
            CHECK((Pan::camera == camera && Pan::keys && close_to(Pan::vector[0], 10) && Pan::vector[1] == 0 &&
                  close_to(Pan::time, 0.016f)));
            CHECK((cam->pan(0.5f, -0.5f) == ANVIL_OK && close_to(Pan::vector[0], 5) && close_to(Pan::vector[1], -5)));
            // A longer vector is shortened to length 1.
            CHECK((cam->pan(3, 4) == ANVIL_OK && close_to(Pan::vector[0], 6) && close_to(Pan::vector[1], 8)));
            CHECK((cam->pan(-1e30f, 0) == ANVIL_OK && close_to(Pan::vector[0], -10) && Pan::vector[1] == 0));
            // The height's factor stays within [1, 10].
            put_float(camera + 0x680, 30.0f);
            CHECK((cam->pan(0, 1) == ANVIL_OK && Pan::vector[0] == 0 && close_to(Pan::vector[1], 5)));
            put_float(camera + 0x680, 3000.0f);
            CHECK((cam->pan(0, 1) == ANVIL_OK && close_to(Pan::vector[1], 50)));
            put_float(camera + 0x680, 300.0f);
            // The frame time is capped as the game caps it.
            put_float(game.session + 0x1658, 2.0f);
            CHECK((cam->pan(1, 0) == ANVIL_OK && close_to(Pan::time, 0.7f)));
            put_float(game.session + 0x1658, 0.016f);
            CHECK(Pan::calls == 7);

            // A locked camera says so and does not pan.
            camera[0x758] = 1;
            CHECK((cam->view(&now) == ANVIL_OK && now.flags == ANVIL_GAME_CAMERA_LOCKED));
            CHECK((cam->pan(1, 0) == ANVIL_ERROR_WRONG_PHASE && Pan::calls == 7));
            camera[0x758] = 0;
            // No camera yet, a camera to nowhere, no settings.
            set_camera(0);
            CHECK((cam->view(&now) == ANVIL_ERROR_WRONG_PHASE && cam->pan(1, 0) == ANVIL_ERROR_WRONG_PHASE));
            set_camera(0x10);
            CHECK((cam->view(&now) == ANVIL_ERROR_INTERNAL && cam->pan(1, 0) == ANVIL_ERROR_INTERNAL));
            set_camera(reinterpret_cast<uintptr_t>(camera));
            image.put_pointer(kSettings, 0);
            CHECK(cam->pan(1, 0) == ANVIL_ERROR_INTERNAL);
            // The view needs no settings.
            CHECK((cam->view(&now) == ANVIL_OK && now.position[1] == 300.0f));
            image.put_pointer(kSettings, reinterpret_cast<uintptr_t>(settings));
            CHECK(Pan::calls == 7);
            // A fault in the game's pan goes on to the crash handler: the pan writes the
            // camera field by field, so a swallowed fault would leave it half moved.
            Pan::fault = true;
            CHECK(faults_through([](void* c) { (void)static_cast<const AnvilGameCameraService*>(c)->pan(1, 0); },
                                 const_cast<AnvilGameCameraService*>(cam)));
            Pan::fault = false;
            CHECK((Pan::calls == 7 && cam->pan(1, 0) == ANVIL_OK && Pan::calls == 8));
        };
        frame(game.app, 1);
        CHECK(ran);
        set_camera(0);
    });

    co_yield "anvil-game.primitives: the game's allocator, strings, root, live date and console";
    anvil_test::guarded([&] {
        const auto* prim = static_cast<const AnvilGamePrimitivesService*>(
            bus.get_service(ANVIL_GAME_PRIMITIVES_SERVICE, ANVIL_GAME_PRIMITIVES_SERVICE_VERSION));
        CHECK((prim != nullptr && prim->size == sizeof(AnvilGamePrimitivesService) &&
              ANVIL_GAME_PRIMITIVES_HAS(prim, console)));
        CHECK(contains(log, "anvil-game: service anvil-game.primitives v1"));
        CHECK(bus.get_service(ANVIL_GAME_PRIMITIVES_SERVICE, ANVIL_GAME_PRIMITIVES_SERVICE_VERSION + 1) == nullptr);
        if (prim == nullptr) return;
        // The four game functions are handed out as they are: their addresses in the image.
        CHECK(reinterpret_cast<uintptr_t>(prim->alloc) == image.address(0x1A332D4));
        CHECK(reinterpret_cast<uintptr_t>(prim->free) == image.address(0x17394F0));
        CHECK(reinterpret_cast<uintptr_t>(prim->string_assign) == image.address(0x95110));
        CHECK(reinterpret_cast<uintptr_t>(prim->string_free) == image.address(0x95660));
        const auto jump = [&](uint32_t rva, const void* target) {
            image.put(rva, {0x48, 0xB8});
            image.put_pointer(rva + 2, reinterpret_cast<uintptr_t>(target));
            image.put(rva + 10, {0xFF, 0xE0});
        };
        jump(0x1A332D4, reinterpret_cast<const void*>(&fake_operator_new));
        jump(0x17394F0, reinterpret_cast<const void*>(&fake_operator_delete));
        jump(0x95110, reinterpret_cast<const void*>(&fake_string_assign));
        jump(0x95660, reinterpret_cast<const void*>(&fake_string_clear));
        jump(0x1721320, reinterpret_cast<const void*>(&fake_console_dispatch));

        // Called straight, from any thread.
        void* block = prim->alloc(0x40);
        CHECK((block != nullptr && FakePrimitives::news == 1));
        prim->free(block);
        prim->free(nullptr);
        CHECK(FakePrimitives::deletes == 1);
        AnvilGameString text{};
        text.capacity = 15;
        CHECK((prim->string_assign(&text, "short", 5) == &text && text.length == 5 && text.capacity == 15 &&
              std::string(text.text.buffer) == "short"));
        const std::string long_text = "a text longer than the sixteen bytes of the buffer";
        prim->string_assign(&text, long_text.data(), long_text.size());
        CHECK((text.length == long_text.size() && text.capacity >= 16 && fake_text(text) == long_text));
        prim->string_free(&text);
        CHECK((text.length == 0 && text.capacity == 15 && FakePrimitives::clears == 1));

        // The root from its global, and the live date in it.
        uintptr_t root = 0;
        CHECK(prim->root(nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK((prim->root(&root) == ANVIL_OK && root == reinterpret_cast<uintptr_t>(game.root)));
        AnvilGameDate date{};
        int32_t hours = 0;
        game.set_date(58'860'240 + 48);  // two days past the last frame's date
        CHECK((prim->date_now(&date, &hours) == ANVIL_OK && hours == 58'860'240 + 48));
        AnvilGameSession session{};
        CHECK(service->session(&session) == 1);
        CHECK((date.year == 1719 && date.month == 3 && date.day == 19 && date.session == session.number));
        AnvilGameDate as_of_frame{};
        CHECK((service->date(&as_of_frame) == 1 && as_of_frame.day == 17));  // date() keeps the frame's
        CHECK(prim->date_now(nullptr, nullptr) == ANVIL_OK);
        game.set_date(43'800'000 + 365 * 24);  // the root's date with no game
        CHECK(prim->date_now(&date, &hours) == ANVIL_ERROR_WRONG_PHASE);
        game.set_date(58'860'240);
        std::thread([&] {
            uintptr_t r = 0;
            int32_t h = 0;
            CHECK((prim->root(&r) == ANVIL_OK && prim->date_now(nullptr, &h) == ANVIL_OK && h == 58'860'240));
        }).join();
        image.put_pointer(0x233FE78, 0);
        CHECK((prim->root(&root) == ANVIL_ERROR_WRONG_PHASE && prim->date_now(nullptr, &hours) == ANVIL_ERROR_WRONG_PHASE));
        image.put_pointer(0x233FE78, reinterpret_cast<uintptr_t>(game.root));

        // The console: wrong arguments anywhere, then only after an outer frame on the main thread.
        const char* help[] = {"help"};
        char answer[64] = {};
        uint32_t length = 0;
        int32_t success = -1;
        const char* none[] = {nullptr};
        const char* empty[] = {""};
        std::vector<const char*> many(ANVIL_GAME_CONSOLE_MAX_TOKENS + 1, "echo");
        CHECK(prim->console(nullptr, 1, answer, sizeof answer, &length, &success) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(prim->console(help, 0, answer, sizeof answer, &length, &success) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(prim->console(many.data(), static_cast<uint32_t>(many.size()), answer, sizeof answer, &length,
                            &success) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(prim->console(none, 1, answer, sizeof answer, &length, &success) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(prim->console(empty, 1, answer, sizeof answer, &length, &success) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(prim->console(help, 1, nullptr, 8, &length, &success) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(prim->console(help, 1, answer, sizeof answer, &length, &success) == ANVIL_ERROR_WRONG_PHASE);
        CHECK((FakePrimitives::line.empty() && success == -1));

        constexpr uint32_t kManagerGlobal = 0x2357B58;
        image.commit(kManagerGlobal & ~0xFFFu, PAGE_READWRITE);
        alignas(16) static uint8_t manager[0x80] = {};
        FakePrimitives::manager = manager;
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            // Before the game made its console.
            CHECK(prim->console(help, 1, answer, sizeof answer, &length, &success) == ANVIL_ERROR_WRONG_PHASE);
            image.put_pointer(kManagerGlobal, reinterpret_cast<uintptr_t>(manager));
            FakePrimitives::assigns = FakePrimitives::clears = 0;
            // The game's answer as UTF-8, without its colour codes.
            CHECK(prim->console(help, 1, answer, sizeof answer, &length, &success) == ANVIL_OK);
            CHECK((success == 1 && std::string(answer) == "Commands: help, echo" && length == 20));
            CHECK(FakePrimitives::line == "help");
            // A long token and a long answer: the game's strings hold them outside their buffer.
            const char* echo[] = {"echo", "a token longer than sixteen bytes", "and", "more"};
            CHECK(prim->console(echo, 4, answer, sizeof answer, &length, &success) == ANVIL_OK);
            CHECK((success == 1 && std::string(answer) == "a token longer than sixteen bytes and more"));
            CHECK(FakePrimitives::line == "echo a token longer than sixteen bytes and more");
            // Cut at the caller's buffer; the length is the whole answer's. NULLs are allowed.
            char small[8] = {};
            CHECK(prim->console(echo, 4, small, sizeof small, &length, nullptr) == ANVIL_OK);
            CHECK((std::string(small) == "a token" && length == 42));
            CHECK(prim->console(echo, 4, nullptr, 0, nullptr, nullptr) == ANVIL_OK);
            // A command the game does not know: its own verdict and answer.
            const char* unknown[] = {"no_such_command"};
            CHECK(prim->console(unknown, 1, answer, sizeof answer, &length, &success) == ANVIL_OK);
            CHECK((success == 0 && std::string(answer) == "Unknown command: no_such_command"));
            // Every string built for a line was cleared again: the tokens and the answers.
            CHECK(FakePrimitives::assigns == 1 + 4 + 4 + 4 + 1);
            CHECK(FakePrimitives::clears == FakePrimitives::assigns + 5);
            // A fault inside the command goes on to the crash handler, as in the player's
            // console: the command may have changed the game and allocated (design.md, Faults).
            FakePrimitives::fault = true;
            CHECK(faults_through(
                [](void* p) {
                    const char* line[] = {"help"};
                    (void)static_cast<const AnvilGamePrimitivesService*>(p)->console(line, 1, nullptr, 0, nullptr,
                                                                                     nullptr);
                },
                const_cast<AnvilGamePrimitivesService*>(prim)));
            FakePrimitives::fault = false;
            // An answer that is not a string: ANVIL_ERROR_INTERNAL, logged, and the answer left alone.
            FakePrimitives::bad_answer = true;
            const int clears_before = FakePrimitives::clears;
            CHECK(prim->console(help, 1, answer, sizeof answer, &length, &success) == ANVIL_ERROR_INTERNAL);
            CHECK(FakePrimitives::clears == clears_before + 1);  // the token only
            FakePrimitives::bad_answer = false;
            CHECK((prim->console(help, 1, answer, sizeof answer, &length, &success) == ANVIL_OK && success == 1));
            // Off the main thread, also during the frame.
            std::thread([&] {
                char a[8];
                CHECK(prim->console(help, 1, a, sizeof a, nullptr, nullptr) == ANVIL_ERROR_WRONG_PHASE);
            }).join();
        };
        frame(game.app, 1);
        CHECK(ran);
        CHECK(contains(log, "anvil-game: console: the game's answer to 'help' was not a string; it is left as it is"));
        // Between frames again.
        CHECK(prim->console(help, 1, answer, sizeof answer, &length, &success) == ANVIL_ERROR_WRONG_PHASE);
        image.put_pointer(kManagerGlobal, 0);
    });

    co_yield "anvil-game: only anvil-game publishes its events";
    anvil_test::guarded([&] {
        AnvilPlugin& other = *start.handle("other");
        AnvilGameSession forged{};
        forged.size = sizeof(forged);
        forged.change = ANVIL_GAME_SESSION_STARTED;
        forged.ironman = 1;
        CHECK(host.publish(&other, ANVIL_GAME_EVENT_SESSION, &forged) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(host.publish(&other, "other.event", nullptr) == ANVIL_OK);
        CHECK(!changes.suspended(gp));
        CHECK(contains(log, "other: publish anvil-game.session refused: plugins publish only events named other.<name>"));
    });

    co_yield "anvil-game.world: reads on the main thread after an outer frame, in a session";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && world->size == sizeof(AnvilGameWorldService) &&
              ANVIL_GAME_WORLD_HAS(world, country_provinces) && ANVIL_GAME_WORLD_HAS(world, war_side) &&
              ANVIL_GAME_WORLD_HAS(world, province_modifier)));
        if (world == nullptr) return;
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        const uintptr_t root = reinterpret_cast<uintptr_t>(game.root);
        std::memcpy(image.base + 0x233FE78, &root, sizeof(root));
        game.set_session(game.session);
        FakeWorld::set(game.root, 0x1E60, game_tag("RUS", 0));
        FakeWorld::set(game.root, 0x1E68, game_tag("---", 0, 0, 0));
        game.set_date(58'860'240);
        frame(game.app, 1);
        CHECK(service->session(nullptr) == 1);

        // Off the moment: from here between frames, from a frame inside a game update, from another thread.
        AnvilGameTag tag{};
        AnvilGameProvince p{};
        p.size = sizeof(p);
        AnvilGameCountry c{};
        c.size = sizeof(c);
        CHECK((world->player(&tag) == ANVIL_ERROR_WRONG_PHASE && world->province_limit() == 0));
        AnvilGamePlayer tags_outside{};
        tags_outside.size = sizeof(tags_outside);
        CHECK(world->player_tags(&tags_outside) == ANVIL_ERROR_WRONG_PHASE);
        std::int32_t outside = 0;
        CHECK((world->modifier_id("land_morale", &outside) == ANVIL_ERROR_WRONG_PHASE &&
              world->country_modifier("RUS", 0, &outside) == ANVIL_ERROR_WRONG_PHASE &&
              world->province_modifier(1, 0, &outside) == ANVIL_ERROR_WRONG_PHASE));
        CHECK((world->province(1, &p) == ANVIL_ERROR_WRONG_PHASE && world->country("RUS", &c) == ANVIL_ERROR_WRONG_PHASE));
        static AnvilResult inside = ANVIL_OK;
        static const AnvilGameWorldService* world_inside = nullptr;
        world_inside = world;
        g_inside_frame = [] {
            AnvilGameTag t{};
            inside = world_inside->player(&t);
        };
        frame(game.app, 0);
        CHECK(inside == ANVIL_ERROR_WRONG_PHASE);
        inside = ANVIL_OK;
        frame(game.app, 1);
        CHECK(inside == ANVIL_ERROR_WRONG_PHASE);
        g_inside_frame = nullptr;

        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK(world->province_limit() == 4);
            std::thread([&] {
                AnvilGameTag t{};
                CHECK((world->player(&t) == ANVIL_ERROR_WRONG_PHASE && world->province_limit() == 0));
            }).join();

            AnvilGameTag me{};
            CHECK((world->player(&me) == ANVIL_OK && std::strcmp(me.text, "RUS") == 0));
            CHECK(world->player(nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);

            // The player's tags: a normal game, observe mode, an observer without a country, a short struct.
            CHECK(ANVIL_GAME_WORLD_HAS(world, player_tags));
            AnvilGamePlayer tags{};
            tags.size = sizeof(tags);
            CHECK((world->player_tags(&tags) == ANVIL_OK && tags.size == sizeof(tags) && tags.flags == 0));
            CHECK((std::strcmp(tags.tag.text, "RUS") == 0 && std::strcmp(tags.own.text, "RUS") == 0 &&
                  tags.observed.text[0] == 0));
            FakeWorld::set(game.root, 0x1E60, game_tag("O00", 2, 7));
            FakeWorld::set(game.root, 0x1E68, game_tag("TUR", 1));
            CHECK((world->player_tags(&tags) == ANVIL_OK && tags.flags == ANVIL_GAME_PLAYER_OBSERVER));
            CHECK((std::strcmp(tags.tag.text, "TUR") == 0 && std::strcmp(tags.own.text, "O00") == 0 &&
                  std::strcmp(tags.observed.text, "TUR") == 0));
            CHECK((world->player(&me) == ANVIL_OK && std::strcmp(me.text, "TUR") == 0));
            FakeWorld::set(game.root, 0x1E68, game_tag("---", 0, 0, 0));
            CHECK((world->player_tags(&tags) == ANVIL_OK && tags.flags == ANVIL_GAME_PLAYER_OBSERVER));
            CHECK((std::strcmp(tags.tag.text, "O00") == 0 && tags.observed.text[0] == 0));
            // Another country of the player's own (the console's `tag`) with an observed tag left over: as stored.
            FakeWorld::set(game.root, 0x1E60, game_tag("TUR", 1));
            FakeWorld::set(game.root, 0x1E68, game_tag("RUS", 0));
            CHECK((world->player_tags(&tags) == ANVIL_OK && tags.flags == 0 && std::strcmp(tags.tag.text, "TUR") == 0 &&
                  std::strcmp(tags.observed.text, "RUS") == 0));
            FakeWorld::set(game.root, 0x1E60, game_tag("RUS", 0));
            FakeWorld::set(game.root, 0x1E68, game_tag("---", 0, 0, 0));
            AnvilGamePlayer short_tags{};
            short_tags.size = offsetof(AnvilGamePlayer, own);
            std::memset(&short_tags.own, 0x5A, sizeof(short_tags.own));
            CHECK((world->player_tags(&short_tags) == ANVIL_OK && short_tags.size == offsetof(AnvilGamePlayer, own) &&
                  std::strcmp(short_tags.tag.text, "RUS") == 0 && short_tags.own.text[0] == 0x5A));
            short_tags.size = 2;
            CHECK(world->player_tags(&short_tags) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->player_tags(nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);

            AnvilGameProvince moskva{};
            moskva.size = sizeof(moskva);
            CHECK((world->province(1, &moskva) == ANVIL_OK && moskva.id == 1 && moskva.size == sizeof(moskva)));
            CHECK((std::strcmp(moskva.owner.text, "RUS") == 0 && std::strcmp(moskva.controller.text, "TUR") == 0));
            CHECK((moskva.base_tax == 15000 && moskva.base_production == 8000 && moskva.base_manpower == 9500));
            CHECK(moskva.flags == (ANVIL_GAME_PROVINCE_LAND | ANVIL_GAME_PROVINCE_CITY | ANVIL_GAME_PROVINCE_STATE));
            CHECK(moskva.values == (ANVIL_GAME_PROVINCE_VALUE_LOCAL_AUTONOMY | ANVIL_GAME_PROVINCE_VALUE_DEVASTATION |
                                    ANVIL_GAME_PROVINCE_VALUE_TRADE_POWER));
            CHECK((moskva.local_autonomy == 25000 && moskva.devastation == 12500 && moskva.trade_power == 34567));
            // Every province row of values.toml (values.inc): its symbol mapped and its offset read, with its
            // bit, which follows the row's place. Each gets a value of its own (within Moskva's autonomy
            // bounds), then the old one back.
            {
                std::uint32_t all = 0, n = 0;
#define ANVIL_GAME_PROVINCE_VALUE(field, bit, symbol, offset)                                         \
    {                                                                                                 \
        const std::int32_t mine = 40000 + 1000 * static_cast<std::int32_t>(n);                        \
        std::int32_t was = 0;                                                                         \
        std::memcpy(&was, fake.province(1) + (offset), sizeof was);                                   \
        FakeWorld::set(fake.province(1), (offset), mine);                                             \
        AnvilGameProvince row{};                                                                      \
        row.size = sizeof(row);                                                                       \
        CHECK((world->province(1, &row) == ANVIL_OK && (row.values & (bit)) != 0 && row.field == mine)); \
        FakeWorld::set(fake.province(1), (offset), was);                                              \
        CHECK(((bit) == (1u << n) && (all & (bit)) == 0));                                              \
        all |= (bit), ++n;                                                                            \
    }
#include "../plugins/anvil-game/src/values.inc"
#undef ANVIL_GAME_PROVINCE_VALUE
                CHECK(moskva.values == all);
            }
            AnvilGameProvince waste{};
            waste.size = sizeof(waste);
            CHECK((world->province(2, &waste) == ANVIL_OK && waste.owner.text[0] == 0 &&
                  waste.flags == (ANVIL_GAME_PROVINCE_LAND | ANVIL_GAME_PROVINCE_WASTELAND | ANVIL_GAME_PROVINCE_HRE |
                                  ANVIL_GAME_PROVINCE_COASTAL)));
            CHECK((waste.local_autonomy == 75000 && waste.devastation == 0 && waste.trade_power == 0));
            CHECK((world->province(3, &waste) == ANVIL_OK && waste.flags == 0));
            CHECK((world->province(0, &waste) == ANVIL_ERROR_NOT_FOUND && world->province(4, &waste) == ANVIL_ERROR_NOT_FOUND));
            CHECK(world->province(1, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
            // A struct as an older header knows it: nothing behind its size is written.
            struct Older {
                AnvilGameProvince known;
            } older{};
            std::memset(&older, 0xCC, sizeof(older));
            older.known.size = offsetof(AnvilGameProvince, owner);
            CHECK((world->province(1, &older.known) == ANVIL_OK && older.known.id == 1 &&
                  static_cast<uint8_t>(older.known.owner.text[0]) == 0xCC &&
                  older.known.size == offsetof(AnvilGameProvince, owner)));
            // A struct as a newer header knows it: its size comes back as what was written, so the caller
            // can tell its newer fields were not filled.
            struct Newer {
                AnvilGameProvince known;
                int32_t later;
            } newer{};
            newer.known.size = sizeof(newer);
            newer.later = 77;
            CHECK((world->province(1, &newer.known) == ANVIL_OK && newer.known.id == 1 &&
                  newer.known.size == sizeof(AnvilGameProvince) && newer.later == 77));
            AnvilGameCountry newer_country[2] = {};
            newer_country[0].size = sizeof(newer_country);
            CHECK((world->country("RUS", &newer_country[0]) == ANVIL_OK &&
                  newer_country[0].size == sizeof(AnvilGameCountry) && newer_country[1].size == 0));

            char name[64] = {};
            uint32_t length = 0;
            CHECK((world->province_name(1, name, sizeof(name), &length) == ANVIL_OK && std::strcmp(name, "Moskva") == 0 &&
                  length == 6));
            CHECK((world->province_name(2, name, sizeof(name), &length) == ANVIL_OK &&
                  std::string(name) == "S\xC3\xA3o Tom\xC3\xA9 and a name long enough for the heap"));
            CHECK((world->province_name(3, name, 5, &length) == ANVIL_OK && length == 6 &&
                  std::strcmp(name, "\xE5\x8C\x97") == 0));
            CHECK((world->province_name(3, nullptr, 0, &length) == ANVIL_OK && length == 6));
            CHECK(world->province_name(3, nullptr, 8, &length) == ANVIL_ERROR_INVALID_ARGUMENT);

            AnvilGameTag cores[4] = {};
            uint32_t count = 0;
            CHECK((world->province_cores(1, cores, 4, &count) == ANVIL_OK && count == 2 &&
                  std::strcmp(cores[1].text, "TUR") == 0));
            CHECK((world->province_cores(1, cores, 1, &count) == ANVIL_OK && count == 2));
            CHECK((world->province_cores(2, nullptr, 0, &count) == ANVIL_OK && count == 0));

            AnvilGameCountry rus{};
            rus.size = sizeof(rus);
            CHECK((world->country("rus", &rus) == ANVIL_OK && std::strcmp(rus.tag.text, "RUS") == 0 && rus.capital == 1 &&
                  rus.province_count == 2 && rus.flags == 0));
            CHECK(rus.values == (ANVIL_GAME_VALUE_TREASURY | ANVIL_GAME_VALUE_STABILITY | ANVIL_GAME_VALUE_PRESTIGE |
                                 ANVIL_GAME_VALUE_MANPOWER | ANVIL_GAME_VALUE_MONTHLY_INCOME));
            CHECK((rus.treasury == 123456 && rus.stability == 2000 && rus.prestige == -5500 && rus.manpower == 25000 &&
                  rus.monthly_income == 9750));
            // Every country row of values.toml, as the provinces' above.
            {
                std::uint32_t all = 0, n = 0;
#define ANVIL_GAME_COUNTRY_VALUE(field, bit, symbol, offset)                                       \
    {                                                                                              \
        const std::int32_t mine = -1000 - 1000 * static_cast<std::int32_t>(n);                     \
        std::int32_t was = 0;                                                                      \
        std::memcpy(&was, fake.rus + (offset), sizeof was);                                        \
        FakeWorld::set(fake.rus, (offset), mine);                                                  \
        AnvilGameCountry row{};                                                                    \
        row.size = sizeof(row);                                                                    \
        CHECK((world->country("RUS", &row) == ANVIL_OK && (row.values & (bit)) != 0 && row.field == mine)); \
        FakeWorld::set(fake.rus, (offset), was);                                                   \
        CHECK(((bit) == (1u << n) && (all & (bit)) == 0));                                           \
        all |= (bit), ++n;                                                                         \
    }
#include "../plugins/anvil-game/src/values.inc"
#undef ANVIL_GAME_COUNTRY_VALUE
                CHECK(rus.values == all);
            }
            AnvilGameCountry other{};
            other.size = sizeof(other);
            CHECK((world->country("TUR", &other) == ANVIL_OK && other.capital == 0 && other.province_count == 0));
            CHECK((world->country("O00", &other) == ANVIL_OK && other.flags == ANVIL_GAME_COUNTRY_OBSERVER));
            CHECK(world->country("XXX", &other) == ANVIL_ERROR_NOT_FOUND);
            CHECK((world->country("RU", &other) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country("R-S", &other) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country(nullptr, &other) == ANVIL_ERROR_INVALID_ARGUMENT));
            int32_t ids[4] = {};
            CHECK((world->country_provinces("RUS", ids, 4, &count) == ANVIL_OK && count == 2 && ids[0] == 1 && ids[1] == 3));
            CHECK((world->country_provinces("TUR", nullptr, 0, &count) == ANVIL_OK && count == 0));
            // The game's list: RUS, TUR and the observer, which is never listed.
            AnvilGameTag listed[4] = {};
            CHECK((world->countries(ANVIL_GAME_COUNTRIES_ALL, listed, 4, &count) == ANVIL_OK && count == 2 &&
                  std::strcmp(listed[0].text, "RUS") == 0 && std::strcmp(listed[1].text, "TUR") == 0));
            CHECK((world->countries(ANVIL_GAME_COUNTRIES_ON_MAP, listed, 4, &count) == ANVIL_OK && count == 1 &&
                  std::strcmp(listed[0].text, "RUS") == 0));
            listed[1] = AnvilGameTag{};
            CHECK((world->countries(ANVIL_GAME_COUNTRIES_ALL, listed, 1, &count) == ANVIL_OK && count == 2 &&
                  std::strcmp(listed[0].text, "RUS") == 0 && listed[1].text[0] == '\0'));
            CHECK((world->countries(ANVIL_GAME_COUNTRIES_ALL, nullptr, 0, &count) == ANVIL_OK && count == 2));
            CHECK(world->countries(2, listed, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->countries(ANVIL_GAME_COUNTRIES_ALL, nullptr, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT);
            // An entry whose own tag carries another index, or none, is not what it should be.
            FakeWorld::set(fake.tur, 0x20, game_tag("TUR", 2));
            CHECK(world->countries(ANVIL_GAME_COUNTRIES_ALL, listed, 4, &count) == ANVIL_ERROR_INTERNAL);
            // An entry whose tag says no country (the game's first one) is not listed.
            FakeWorld::set(fake.tur, 0x20, game_tag("", 1, 0, 0));
            CHECK((world->countries(ANVIL_GAME_COUNTRIES_ALL, listed, 4, &count) == ANVIL_OK && count == 1 &&
                  std::strcmp(listed[0].text, "RUS") == 0));
            FakeWorld::set(fake.tur, 0x20, game_tag("TUR", 1));
            fake.countries[1] = 0;
            CHECK(world->countries(ANVIL_GAME_COUNTRIES_ON_MAP, listed, 4, &count) == ANVIL_ERROR_INTERNAL);
            fake.countries[1] = reinterpret_cast<uintptr_t>(fake.tur);
            CHECK((world->countries(ANVIL_GAME_COUNTRIES_ALL, listed, 4, &count) == ANVIL_OK && count == 2));
            // Names and localised text, from the game's getters, in UTF-8 without the colour codes.
            char game_text[64] = {};
            uint32_t text_length = 0;
            g_name_flags = 0xFFFFFFFF;
            CHECK((world->country_name("rus", game_text, sizeof(game_text), &text_length) == ANVIL_OK &&
                  std::string(game_text) == "Russia" && text_length == 6 && g_name_flags == 0));
            CHECK((world->country_name("TUR", game_text, sizeof(game_text), &text_length) == ANVIL_OK &&
                  std::string(game_text) == "Devlet-i \xC3\x82liyye-i Osm\xC3\xA2niyye" && text_length == 29));
            CHECK((world->country_name("TUR", game_text, 11, &text_length) == ANVIL_OK && text_length == 29 &&
                  std::string(game_text) == "Devlet-i "));  // cut before the two bytes of the tenth character
            CHECK((world->country_adjective("RUS", game_text, sizeof(game_text), &text_length) == ANVIL_OK &&
                  std::string(game_text) == "Russian"));
            CHECK((world->country_adjective("TUR", nullptr, 0, &text_length) == ANVIL_OK && text_length == 7));
            CHECK(world->country_name("XXX", game_text, sizeof(game_text), &text_length) == ANVIL_ERROR_NOT_FOUND);
            CHECK((world->country_name("RU", game_text, sizeof(game_text), &text_length) ==
                      ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country_name(nullptr, game_text, sizeof(game_text), &text_length) ==
                      ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country_adjective("RUS", nullptr, 8, &text_length) == ANVIL_ERROR_INVALID_ARGUMENT));
            CHECK((world->localised("prestige", game_text, sizeof(game_text), &text_length) == ANVIL_OK &&
                  std::string(game_text) == "Prestige"));
            CHECK((world->localised("SUMMER_WAR", game_text, sizeof(game_text), &text_length) == ANVIL_OK &&
                  std::string(game_text) == "Guerre d'\xC3\xA9t\xC3\xA9 $NAME$"));
            CHECK(world->localised("NO_SUCH_KEY", game_text, sizeof(game_text), &text_length) ==
                  ANVIL_ERROR_NOT_FOUND);
            const std::string long_text_key(1025, 'K');
            CHECK((world->localised("", game_text, sizeof(game_text), &text_length) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->localised(nullptr, game_text, sizeof(game_text), &text_length) ==
                      ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->localised(long_text_key.c_str(), game_text, sizeof(game_text), &text_length) ==
                      ANVIL_ERROR_INVALID_ARGUMENT));
            // A getter that faults costs that answer, not the game.
            g_game_text_faults = true;
            CHECK((world->country_name("RUS", game_text, sizeof(game_text), &text_length) == ANVIL_ERROR_INTERNAL &&
                  world->country_adjective("RUS", game_text, sizeof(game_text), &text_length) ==
                      ANVIL_ERROR_INTERNAL &&
                  world->localised("prestige", game_text, sizeof(game_text), &text_length) == ANVIL_ERROR_INTERNAL));
            g_game_text_faults = false;
            CHECK(world->localised("prestige", game_text, sizeof(game_text), &text_length) == ANVIL_OK);

            uint64_t war_ids[4] = {};
            CHECK((world->war_ids(war_ids, 4, &count) == ANVIL_OK && count == 1 &&
                  war_ids[0] == reinterpret_cast<uintptr_t>(fake.war_a)));
            AnvilGameWar war{};
            war.size = sizeof(war);
            CHECK((world->war(war_ids[0], &war) == ANVIL_OK && war.id == war_ids[0] &&
                  std::strcmp(war.attacker.text, "RUS") == 0 && std::strcmp(war.defender.text, "TUR") == 0));
            CHECK((world->war(0x1000, &war) == ANVIL_ERROR_NOT_FOUND && world->war(war_ids[0], nullptr) == ANVIL_ERROR_INVALID_ARGUMENT));
            CHECK((world->war_name(war_ids[0], name, sizeof(name), &length) == ANVIL_OK && std::strcmp(name, "Great War") == 0));
            CHECK(world->war_name(0x1000, name, sizeof(name), &length) == ANVIL_ERROR_NOT_FOUND);
            CHECK((world->war_side(war_ids[0], ANVIL_GAME_WAR_ATTACKERS, cores, 4, &count) == ANVIL_OK && count == 2 &&
                  std::strcmp(cores[1].text, "O00") == 0));
            CHECK((world->war_side(war_ids[0], ANVIL_GAME_WAR_DEFENDERS, cores, 4, &count) == ANVIL_OK && count == 1 &&
                  std::strcmp(cores[0].text, "TUR") == 0));
            CHECK(world->war_side(war_ids[0], 2, cores, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT);

            std::int32_t morale = -1, local = -1, key_id = -1, value = 0;
            CHECK((world->modifier_id("land_morale", &morale) == ANVIL_OK && morale == 0));
            CHECK((world->modifier_id("local_tax_modifier", &local) == ANVIL_OK && local == 1));
            CHECK((world->modifier_id(fake.long_key.c_str(), &key_id) == ANVIL_OK && key_id == 2));
            CHECK(world->modifier_id("Land_Morale", &key_id) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->modifier_id("", &key_id) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->modifier_id(nullptr, &key_id) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->modifier_id("land_morale", nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK((world->country_modifier("rus", morale, &value) == ANVIL_OK && value == 750));
            CHECK((world->country_modifier("RUS", local, &value) == ANVIL_OK && value == -250));
            CHECK((world->province_modifier(1, local, &value) == ANVIL_OK && value == 100));
            CHECK((world->province_modifier(1, morale, &value) == ANVIL_OK && value == 0));
            CHECK(world->country_modifier("ZZZ", morale, &value) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->country_modifier("RUS", 3, &value) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->country_modifier("RUS", -1, &value) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->country_modifier(nullptr, morale, &value) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->country_modifier("RUS", morale, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->province_modifier(4, morale, &value) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->province_modifier(1, 3, &value) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->province_modifier(1, morale, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
            // A fault in the game's function costs that answer, and so do
            // modifiers that are being worked out.
            CHECK(world->country_modifier("RUS", 2, &value) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.rus, 0x28C8, int32_t{1});
            CHECK(world->country_modifier("RUS", morale, &value) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.rus, 0x28C8, int32_t{2});
            CHECK((world->country_modifier("RUS", morale, &value) == ANVIL_OK && value == 750));
        };
        frame(game.app, 1);
        CHECK(ran);

        // Memory that is not what it should be costs that answer only.
        ran = false;
        FakeWorld::set(fake.province(1), 0x20, 7);  // the entry holds another ID
        FakeWorld::set(fake.tur, 0x20, game_tag("SWE", 1));
        FakeWorld::set(fake.province(2), 0x490, uintptr_t{0x1000});
        FakeWorld::set(fake.province(2), 0x498, uintptr_t{0x1004});
        FakeWorld::set(fake.province(3), 0x28, uintptr_t{0x10});
        g_in_frame_handler = [&] {
            ran = true;
            AnvilGameProvince q{};
            q.size = sizeof(q);
            AnvilGameCountry r{};
            r.size = sizeof(r);
            uint32_t count = 0;
            char name[8] = {};
            CHECK((world->province(1, &q) == ANVIL_ERROR_INTERNAL && world->country("TUR", &r) == ANVIL_ERROR_INTERNAL));
            CHECK(world->province_cores(2, nullptr, 0, &count) == ANVIL_ERROR_INTERNAL);
            CHECK((world->province(3, &q) == ANVIL_ERROR_INTERNAL && world->province_name(3, name, 8, &count) == ANVIL_ERROR_INTERNAL));
            CHECK((world->province(2, &q) == ANVIL_OK && world->country("RUS", &r) == ANVIL_OK));
        };
        frame(game.app, 1);
        CHECK(ran);
        FakeWorld::set(fake.province(1), 0x20, 1);
        FakeWorld::set(fake.tur, 0x20, game_tag("TUR", 1));

        // A country value absent on a build: its bit is clear and the field 0.
        anvil_game::WorldLayout l;
        l.root = image.address(0x233FE78);
        l.countries_db = image.address(kCountriesDb);
        l.provinces = 0x1C90, l.provinces_end = 0x1C98, l.pointer_shift = 3;
        l.bucket_mask = 0x3F, l.bucket_stride = 0x18, l.buckets = 0x148, l.bucket_count = 0x154, l.compared = 3;
        l.countries = 0x118, l.country_index_shift = 32, l.country_tag = 0x20, l.tag_kind = 6, l.tag_valid = 7;
        l.observer_kind = 7, l.capital = 0x14B8, l.owned_count = 0x1344;
        l.treasury = 0xBB0;
        std::vector<uint64_t> no_wars;
        CHECK(anvil_game::read_war_ids(l, no_wars) == ANVIL_ERROR_NOT_DECLARED);
        std::int32_t no_modifier = 0;
        CHECK(anvil_game::read_modifier_id(l, "land_morale", no_modifier) == ANVIL_ERROR_NOT_DECLARED);
        CHECK(anvil_game::read_country_modifier(l, "RUS", 0, no_modifier) == ANVIL_ERROR_NOT_DECLARED);
        CHECK(anvil_game::read_province_modifier(l, 1, 0, no_modifier) == ANVIL_ERROR_NOT_DECLARED);
        AnvilGameCountry partial{};
        CHECK((anvil_game::read_country(l, "RUS", partial) == ANVIL_OK && partial.values == ANVIL_GAME_VALUE_TREASURY &&
              partial.treasury == 123456 && partial.stability == 0));
        // The country list is absent on a build: the list alone answers so.
        std::vector<AnvilGameTag> list;
        CHECK(anvil_game::read_countries(l, ANVIL_GAME_COUNTRIES_ALL, list) == ANVIL_ERROR_NOT_DECLARED);
        CHECK(anvil_game::read_countries(l, 2, list) == ANVIL_ERROR_INVALID_ARGUMENT);
        l.country_count = 0x100;
        CHECK((anvil_game::read_countries(l, ANVIL_GAME_COUNTRIES_ALL, list) == ANVIL_OK && list.size() == 2));
        // So are the text getters: their reads answer so, after the arguments.
        std::string absent_text;
        CHECK((anvil_game::read_country_text(l, "RUS", false, absent_text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_country_text(l, "RUS", true, absent_text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_localised(l, "prestige", absent_text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_localised(l, "", absent_text) == ANVIL_ERROR_INVALID_ARGUMENT));
        l.localise = &fake_localise;
        CHECK((anvil_game::read_localised(l, "prestige", absent_text) == ANVIL_OK && absent_text == "Prestige"));
        CHECK(anvil_game::read_localised(l, std::string_view("PRE\0STIGE", 9), absent_text) ==
              ANVIL_ERROR_INVALID_ARGUMENT);
    });

    co_yield "anvil-game.world: units and the selection";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && ANVIL_GAME_WORLD_HAS(world, selected_units)));
        if (world == nullptr) return;
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_units(game.session, image);
        game.set_session(game.session);
        frame(game.app, 1);

        uint64_t ids[4] = {};
        uint32_t count = 0;
        CHECK(world->country_units("RUS", ids, 4, &count) == ANVIL_ERROR_WRONG_PHASE);  // between frames
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK((world->country_units("RUS", ids, 4, &count) == ANVIL_OK && count == 2 && ids[0] == FakeWorld::kArmyId &&
                  ids[1] == FakeWorld::kNavyId));
            CHECK((world->country_units("rus", nullptr, 0, &count) == ANVIL_OK && count == 2));
            CHECK((world->country_units("TUR", ids, 4, &count) == ANVIL_OK && count == 0));
            CHECK(world->country_units("XXX", ids, 4, &count) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->country_units(nullptr, ids, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT);

            AnvilGameUnit army{};
            army.size = sizeof(army);
            CHECK((world->unit("RUS", FakeWorld::kArmyId, &army) == ANVIL_OK && army.size == sizeof(army) &&
                  army.kind == ANVIL_GAME_UNIT_ARMY && army.id == FakeWorld::kArmyId &&
                  std::strcmp(army.country.text, "RUS") == 0 && army.location == 1 &&
                  army.mission == ANVIL_GAME_MISSION_DRILL && army.subunits == 3 && army.strength == 2500 &&
                  army.leader == FakeWorld::kLeaderId));
            // A struct whose size does not cover its own size field is refused,
            // as the other reads refuse it, instead of an ANVIL_OK with nothing in it.
            AnvilGameUnit unsized{};
            CHECK((world->unit("RUS", FakeWorld::kArmyId, &unsized) == ANVIL_ERROR_INVALID_ARGUMENT && unsized.id == 0));
            AnvilGameUnit navy{};
            navy.size = sizeof(navy);
            CHECK((world->unit("RUS", FakeWorld::kNavyId, &navy) == ANVIL_OK && navy.kind == ANVIL_GAME_UNIT_NAVY &&
                  navy.location == 3 && navy.mission == ANVIL_GAME_MISSION_NONE && navy.subunits == 0 &&
                  navy.strength == 0 && navy.leader == 0));
            // A caller built against a shorter struct gets only that much.
            AnvilGameUnit shorter{};
            shorter.size = offsetof(AnvilGameUnit, location);
            shorter.location = 77;
            CHECK((world->unit("RUS", FakeWorld::kArmyId, &shorter) == ANVIL_OK && shorter.kind == ANVIL_GAME_UNIT_ARMY &&
                  shorter.location == 77));
            CHECK((world->unit("TUR", FakeWorld::kArmyId, &army) == ANVIL_ERROR_NOT_FOUND &&
                  world->unit("RUS", 777, &army) == ANVIL_ERROR_NOT_FOUND &&
                  world->unit("RUS", FakeWorld::kArmyId, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT));

            char name[32] = {};
            uint32_t length = 0;
            CHECK((world->unit_name("RUS", FakeWorld::kArmyId, name, sizeof(name), &length) == ANVIL_OK &&
                  std::strcmp(name, "1st Army") == 0 && length == 8));
            CHECK((world->unit_name("RUS", FakeWorld::kNavyId, name, 4, &length) == ANVIL_OK &&
                  std::strcmp(name, "1st") == 0 && length == 9));
            CHECK((world->unit_leader_name("RUS", FakeWorld::kArmyId, name, sizeof(name), &length) == ANVIL_OK &&
                  std::strcmp(name, "Sheremetev") == 0));
            CHECK(world->unit_leader_name("RUS", FakeWorld::kNavyId, name, sizeof(name), &length) == ANVIL_ERROR_NOT_FOUND);

            AnvilGameUnitRef selected[4] = {};
            CHECK((world->selected_units(selected, 4, &count) == ANVIL_OK && count == 2 &&
                  selected[0].id == FakeWorld::kNavyId && selected[0].kind == ANVIL_GAME_UNIT_NAVY &&
                  selected[1].id == FakeWorld::kArmyId && std::strcmp(selected[1].country.text, "RUS") == 0));
            CHECK((world->selected_units(nullptr, 0, &count) == ANVIL_OK && count == 2));
        };
        frame(game.app, 1);
        CHECK(ran);

        // A mission whose getter computes, a kind getter outside the game, a
        // session without a map input.
        ran = false;
        fake.drill_vtable[10] = image.address(FakeWorld::kComputed);
        fake.navy_vtable[1] = reinterpret_cast<uintptr_t>(&fake_frame_body);
        FakeWorld::set(game.session, 0x1B80, uintptr_t{0});
        g_in_frame_handler = [&] {
            ran = true;
            AnvilGameUnit u{};
            u.size = sizeof(u);
            CHECK((world->unit("RUS", FakeWorld::kArmyId, &u) == ANVIL_OK && u.mission == ANVIL_GAME_MISSION_UNKNOWN));
            CHECK(world->unit("RUS", FakeWorld::kNavyId, &u) == ANVIL_ERROR_INTERNAL);
            AnvilGameUnitRef selected[4] = {};
            CHECK((world->selected_units(selected, 4, &count) == ANVIL_OK && count == 0));
        };
        frame(game.app, 1);
        CHECK(ran);
        g_in_frame_handler = nullptr;

        // Absent on a build: NOT_DECLARED.
        anvil_game::WorldLayout l;
        std::vector<uint64_t> none;
        std::vector<AnvilGameUnitRef> no_selection;
        CHECK((anvil_game::read_country_units(l, "RUS", none) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_selected_units(l, no_selection) == ANVIL_ERROR_NOT_DECLARED));

        const uint8_t zero[] = {0x33, 0xC0, 0xC3}, five[] = {0xB8, 0x05, 0x00, 0x00, 0x00, 0xC3},
                      other[] = {0x8B, 0x41, 0x08, 0xC3, 0x00, 0x00}, no_ret[] = {0xB8, 0x05, 0x00, 0x00, 0x00, 0x90};
        int64_t value = -1;
        CHECK((anvil_game::decode_constant_getter(zero, sizeof zero, value) && value == 0));
        CHECK((anvil_game::decode_constant_getter(five, sizeof five, value) && value == 5));
        CHECK((!anvil_game::decode_constant_getter(other, sizeof other, value) &&
              !anvil_game::decode_constant_getter(no_ret, sizeof no_ret, value) &&
              !anvil_game::decode_constant_getter(five, 3, value)));
    });

    co_yield "anvil-game.world: a lookup by id reads up to its unit or war, not the whole list";
    anvil_test::guarded([&] {
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_units(game.session, image);
        const uintptr_t root = reinterpret_cast<uintptr_t>(game.root);
        std::memcpy(image.base + 0x233FE78, &root, sizeof(root));
        anvil_game::WorldLayout l;
        l.root = image.address(0x233FE78);
        l.countries_db = image.address(kCountriesDb);
        l.bucket_mask = 0x3F, l.bucket_stride = 0x18, l.buckets = 0x148, l.bucket_count = 0x154, l.compared = 3;
        l.countries = 0x118, l.country_index_shift = 32, l.country_tag = 0x20, l.tag_kind = 6, l.tag_valid = 7;
        l.list_head = 0, l.list_count = 0x10, l.node_object = 0, l.node_next = 0x10, l.units = 0xD18, l.unit_id = 0x20;
        l.wars = 0x1E30, l.war_count = 0x1E3C, l.war_attacker = 0x150, l.war_defender = 0x158, l.war_name = 0x28;

        // RUS with 100 armies: the fake's army, each with an id of its own.
        constexpr uint32_t kUnits = 100;
        struct alignas(8) Army {
            uint8_t bytes[0x260];
        };
        struct alignas(8) Node {
            uint8_t bytes[0x20];
        };
        auto& armies = *new std::vector<Army>(kUnits);
        auto& nodes = *new std::vector<Node>(kUnits);
        for (uint32_t i = 0; i < kUnits; ++i) {
            std::memcpy(armies[i].bytes, fake.army, sizeof fake.army);
            FakeWorld::set(armies[i].bytes, 0x20, 0x0000100000000036ull + (uint64_t{i} << 32));
            FakeWorld::set(nodes[i].bytes, 0, reinterpret_cast<uintptr_t>(armies[i].bytes));
            FakeWorld::set(nodes[i].bytes, 0x10,
                           i + 1 < kUnits ? reinterpret_cast<uintptr_t>(nodes[i + 1].bytes) : uintptr_t{0});
        }
        FakeWorld::set(fake.rus, 0xD18, reinterpret_cast<uintptr_t>(nodes[0].bytes));
        FakeWorld::set(fake.rus, 0xD18 + 0x10, int32_t{kUnits});

        std::vector<uint64_t> ids;
        const auto reads = [] { return anvil_game::guarded_reads().reads; };
        uint64_t at = reads();
        CHECK((anvil_game::read_country_units(l, "RUS", ids) == ANVIL_OK && ids.size() == kUnits));
        const uint64_t listing = reads() - at;
        // One read per node (its object and next node together) and one per unit's id.
        CHECK(listing <= 2 * kUnits + 16);

        // A unit's name by its id: the walk stops at it, so the first unit costs the same in any list,
        // and the cost grows with the unit's place in the list, by a node and an id each.
        std::string name;
        std::vector<uint64_t> cost;
        for (const uint64_t id : ids) {
            at = reads();
            CHECK(anvil_game::read_unit_name(l, "RUS", id, name) == ANVIL_OK);
            cost.push_back(reads() - at);
        }
        CHECK((cost.size() == kUnits && cost.front() <= 16 && cost.back() - cost.front() == 2 * (kUnits - 1)));
        // Every unit of the country, one by one: n * n reads, where reading the whole list each time made it
        // 2.5 * n * n (the list, then the ids up to the unit).
        uint64_t all = 0;
        for (const uint64_t c : cost) all += c;
        CHECK(all <= uint64_t{kUnits} * kUnits + 16 * kUnits);
        // A unit that is not there reads the whole list once, and a broken list after the unit does not matter.
        at = reads();
        CHECK(anvil_game::read_unit_name(l, "RUS", 777, name) == ANVIL_ERROR_NOT_FOUND);
        CHECK((reads() - at >= 2 * kUnits && reads() - at <= cost.back()));
        FakeWorld::set(nodes[kUnits - 1].bytes, 0x10, uintptr_t{0x10});  // an unreadable next node
        CHECK((anvil_game::read_unit_name(l, "RUS", ids.front(), name) == ANVIL_OK &&
              anvil_game::read_unit_name(l, "RUS", 777, name) == ANVIL_ERROR_INTERNAL &&
              anvil_game::read_country_units(l, "RUS", ids) == ANVIL_ERROR_INTERNAL));
        FakeWorld::set(nodes[kUnits - 1].bytes, 0x10, uintptr_t{0});
        // A loop ends at the list's limit as garbage.
        FakeWorld::set(nodes[kUnits - 1].bytes, 0x10, reinterpret_cast<uintptr_t>(nodes[0].bytes));
        CHECK(anvil_game::read_unit_name(l, "RUS", 777, name) == ANVIL_ERROR_INTERNAL);
        FakeWorld::set(nodes[kUnits - 1].bytes, 0x10, uintptr_t{0});

        // 200 running wars, the fake's two first: a war is compared a block of 64 at a time up to it, so the
        // first copies one block of the list and the last all of it, and none allocates.
        constexpr int32_t kWars = 200;
        auto& wars = *new std::vector<uintptr_t>(kWars);
        for (int32_t i = 0; i < kWars; ++i) wars[i] = 0x10000 + 0x1000 * static_cast<uintptr_t>(i);
        wars[0] = reinterpret_cast<uintptr_t>(fake.war_a);
        wars[kWars - 1] = reinterpret_cast<uintptr_t>(fake.war_b);
        FakeWorld::set(game.root, 0x1E30, reinterpret_cast<uintptr_t>(wars.data()));
        FakeWorld::set(game.root, 0x1E3C, kWars);
        const auto bytes = [] { return anvil_game::guarded_reads().bytes; };
        AnvilGameWar war{};
        uint64_t from = bytes();
        CHECK((anvil_game::read_war(l, wars[0], war) == ANVIL_OK && std::strcmp(war.attacker.text, "RUS") == 0));
        const uint64_t first = bytes() - from;
        from = bytes();
        CHECK((anvil_game::read_war(l, wars[kWars - 1], war) == ANVIL_OK && std::strcmp(war.attacker.text, "TUR") == 0));
        const uint64_t last = bytes() - from;
        CHECK(last - first == (kWars - 64) * 8);
        CHECK(anvil_game::read_war(l, 0x1000, war) == ANVIL_ERROR_NOT_FOUND);
        // What anvil-game's daily pass reads of a war it has just listed: the war alone, no lookup.
        from = bytes();
        CHECK((anvil_game::read_listed_war(l, wars[kWars - 1], war) == ANVIL_OK && bytes() - from == 16));
        FakeWorld::set(game.root, 0x1E3C, int32_t{1});
        FakeWorld::set(game.root, 0x1E30, reinterpret_cast<uintptr_t>(fake.wars));
    });

    co_yield "anvil-game.world: rulers, flags and variables";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && ANVIL_GAME_WORLD_HAS(world, province_variable_names)));
        if (world == nullptr) return;
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_rulers(game.root, image);
        game.set_session(game.session);
        frame(game.app, 1);
        AnvilGameSession session{};
        CHECK(service->session(&session) == 1);

        AnvilGameMonarch m{};
        m.size = sizeof(m);
        CHECK(world->monarch("RUS", ANVIL_GAME_MONARCH_RULER, &m) == ANVIL_ERROR_WRONG_PHASE);  // between frames
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK((world->monarch("rus", ANVIL_GAME_MONARCH_RULER, &m) == ANVIL_OK && m.size == sizeof(m) &&
                  m.kind == ANVIL_GAME_MONARCH_RULER && m.id == FakeWorld::kRulerId &&
                  std::strcmp(m.country.text, "RUS") == 0 && m.flags == 0 && m.adm == 6 && m.dip == 4 && m.mil == 5 &&
                  m.claim == 0 && m.leader == FakeWorld::kLeaderId));
            CHECK((m.birth.year == 1672 && m.birth.month == 6 && m.birth.day == 9 && m.birth.session == session.number &&
                  m.birth.size == sizeof(AnvilGameDate)));
            AnvilGameMonarch c{};
            c.size = sizeof(c);
            CHECK((world->monarch("RUS", ANVIL_GAME_MONARCH_CONSORT, &c) == ANVIL_OK &&
                  c.flags == ANVIL_GAME_MONARCH_FEMALE && c.leader == 0));
            // The game's placeholder heir is "none", and so is a null pointer.
            CHECK(world->monarch("RUS", ANVIL_GAME_MONARCH_HEIR, &c) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->monarch("TUR", ANVIL_GAME_MONARCH_CONSORT, &c) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->monarch("XXX", ANVIL_GAME_MONARCH_RULER, &c) == ANVIL_ERROR_NOT_FOUND);
            CHECK((world->monarch("RUS", 3, &c) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->monarch(nullptr, 0, &c) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->monarch("RUS", 0, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT));
            CHECK((world->monarch("TUR", ANVIL_GAME_MONARCH_RULER, &c) == ANVIL_OK && c.flags == ANVIL_GAME_MONARCH_REGENCY));
            CHECK((world->monarch("TUR", ANVIL_GAME_MONARCH_HEIR, &c) == ANVIL_OK && c.claim == 75000));
            // A caller built against a shorter struct gets only that much.
            AnvilGameMonarch shorter{};
            shorter.size = offsetof(AnvilGameMonarch, birth);
            shorter.leader = 77;
            CHECK((world->monarch("RUS", 0, &shorter) == ANVIL_OK && shorter.mil == 5 && shorter.leader == 77));

            char text[32] = {};
            uint32_t length = 0;
            CHECK((world->monarch_name("RUS", ANVIL_GAME_MONARCH_RULER, text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "Pyotr I") == 0 && length == 7));
            CHECK(world->monarch_name("RUS", ANVIL_GAME_MONARCH_HEIR, text, sizeof text, &length) == ANVIL_ERROR_NOT_FOUND);
            CHECK((world->monarch_dynasty("RUS", ANVIL_GAME_MONARCH_CONSORT, text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "Romanov") == 0));
            // A regency council shows its heir's dynasty, a queen regent her own.
            CHECK((world->monarch_dynasty("TUR", ANVIL_GAME_MONARCH_RULER, text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "Osmanoglu") == 0));
            fake.monarch_vtable[0x60 / 8] = image.address(FakeWorld::kQueenRegent);
            CHECK((world->monarch_dynasty("TUR", ANVIL_GAME_MONARCH_RULER, text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "Romanov") == 0));
            fake.monarch_vtable[0x60 / 8] = reinterpret_cast<uintptr_t>(&fake_frame_body);  // not a getter of the game
            CHECK((world->monarch_dynasty("TUR", ANVIL_GAME_MONARCH_RULER, text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "Romanov") == 0));
            fake.monarch_vtable[0x60 / 8] = image.address(FakeWorld::kNotQueenRegent);

            std::int32_t id = -1;
            CHECK((world->flag_id("great_northern_war", &id) == ANVIL_OK && id == 2));
            CHECK((world->flag_id("Great_Northern_War", &id) == ANVIL_ERROR_NOT_FOUND &&
                  world->flag_id("", &id) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->flag_id("x", nullptr) == ANVIL_ERROR_INVALID_ARGUMENT));
            CHECK((world->flag_name(3, text, sizeof text, &length) == ANVIL_OK && std::strcmp(text, "met_the_tsar") == 0));
            CHECK((world->flag_name(4, text, sizeof text, &length) == ANVIL_ERROR_NOT_FOUND &&
                  world->flag_name(-1, text, sizeof text, &length) == ANVIL_ERROR_NOT_FOUND));
            AnvilGameFlag flags[4] = {};
            uint32_t count = 0;
            CHECK((world->country_flags("RUS", flags, 4, &count) == ANVIL_OK && count == 2 && flags[0].id == 0 &&
                  flags[1].id == 2 && flags[1].date.year == 1700 && flags[1].date.month == 8 && flags[1].date.day == 19 &&
                  flags[1].date.session == session.number));
            CHECK((world->country_flags("RUS", flags, 1, &count) == ANVIL_OK && count == 2));
            CHECK((world->country_flags("TUR", nullptr, 0, &count) == ANVIL_OK && count == 0));
            CHECK(world->country_flags("XXX", flags, 4, &count) == ANVIL_ERROR_NOT_FOUND);
            // A province's own flags and its permanent ones, each once.
            CHECK((world->province_flags(1, flags, 4, &count) == ANVIL_OK && count == 2 && flags[0].id == 1 &&
                  flags[0].date.year == 1701 && flags[1].id == 3 && flags[1].date.year == 1651));
            CHECK(world->province_flags(4, flags, 4, &count) == ANVIL_ERROR_NOT_FOUND);
            CHECK((world->monarch_flags("RUS", ANVIL_GAME_MONARCH_RULER, flags, 4, &count) == ANVIL_OK && count == 1 &&
                  flags[0].id == 3 && flags[0].date.year == 1697));
            CHECK(world->monarch_flags("RUS", ANVIL_GAME_MONARCH_HEIR, flags, 4, &count) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->monarch_flags("RUS", 7, flags, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK((world->global_flags(flags, 4, &count) == ANVIL_OK && count == 1 && flags[0].id == 2));

            std::int32_t value = 0;
            CHECK((world->country_variable("RUS", "treasury_plan", &value) == ANVIL_OK && value == 2500));
            CHECK((world->country_variable("RUS", fake.long_variable.c_str(), &value) == ANVIL_OK && value == -1000));
            CHECK((world->country_variable("RUS", "Treasury_Plan", &value) == ANVIL_ERROR_NOT_FOUND &&
                  world->country_variable("RUS", "", &value) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country_variable("RUS", "x", nullptr) == ANVIL_ERROR_INVALID_ARGUMENT));
            CHECK(world->province_variable(1, "treasury_plan", &value) == ANVIL_ERROR_NOT_FOUND);
            char names[64] = {};
            const std::string all = std::string("treasury_plan") + '\0' + fake.long_variable + '\0';
            CHECK((world->country_variable_names("RUS", names, sizeof names, &length) == ANVIL_OK &&
                  length == all.size() && std::memcmp(names, all.data(), all.size()) == 0));
            std::memset(names, 0x7F, sizeof names);
            CHECK((world->country_variable_names("RUS", names, 20, &length) == ANVIL_OK && length == all.size() &&
                  std::strcmp(names, "treasury_plan") == 0 && names[14] == 0x7F));  // whole names only
            CHECK((world->country_variable_names("RUS", nullptr, 0, &length) == ANVIL_OK && length == all.size()));
            CHECK((world->province_variable_names(1, names, sizeof names, &length) == ANVIL_OK && length == 0));
            CHECK(world->country_variable_names("RUS", nullptr, 4, &length) == ANVIL_ERROR_INVALID_ARGUMENT);
            // Names in Windows-1252, as the game's files write them: the UTF-8 the names' calls
            // give finds them again, and so do the game's own bytes.
            FakeWorld::set_key(fake.flag_names[3], "\xE9tat_\x80");
            CHECK((world->flag_name(3, text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "\xC3\xA9tat_\xE2\x82\xAC") == 0));
            id = -1;
            CHECK((world->flag_id(text, &id) == ANVIL_OK && id == 3));
            id = -1;
            CHECK((world->flag_id("\xE9tat_\x80", &id) == ANVIL_OK && id == 3));
            CHECK(world->flag_id("\xC3\xA9tat", &id) == ANVIL_ERROR_NOT_FOUND);
            FakeWorld::set_key(fake.flag_names[3], fake.flag_texts[3]);
            FakeWorld::set_key(fake.variable_nodes[0] + 0x10, "pr\xEAt_plan");
            CHECK((world->country_variable_names("RUS", names, sizeof names, &length) == ANVIL_OK &&
                  std::strcmp(names, "pr\xC3\xAAt_plan") == 0));
            value = 0;
            CHECK((world->country_variable("RUS", names, &value) == ANVIL_OK && value == 2500));
            value = 0;
            CHECK((world->country_variable("RUS", "pr\xEAt_plan", &value) == ANVIL_OK && value == 2500));
            FakeWorld::set_key(fake.variable_nodes[0] + 0x10, "treasury_plan");
            // A variable list cut short costs that answer.
            FakeWorld::set(fake.rus, 0x330 + 0x20, uint64_t{3});
            CHECK(world->country_variable("RUS", "treasury_plan", &value) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.rus, 0x330 + 0x20, uint64_t{2});
        };
        frame(game.app, 1);
        CHECK(ran);
        g_in_frame_handler = nullptr;

        // Absent on a build: NOT_DECLARED.
        anvil_game::WorldLayout l;
        AnvilGameMonarch none{};
        std::vector<anvil_game::FlagEntry> no_flags;
        std::vector<anvil_game::VariableEntry> no_variables;
        std::int32_t no_id = 0;
        CHECK((anvil_game::read_monarch(l, "RUS", 0, none) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_flag_id(l, "x", no_id) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_global_flags(l, no_flags) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_country_variables(l, "RUS", no_variables) == ANVIL_ERROR_NOT_DECLARED));

        const uint8_t no[] = {0x32, 0xC0, 0xC3}, yes[] = {0xB0, 0x01, 0xC3}, other[] = {0x8A, 0x41, 0x08};
        bool flag = true;
        CHECK((anvil_game::decode_bool_getter(no, sizeof no, flag) && !flag));
        CHECK((anvil_game::decode_bool_getter(yes, sizeof yes, flag) && flag));
        CHECK((!anvil_game::decode_bool_getter(other, sizeof other, flag) && !anvil_game::decode_bool_getter(no, 2, flag)));
    });

    co_yield "anvil-game.world: a variable by its name, from its bucket";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && ANVIL_GAME_WORLD_HAS(world, province_variable_names)));
        if (world == nullptr) return;
        // The game's hash: 32-bit FNV-1, the bytes sign-extended (values from an independent computation).
        CHECK((anvil_game::variable_name_hash("") == 0x811C9DC5u &&
              anvil_game::variable_name_hash("treasury_plan") == 0x802BEA24u &&
              anvil_game::variable_name_hash("pr\xEAt_plan") == 0xC3A55CCDu &&
              anvil_game::variable_name_hash(std::string_view("treasury_plan\0x", 15)) == 0x802BEA24u));
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_rulers(game.root, image);
        game.set_session(game.session);
        frame(game.app, 1);

        // Kazan (province 2): 300 variables over 64 buckets, names on the heap, one in Windows-1252.
        FakeVariableMap& map = *new FakeVariableMap;
        for (int i = 0; i < 300; ++i) {
            char name[32];
            std::snprintf(name, sizeof name, "variable_number_%03d", i);
            map.names.emplace_back(name);
            map.values.push_back((i - 150) * 1000 + i);
        }
        map.names[7] = "pr\xEAt_variable_number_007";
        map.install(fake.province(2) + 0x238);
        CHECK(map.order.size() == 300);
        size_t largest = 0;
        for (size_t b = 0; b < FakeVariableMap::kBuckets; ++b) {
            largest = std::max<size_t>(largest, std::count_if(map.names.begin(), map.names.end(), [&](const std::string& n) {
                                                    return FakeVariableMap::bucket_of(n) == b;
                                                }));
        }
        CHECK(largest >= 3);  // buckets of several names: the search walks a bucket

        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            // Every variable gives the value the names' call and the game hold.
            std::vector<char> names(16384);
            uint32_t length = 0;
            CHECK((world->province_variable_names(2, names.data(), static_cast<uint32_t>(names.size()), &length) ==
                      ANVIL_OK &&
                  length < names.size()));
            size_t listed = 0;
            for (size_t at = 0; at < length; ++listed) {
                const std::string name(names.data() + at);
                at += name.size() + 1;
                const size_t i = map.order[listed];
                int32_t value = 0;
                CHECK((world->province_variable(2, name.c_str(), &value) == ANVIL_OK && value == map.values[i]));
            }
            CHECK(listed == 300);
            for (size_t i = 0; i < map.names.size(); ++i) {
                int32_t value = 0;
                CHECK((world->province_variable(2, map.names[i].c_str(), &value) == ANVIL_OK && value == map.values[i]));
            }
            int32_t value = 0;
            CHECK((world->province_variable(2, "variable_number_300", &value) == ANVIL_ERROR_NOT_FOUND &&
                  world->province_variable(2, "variable_number_00", &value) == ANVIL_ERROR_NOT_FOUND));
            // The UTF-8 of the Windows-1252 name, which no bucket holds, from the list.
            value = 0;
            CHECK((world->province_variable(2, "pr\xC3\xAAt_variable_number_007", &value) == ANVIL_OK &&
                  value == map.values[7]));

            // The lookup reads its bucket, not the map: with every other name unreadable it still
            // answers, while a read of the whole list (the names' call) fails.
            for (const size_t target : {size_t{0}, size_t{150}, size_t{299}}) {
                const size_t bucket = FakeVariableMap::bucket_of(map.names[target]);
                for (size_t i = 0; i < map.names.size(); ++i) {
                    if (FakeVariableMap::bucket_of(map.names[i]) != bucket) map.poison(i);
                }
                value = 0;
                CHECK((world->province_variable(2, map.names[target].c_str(), &value) == ANVIL_OK &&
                      value == map.values[target]));
                CHECK(world->province_variable_names(2, names.data(), static_cast<uint32_t>(names.size()), &length) ==
                      ANVIL_ERROR_INTERNAL);
                for (size_t i = 0; i < map.names.size(); ++i) map.heal(i);
            }

            // A value changed in place is the one read, as the game's getter reads it.
            FakeWorld::set(map.nodes[42].bytes, 0x30, int32_t{123456});
            CHECK((world->province_variable(2, map.names[42].c_str(), &value) == ANVIL_OK && value == 123456));
            FakeWorld::set(map.nodes[42].bytes, 0x30, map.values[42]);

            // A bucket array that does not read as one: the list answers alone.
            FakeWorld::set(fake.province(2), 0x238 + 0x40, uint64_t{62});  // not a power of two less one
            const size_t last = map.order.back(), first = map.order.front();
            value = 0;
            CHECK((world->province_variable(2, map.names[last].c_str(), &value) == ANVIL_OK && value == map.values[last]));
            map.poison(first);  // and the list is read then
            CHECK(world->province_variable(2, map.names[last].c_str(), &value) == ANVIL_ERROR_INTERNAL);
            map.heal(first);
            FakeWorld::set(fake.province(2), 0x238 + 0x40, uint64_t{FakeVariableMap::kBuckets - 1});
            FakeWorld::set(fake.province(2), 0x238 + 0x28, uintptr_t{0x10});  // an unreadable array
            FakeWorld::set(fake.province(2), 0x238 + 0x30, uintptr_t{0x10 + FakeVariableMap::kBuckets * 16});
            CHECK((world->province_variable(2, map.names[150].c_str(), &value) == ANVIL_OK && value == map.values[150]));
            FakeWorld::set(fake.province(2), 0x238 + 0x28, reinterpret_cast<uintptr_t>(map.buckets.data()));
            FakeWorld::set(fake.province(2), 0x238 + 0x30,
                           reinterpret_cast<uintptr_t>(map.buckets.data()) + FakeVariableMap::kBuckets * 16);
        };
        frame(game.app, 1);
        CHECK(ran);
        g_in_frame_handler = nullptr;
        FakeWorld::set(fake.province(2), 0x238 + 0x18, uintptr_t{0});
    });

    co_yield "anvil-game.world: pending events and statistics";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && ANVIL_GAME_WORLD_HAS(world, country_statistics)));
        if (world == nullptr) return;
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        FakeWorld::set(game.root, 0x1E60, game_tag("RUS", 0));
        frame(game.app, 1);
        AnvilGameSession session{};
        CHECK(service->session(&session) == 1);
        pending_heard.clear();
        fake.install_events(game.root);

        // The frame the entries appear in: none counts yet.
        int32_t ids[8] = {};
        uint32_t count = 99;
        g_in_frame_handler = [&] {
            CHECK((world->pending_events(nullptr, ids, 8, &count) == ANVIL_OK && count == 0));
        };
        frame(game.app, 1);
        CHECK((pending_heard.empty() && g_in_frame_handler == nullptr));
        CHECK(world->pending_events(nullptr, ids, 8, &count) == ANVIL_ERROR_WRONG_PHASE);  // between frames

        // The next frame: the player's three are told, TUR's is not.
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK((world->pending_events(nullptr, ids, 8, &count) == ANVIL_OK && count == 3 && ids[0] == 5 &&
                  ids[1] == 6 && ids[2] == 8));
            CHECK((world->pending_events("rus", ids, 1, &count) == ANVIL_OK && count == 3 && ids[0] == 5));
            CHECK((world->pending_events("TUR", ids, 8, &count) == ANVIL_OK && count == 1 && ids[0] == 7));
            CHECK((world->pending_events("O00", nullptr, 0, &count) == ANVIL_OK && count == 0));
            CHECK((world->pending_events("SWE", ids, 8, &count) == ANVIL_ERROR_NOT_FOUND &&
                  world->pending_events("RU", ids, 8, &count) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->pending_events(nullptr, nullptr, 8, &count) == ANVIL_ERROR_INVALID_ARGUMENT));

            AnvilGamePendingEvent e{};
            e.size = sizeof(e);
            CHECK((world->pending_event(5, &e) == ANVIL_OK && e.size == sizeof(e) && e.pending_id == 5 &&
                  std::strcmp(e.country.text, "RUS") == 0 && e.province == 0 && e.options == 3 && e.flags == 0 &&
                  e.auto_select.year == 1719 && e.auto_select.month == 7 && e.auto_select.day == 17 &&
                  e.auto_select.session == session.number));
            CHECK((world->pending_event(6, &e) == ANVIL_OK && std::strcmp(e.country.text, "RUS") == 0 && e.province == 1));
            CHECK((world->pending_event(7, &e) == ANVIL_OK && std::strcmp(e.country.text, "TUR") == 0 &&
                  e.flags == ANVIL_GAME_PENDING_HIDDEN && e.options == 1));
            CHECK((world->pending_event(8, &e) == ANVIL_OK && std::strcmp(e.country.text, "RUS") == 0));
            CHECK((world->pending_event(9, &e) == ANVIL_ERROR_NOT_FOUND &&
                  world->pending_event(5, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT));
            // A struct as an older header knows it: nothing behind its size is written.
            struct Older {
                uint32_t size;
                int32_t pending_id;
                uint32_t guard;
            } older{offsetof(AnvilGamePendingEvent, country), 0, 0xA5A5A5A5u};
            CHECK((world->pending_event(5, reinterpret_cast<AnvilGamePendingEvent*>(&older)) == ANVIL_OK &&
                  older.pending_id == 5 && older.guard == 0xA5A5A5A5u));

            char text[64] = {};
            uint32_t length = 0;
            CHECK((world->pending_event_key(5, text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "flavor_rus.1") == 0 && length == 12));
            CHECK((world->pending_event_title(5, text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "flavor_rus.1.t") == 0));
            CHECK((world->pending_event_key(7, text, 8, &length) == ANVIL_OK && std::strcmp(text, "an_even") == 0 &&
                  length == fake.long_event_key.size()));
            CHECK(world->pending_event_title(9, text, sizeof text, &length) == ANVIL_ERROR_NOT_FOUND);

            AnvilGameStatisticPoint points[4] = {};
            CHECK((world->country_statistics("rus", ANVIL_GAME_STATISTIC_INCOME, points, 4, &count) == ANVIL_OK &&
                  count == 2 && points[0].year == 1717 && points[0].value == 0 && points[1].year == 1718 &&
                  points[1].value == 1584));
            CHECK((world->country_statistics("TUR", ANVIL_GAME_STATISTIC_INCOME, points, 1, &count) == ANVIL_OK &&
                  count == 1 && points[0].value == 2210));
            CHECK((world->country_statistics("RUS", ANVIL_GAME_STATISTIC_INCOME, nullptr, 0, &count) == ANVIL_OK &&
                  count == 2));
            CHECK((world->country_statistics("RUS", ANVIL_GAME_STATISTIC_SCORE, points, 4, &count) == ANVIL_ERROR_NOT_FOUND &&
                  world->country_statistics("SWE", ANVIL_GAME_STATISTIC_INCOME, points, 4, &count) == ANVIL_ERROR_NOT_FOUND &&
                  world->country_statistics("RUS", 4, points, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country_statistics("RU", 0, points, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT));
            // Years and values that disagree cost that answer.
            FakeWorld::set(fake.series_nodes[1], 0x80, reinterpret_cast<uintptr_t>(fake.rus_years + 1));
            CHECK(world->country_statistics("RUS", ANVIL_GAME_STATISTIC_INCOME, points, 4, &count) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.series_nodes[1], 0x80, reinterpret_cast<uintptr_t>(fake.rus_years + 2));
        };
        frame(game.app, 1);
        CHECK(ran);
        CHECK((pending_heard == std::vector<std::string>{"added 5 RUS", "added 6 RUS", "added 8 RUS"}));
        frame(game.app, 1);
        CHECK(pending_heard.size() == 3);

        // The last one is chosen: told once. An AI's event for one frame and one
        // of the player's that leaves at once (hidden, or a duplicate) are never told.
        pending_heard.clear();
        FakeWorld::set(game.root, 0x1EAC, int32_t{3});
        frame(game.app, 1);
        CHECK((pending_heard == std::vector<std::string>{"removed 8 RUS"}));
        fake.set_entry(3, 9, fake.event_b, fake.scopes[4], 0);
        fake.set_entry(4, 10, fake.event_a, fake.scopes[0], 0);
        FakeWorld::set(game.root, 0x1EAC, int32_t{5});
        g_in_frame_handler = [&] {
            CHECK((world->pending_events("TUR", ids, 8, &count) == ANVIL_OK && count == 1 && ids[0] == 7));
            CHECK(world->pending_event_key(9, nullptr, 0, nullptr) == ANVIL_ERROR_NOT_FOUND);
        };
        frame(game.app, 1);
        FakeWorld::set(game.root, 0x1EAC, int32_t{3});
        frame(game.app, 1);
        CHECK((pending_heard.size() == 1 && g_in_frame_handler == nullptr));

        // Observe mode: no own country, so NULL is NOT_FOUND, and a new baseline.
        FakeWorld::set(game.root, 0x1E60, game_tag("O00", 2, 7));
        FakeWorld::set(game.root, 0x1E68, game_tag("RUS", 0));
        g_in_frame_handler = [&] {
            CHECK(world->pending_events(nullptr, ids, 8, &count) == ANVIL_ERROR_NOT_FOUND);
            CHECK((world->pending_events("RUS", ids, 8, &count) == ANVIL_OK && count == 2));
        };
        frame(game.app, 1);
        FakeWorld::set(game.root, 0x1E60, game_tag("RUS", 0));
        FakeWorld::set(game.root, 0x1E68, game_tag("---", 0, 0, 0));
        frame(game.app, 1);
        CHECK(pending_heard.size() == 1);

        // A save loaded from the game: the new list counts at once, and nothing is told.
        const auto set_session = reinterpret_cast<void (*)(void*, void*)>(image.address(0x756A30));
        fake.set_entry(2, 11, fake.event_a, fake.scopes[0], 0);
        set_session(game.root, game.session);
        g_in_frame_handler = [&] {
            CHECK((world->pending_events(nullptr, ids, 8, &count) == ANVIL_OK && count == 3 && ids[2] == 11));
        };
        frame(game.app, 1);
        CHECK((pending_heard.size() == 1 && g_in_frame_handler == nullptr));
        frame(game.app, 1);
        CHECK(pending_heard.size() == 1);

        FakeWorld::set(game.root, 0x1EAC, int32_t{0});
        frame(game.app, 1);
        pending_heard.clear();

        // Absent on a build: NOT_DECLARED.
        anvil_game::WorldLayout l;
        std::vector<anvil_game::PendingKey> keys;
        std::vector<AnvilGameStatisticPoint> points;
        AnvilGamePendingEvent none{};
        std::string text;
        CHECK((anvil_game::read_pending_keys(l, keys) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_pending(l, {}, none) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_pending_text(l, {}, true, text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_statistics(l, "RUS", 0, points) == ANVIL_ERROR_NOT_DECLARED));
    });

    co_yield "anvil-game.world: timed modifiers and the province view";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && ANVIL_GAME_WORLD_HAS(world, province_view)));
        if (world == nullptr) return;
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_timed(game.session, image);
        game.set_session(game.session);
        frame(game.app, 1);
        AnvilGameSession session{};
        CHECK(service->session(&session) == 1);

        AnvilGameTimedModifier list[4] = {};
        uint32_t count = 0;
        std::int32_t province = 0;
        CHECK((world->country_timed_modifiers("RUS", list, 4, &count) == ANVIL_ERROR_WRONG_PHASE &&
              world->province_view(&province) == ANVIL_ERROR_WRONG_PHASE));  // between frames
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK((world->country_timed_modifiers("rus", list, 4, &count) == ANVIL_OK && count == 3));
            CHECK((list[0].flags == ANVIL_GAME_TIMED_HIDDEN && list[0].start.year == 1715 && list[0].start.month == 1 &&
                  list[0].start.day == 1 && list[0].end.year == 1725 && list[0].end.session == session.number &&
                  list[0].end.size == sizeof(AnvilGameDate)));
            CHECK((list[1].flags == (ANVIL_GAME_TIMED_RULER | ANVIL_GAME_TIMED_NO_END | ANVIL_GAME_TIMED_NO_START) &&
                  list[1].start.year == 0 && list[1].end.year == 0 && list[1].end.size == 0));
            CHECK((list[2].flags == ANVIL_GAME_TIMED_NO_END && list[2].start.year == 1719 && list[2].end.year == 0));
            CHECK((world->country_timed_modifiers("RUS", list, 1, &count) == ANVIL_OK && count == 3));
            CHECK((world->country_timed_modifiers("TUR", nullptr, 0, &count) == ANVIL_OK && count == 0));
            CHECK((world->country_timed_modifiers("XXX", list, 4, &count) == ANVIL_ERROR_NOT_FOUND &&
                  world->country_timed_modifiers(nullptr, list, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country_timed_modifiers("RUS", nullptr, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT));
            char keys[96] = {};
            uint32_t length = 0;
            const std::string all = fake.timed_texts[0] + '\0' + fake.timed_texts[1] + '\0' + fake.timed_texts[0] + '\0';
            CHECK((world->country_timed_modifier_keys("RUS", keys, sizeof keys, &length) == ANVIL_OK &&
                  length == all.size() && std::memcmp(keys, all.data(), all.size()) == 0));
            std::memset(keys, 0x7F, sizeof keys);
            CHECK((world->country_timed_modifier_keys("RUS", keys, 35, &length) == ANVIL_OK && length == all.size() &&
                  std::strcmp(keys, fake.timed_texts[0].c_str()) == 0 && keys[31] == 0x7F));  // whole keys only
            CHECK((world->country_timed_modifier_keys("RUS", nullptr, 0, &length) == ANVIL_OK && length == all.size()));
            CHECK((world->province_timed_modifiers(1, list, 4, &count) == ANVIL_OK && count == 1 &&
                  list[0].flags == ANVIL_GAME_TIMED_HIDDEN && list[0].end.year == 1725));
            CHECK((world->province_timed_modifier_keys(1, keys, sizeof keys, &length) == ANVIL_OK &&
                  length == fake.timed_texts[0].size() + 1 && keys == fake.timed_texts[0]));
            CHECK((world->province_timed_modifiers(2, list, 4, &count) == ANVIL_OK && count == 0));
            CHECK(world->province_timed_modifiers(4, list, 4, &count) == ANVIL_ERROR_NOT_FOUND);
            // The province's triggered modifiers: their keys, in the array's order.
            CHECK(ANVIL_GAME_WORLD_HAS(world, province_triggered_modifier_keys));
            const std::string triggered = fake.triggered_texts[0] + '\0' + fake.triggered_texts[1] + '\0';
            CHECK((world->province_triggered_modifier_keys(1, keys, sizeof keys, &length) == ANVIL_OK &&
                  length == triggered.size() && std::memcmp(keys, triggered.data(), triggered.size()) == 0));
            std::memset(keys, 0x7F, sizeof keys);
            CHECK((world->province_triggered_modifier_keys(1, keys, 20, &length) == ANVIL_OK &&
                  length == triggered.size() && keys == fake.triggered_texts[0] && keys[15] == 0x7F));
            CHECK((world->province_triggered_modifier_keys(1, nullptr, 0, &length) == ANVIL_OK &&
                  length == triggered.size()));
            CHECK((world->province_triggered_modifier_keys(2, keys, sizeof keys, &length) == ANVIL_OK && length == 0));
            CHECK(world->province_triggered_modifier_keys(4, keys, sizeof keys, &length) == ANVIL_ERROR_NOT_FOUND);
            CHECK(world->province_triggered_modifier_keys(1, nullptr, 4, &length) == ANVIL_ERROR_INVALID_ARGUMENT);
            FakeWorld::set(fake.province(1), 0x31C, int32_t{-1});
            CHECK(world->province_triggered_modifier_keys(1, keys, sizeof keys, &length) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.province(1), 0x31C, int32_t{2});
            fake.moskva_triggered[1] = 0;
            CHECK(world->province_triggered_modifier_keys(1, keys, sizeof keys, &length) == ANVIL_ERROR_INTERNAL);
            fake.moskva_triggered[1] = reinterpret_cast<uintptr_t>(fake.triggered_modifiers[1]);
            // Religion, culture and trade goods: the script keys.
            CHECK((ANVIL_GAME_WORLD_HAS(world, province_key) && ANVIL_GAME_WORLD_HAS(world, country_key)));
            char key_text[16] = {};
            CHECK((world->province_key(1, ANVIL_GAME_KEY_RELIGION, key_text, sizeof key_text, &length) == ANVIL_OK &&
                  length == 8 && std::string(key_text) == "orthodox"));
            CHECK((world->province_key(1, ANVIL_GAME_KEY_CULTURE, key_text, sizeof key_text, &length) == ANVIL_OK &&
                  length == 7 && std::string(key_text) == "russian"));
            CHECK((world->province_key(1, ANVIL_GAME_KEY_TRADE_GOODS, key_text, sizeof key_text, &length) ==
                      ANVIL_OK &&
                  length == 5 && std::string(key_text) == "grain"));
            CHECK((world->province_key(1, ANVIL_GAME_KEY_RELIGION, nullptr, 0, &length) == ANVIL_OK && length == 8));
            std::memset(key_text, 0x7F, sizeof key_text);
            CHECK((world->province_key(1, ANVIL_GAME_KEY_RELIGION, key_text, 5, &length) == ANVIL_OK && length == 8 &&
                  std::string(key_text) == "orth" && key_text[5] == 0x7F));
            CHECK(world->province_key(2, ANVIL_GAME_KEY_RELIGION, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            CHECK(world->province_key(2, ANVIL_GAME_KEY_TRADE_GOODS, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            CHECK(world->province_key(4, ANVIL_GAME_KEY_RELIGION, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            CHECK((world->province_key(1, ANVIL_GAME_KEY_RELIGION_GROUP, key_text, sizeof key_text, &length) ==
                      ANVIL_OK &&
                  length == 9 && std::string(key_text) == "christian"));
            CHECK((world->province_key(1, ANVIL_GAME_KEY_CULTURE_GROUP, key_text, sizeof key_text, &length) ==
                      ANVIL_OK &&
                  length == 11 && std::string(key_text) == "east_slavic"));
            CHECK(world->province_key(2, ANVIL_GAME_KEY_CULTURE_GROUP, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            CHECK((world->country_key("RUS", ANVIL_GAME_KEY_RELIGION_GROUP, key_text, sizeof key_text, &length) ==
                      ANVIL_OK &&
                  std::string(key_text) == "christian"));
            CHECK((world->country_key("RUS", ANVIL_GAME_KEY_CULTURE_GROUP, key_text, sizeof key_text, &length) ==
                      ANVIL_OK &&
                  std::string(key_text) == "east_slavic"));
            // A religion without a group: NOT_FOUND.
            FakeWorld::set(fake.orthodox, 0xD8, uintptr_t{0});
            CHECK(world->country_key("RUS", ANVIL_GAME_KEY_RELIGION_GROUP, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            FakeWorld::set(fake.orthodox, 0xD8, reinterpret_cast<uintptr_t>(fake.christian));
            // Places: area, region, superregion and continent, the province's only.
            char place[32] = {};
            CHECK((world->province_key(1, ANVIL_GAME_KEY_AREA, place, sizeof place, &length) == ANVIL_OK &&
                  length == 11 && std::string(place) == "moskva_area"));
            CHECK((world->province_key(1, ANVIL_GAME_KEY_REGION, place, sizeof place, &length) == ANVIL_OK &&
                  std::string(place) == "russia_region"));
            CHECK((world->province_key(1, ANVIL_GAME_KEY_SUPERREGION, place, sizeof place, &length) == ANVIL_OK &&
                  std::string(place) == "eu_superregion"));
            CHECK((world->province_key(1, ANVIL_GAME_KEY_CONTINENT, place, sizeof place, &length) == ANVIL_OK &&
                  length == 6 && std::string(place) == "europe"));
            CHECK((world->province_key(2, ANVIL_GAME_KEY_AREA, place, sizeof place, &length) == ANVIL_ERROR_NOT_FOUND &&
                  world->province_key(2, ANVIL_GAME_KEY_REGION, place, sizeof place, &length) ==
                      ANVIL_ERROR_NOT_FOUND &&
                  world->province_key(2, ANVIL_GAME_KEY_CONTINENT, place, sizeof place, &length) ==
                      ANVIL_ERROR_NOT_FOUND));
            // An area without a region: NOT_FOUND for the region, the area still answers.
            FakeWorld::set(fake.moskva_area, 0x18, uintptr_t{0});
            CHECK((world->province_key(1, ANVIL_GAME_KEY_REGION, place, sizeof place, &length) ==
                      ANVIL_ERROR_NOT_FOUND &&
                  world->province_key(1, ANVIL_GAME_KEY_AREA, place, sizeof place, &length) == ANVIL_OK));
            FakeWorld::set(fake.moskva_area, 0x18, reinterpret_cast<uintptr_t>(fake.russia_region));
            CHECK(world->country_key("RUS", ANVIL_GAME_KEY_CONTINENT, place, sizeof place, &length) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            // The trade node, the province's only.
            CHECK((world->province_key(1, ANVIL_GAME_KEY_TRADE_NODE, place, sizeof place, &length) == ANVIL_OK &&
                  length == 8 && std::string(place) == "novgorod"));
            CHECK(world->province_key(2, ANVIL_GAME_KEY_TRADE_NODE, place, sizeof place, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            FakeWorld::set(fake.novgorod_node, 0xA8, uintptr_t{0});
            CHECK(world->province_key(1, ANVIL_GAME_KEY_TRADE_NODE, place, sizeof place, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            FakeWorld::set(fake.novgorod_node, 0xA8, reinterpret_cast<uintptr_t>(fake.novgorod_definition));
            CHECK(world->country_key("RUS", ANVIL_GAME_KEY_TRADE_NODE, place, sizeof place, &length) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->province_key(1, 10, key_text, sizeof key_text, &length) == ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->province_key(1, ANVIL_GAME_KEY_RELIGION, nullptr, 4, &length) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK((world->country_key("RUS", ANVIL_GAME_KEY_RELIGION, key_text, sizeof key_text, &length) ==
                      ANVIL_OK &&
                  std::string(key_text) == "orthodox"));
            CHECK((world->country_key("rus", ANVIL_GAME_KEY_CULTURE, key_text, sizeof key_text, &length) == ANVIL_OK &&
                  std::string(key_text) == "russian"));
            CHECK(world->country_key("TUR", ANVIL_GAME_KEY_RELIGION, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            CHECK(world->country_key("RUS", ANVIL_GAME_KEY_TRADE_GOODS, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->country_key("XXX", ANVIL_GAME_KEY_RELIGION, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_NOT_FOUND);
            CHECK(world->country_key(nullptr, ANVIL_GAME_KEY_RELIGION, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            FakeWorld::set_key(fake.russian + 0x48, "russian_\x80");
            CHECK((world->country_key("RUS", ANVIL_GAME_KEY_CULTURE, key_text, sizeof key_text, &length) == ANVIL_OK &&
                  std::string(key_text) == "russian_\xE2\x82\xAC"));
            FakeWorld::set_key(fake.russian + 0x48, "russian");
            // A broken key string costs that answer.
            FakeWorld::set(fake.grain, 0x18 + 0x10, uint64_t{0x10});
            FakeWorld::set(fake.grain, 0x18 + 0x18, uint64_t{0x8});
            CHECK(world->province_key(1, ANVIL_GAME_KEY_TRADE_GOODS, key_text, sizeof key_text, &length) ==
                  ANVIL_ERROR_INTERNAL);
            FakeWorld::set_key(fake.grain + 0x18, "grain");
            // A broken list costs that answer.
            FakeWorld::set(fake.timed[1], 0x30, uintptr_t{0});
            CHECK(world->country_timed_modifiers("RUS", list, 4, &count) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.timed[1], 0x30, reinterpret_cast<uintptr_t>(fake.static_modifiers[1]));

            CHECK((world->province_view(&province) == ANVIL_OK && province == 1));
            CHECK(world->province_view(nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
            fake.view_window[0x30 + 0xC5] = 0;  // the player closed it
            CHECK(world->province_view(&province) == ANVIL_ERROR_NOT_FOUND);
            fake.view_window[0x30 + 0xC5] = 1;
            FakeWorld::set(fake.province_view, 0x958, reinterpret_cast<uintptr_t>(fake.province(1) + 8));
            CHECK(world->province_view(&province) == ANVIL_ERROR_INTERNAL);  // not a province of the array
            FakeWorld::set(fake.province_view, 0x958, reinterpret_cast<uintptr_t>(fake.province(3)));
            CHECK((world->province_view(&province) == ANVIL_OK && province == 3));
            FakeWorld::set(fake.selection_object, 0x10, uintptr_t{0});
            CHECK(world->province_view(&province) == ANVIL_ERROR_NOT_FOUND);
            FakeWorld::set(game.session, 0x1220, uintptr_t{0});
            CHECK(world->province_view(&province) == ANVIL_ERROR_NOT_FOUND);
        };
        frame(game.app, 1);
        CHECK(ran);
        g_in_frame_handler = nullptr;

        anvil_game::WorldLayout l;
        std::vector<anvil_game::TimedEntry> none;
        std::int32_t id = 0;
        std::string text;
        CHECK((anvil_game::read_country_timed(l, "RUS", none) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_province_timed(l, 1, none) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_province_triggered(l, 1, none) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_province_key(l, 1, ANVIL_GAME_KEY_RELIGION, text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_country_key(l, "RUS", ANVIL_GAME_KEY_CULTURE, text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_province_view(l, id) == ANVIL_ERROR_NOT_DECLARED));
        CHECK((anvil_game::read_province_key(l, 1, ANVIL_GAME_KEY_AREA, text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_province_key(l, 1, ANVIL_GAME_KEY_TRADE_NODE, text) == ANVIL_ERROR_NOT_DECLARED));
        // A port with the keys but not their groups: only the groups are NOT_DECLARED.
        l.religion_key = 0x90;
        CHECK((anvil_game::read_province_key(l, 1, ANVIL_GAME_KEY_RELIGION_GROUP, text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_country_key(l, "RUS", ANVIL_GAME_KEY_CULTURE_GROUP, text) ==
                  ANVIL_ERROR_NOT_DECLARED));
    });

    co_yield "anvil-game.world: the selected province, the province and the unit under a point";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && ANVIL_GAME_WORLD_HAS(world, province_at)));
        if (world == nullptr || !ANVIL_GAME_WORLD_HAS(world, province_at)) return;
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_timed(game.session, image);  // the selection object at session+0x1220
        // The map: session+0x330 holds the map input, whose +0x360 is the graphical map.
        alignas(8) static uint8_t map_input[0x400] = {};
        alignas(8) static uintptr_t graphical_map[4] = {};
        graphical_map[0] = image.address(0x1D57E38);
        FakeWorld::set(game.session, 0x330, reinterpret_cast<uintptr_t>(map_input));
        FakeWorld::set(map_input, 0x360, reinterpret_cast<uintptr_t>(graphical_map));
        // province_from_point and selectable_at_point: after their declared bytes
        // (26 and 23, NOPs), jumps to the stand-ins.
        constexpr uint32_t kPick = 0x10A3DD0;
        image.jump(kPick + 26, &fake_pick);
        constexpr uint32_t kSelectable = 0x10A46C0;
        image.jump(kSelectable + 23, &fake_selectable);
        fake.install_units(game.session, image);
        const uintptr_t root = reinterpret_cast<uintptr_t>(game.root);
        std::memcpy(image.base + 0x233FE78, &root, sizeof(root));
        game.set_session(game.session);
        frame(game.app, 1);

        std::int32_t province = -1;
        CHECK((world->selected_province(&province) == ANVIL_ERROR_WRONG_PHASE &&
              world->province_at(3, 700, &province) == ANVIL_ERROR_WRONG_PHASE && province == -1));  // between frames
        AnvilGameUnitRef between{};
        CHECK(world->unit_at(3, 700, &between) == ANVIL_ERROR_WRONG_PHASE);
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK((world->selected_province(&province) == ANVIL_OK && province == 0));  // none selected yet
            FakeWorld::set(fake.selection_object, 0, reinterpret_cast<uintptr_t>(fake.province(3)));
            CHECK((world->selected_province(&province) == ANVIL_OK && province == 3));
            FakeWorld::set(fake.selection_object, 0, reinterpret_cast<uintptr_t>(fake.province(3) + 8));
            CHECK(world->selected_province(&province) == ANVIL_ERROR_INTERNAL);  // not a province of the array
            FakeWorld::set(fake.selection_object, 0, uintptr_t{0});
            CHECK(world->selected_province(nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);

            CHECK((world->province_at(3, 700, &province) == ANVIL_OK && province == 3));
            CHECK((world->province_at(-4, 700, &province) == ANVIL_OK && province == 0));  // off the map
            CHECK(world->province_at(900000, 0, &province) == ANVIL_ERROR_INTERNAL);    // no such province
            graphical_map[0] = 0;
            CHECK(world->province_at(3, 700, &province) == ANVIL_ERROR_INTERNAL);  // not the game's map
            graphical_map[0] = image.address(0x1D57E38);
            FakeWorld::set(game.session, 0x330, uintptr_t{0});
            CHECK(world->province_at(3, 700, &province) == ANVIL_ERROR_INTERNAL);  // no map input
            FakeWorld::set(game.session, 0x330, reinterpret_cast<uintptr_t>(map_input));
            CHECK(world->province_at(3, 700, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);

            AnvilGameUnitRef unit{};
            g_picked = nullptr;
            CHECK(world->unit_at(3, 700, &unit) == ANVIL_ERROR_NOT_FOUND);  // nothing there
            g_picked = fake.navy;
            CHECK((world->unit_at(3, 700, &unit) == ANVIL_OK && unit.id == FakeWorld::kNavyId &&
                  std::string(unit.country.text) == "RUS" && unit.kind == ANVIL_GAME_UNIT_NAVY));
            g_picked = fake.army;
            CHECK((world->unit_at(3, 700, &unit) == ANVIL_OK && unit.id == FakeWorld::kArmyId &&
                  unit.kind == ANVIL_GAME_UNIT_ARMY));
            alignas(8) static uintptr_t place[2] = {};
            place[0] = reinterpret_cast<uintptr_t>(fake.place_vtable);
            g_picked = place;
            CHECK(world->unit_at(3, 700, &unit) == ANVIL_ERROR_NOT_FOUND);  // a province, not a unit
            // A kind of selectable whose kind getter is no constant getter: not a unit either.
            alignas(8) static uintptr_t odd_vtable[2] = {};
            alignas(8) static uintptr_t odd[2] = {};
            odd[0] = reinterpret_cast<uintptr_t>(odd_vtable);
            g_picked = odd;
            CHECK(world->unit_at(3, 700, &unit) == ANVIL_ERROR_NOT_FOUND);
            g_picked = nullptr;
            CHECK(world->unit_at(3, 700, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
        };
        frame(game.app, 1);
        CHECK(ran);

        // A pick that faults costs that answer, not the game: each stand-in starts with
        // mov rax, imm64; jmp rax to a function that reads address 0.
        std::uint8_t pick_bytes[12], selectable_bytes[12];
        std::memcpy(pick_bytes, image.base + kPick, sizeof(pick_bytes));
        std::memcpy(selectable_bytes, image.base + kSelectable, sizeof(selectable_bytes));
        const auto jump_to = [&](std::uint32_t rva, std::uintptr_t target) {
            image.put(rva, {0x48, 0xB8});
            image.put_pointer(rva + 2, target);
            image.put(rva + 10, {0xFF, 0xE0});
        };
        jump_to(kPick, reinterpret_cast<std::uintptr_t>(&faulting_pick));
        jump_to(kSelectable, reinterpret_cast<std::uintptr_t>(&faulting_pick_object));
        ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            province = -1;
            CHECK((world->province_at(3, 700, &province) == ANVIL_ERROR_INTERNAL && province == -1));
            AnvilGameUnitRef unit{};
            g_picked = fake.army;
            CHECK((world->unit_at(3, 700, &unit) == ANVIL_ERROR_INTERNAL && unit.id == 0));
            g_picked = nullptr;
        };
        frame(game.app, 1);
        CHECK(ran);
        // Any other exception in the pick is not the plugin's to swallow.
        jump_to(kPick, reinterpret_cast<std::uintptr_t>(&raising_pick));
        ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK(passes_on(
                [](void* w) {
                    std::int32_t p = -1;
                    (void)static_cast<const AnvilGameWorldService*>(w)->province_at(3, 700, &p);
                },
                const_cast<AnvilGameWorldService*>(world)));
        };
        frame(game.app, 1);
        CHECK(ran);
        std::memcpy(image.base + kPick, pick_bytes, sizeof(pick_bytes));
        std::memcpy(image.base + kSelectable, selectable_bytes, sizeof(selectable_bytes));
        g_in_frame_handler = [&] {  // the restored picks answer again
            CHECK((world->province_at(3, 700, &province) == ANVIL_OK && province == 3));
        };
        frame(game.app, 1);
        g_in_frame_handler = nullptr;
        FakeWorld::set(game.session, 0x330, uintptr_t{0});

        anvil_game::WorldLayout l;
        std::int32_t id = 0;
        CHECK((anvil_game::read_selected_province(l, id) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::pick_province(l, 1, 1, id) == ANVIL_ERROR_NOT_DECLARED));
        AnvilGameUnitRef none{};
        CHECK(anvil_game::pick_unit(l, 1, 1, none) == ANVIL_ERROR_NOT_DECLARED);
    });

    co_yield "anvil-game.world: regions and the regions a fleet may explore";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && ANVIL_GAME_WORLD_HAS(world, region_key)));
        if (world == nullptr || !ANVIL_GAME_WORLD_HAS(world, region_key)) return;
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_units(game.session, image);
        // The map (CMap::_pMap, Steam 0x233FED8) with three regions at +0x4F0,
        // each holding its index (+0x7C), key (+0x10) and translation (+0x30).
        alignas(8) static uint8_t map[0x500] = {};
        alignas(8) static uint8_t regions[3][0x108] = {};
        alignas(8) static uintptr_t region_list[3] = {};
        const char* keys[3] = {"baltic_region", "north_sea", "kattegat_area"};
        const char* names[3] = {"\xD6stersj\xF6n", "North Sea", "Kattegat"};  // Windows-1252, as the game keeps them
        for (int i = 0; i < 3; ++i) {
            FakeWorld::set(regions[i], 0x7C, int32_t{i});
            FakeWorld::set_short_string(regions[i] + 0x10, keys[i]);
            FakeWorld::set_short_string(regions[i] + 0x30, names[i]);
            region_list[i] = reinterpret_cast<uintptr_t>(regions[i]);
        }
        FakeWorld::set(map, 0x4F0, reinterpret_cast<uintptr_t>(region_list));
        FakeWorld::set(map, 0x4F8, reinterpret_cast<uintptr_t>(region_list + 3));
        image.put_pointer(0x233FED8, reinterpret_cast<uintptr_t>(map));
        // exploration_regions and the game's operator delete (the call target of
        // the dialog's free, Steam 0x17394F0) jump to the stand-ins.
        constexpr uint32_t kExplore = 0x927C60;
        constexpr uint32_t kDelete = 0x17394F0;
        std::uint8_t explore_bytes[12];
        std::memcpy(explore_bytes, image.base + kExplore, sizeof(explore_bytes));
        const auto jump_to = [&](std::uint32_t rva, std::uintptr_t target) {
            image.put(rva, {0x48, 0xB8});
            image.put_pointer(rva + 2, target);
            image.put(rva + 10, {0xFF, 0xE0});
        };
        image.commit(kDelete & ~0xFFFu, PAGE_EXECUTE_READWRITE);  // no symbol's page: the call's target only
        jump_to(kExplore, reinterpret_cast<std::uintptr_t>(&fake_explore_regions));
        jump_to(kDelete, reinterpret_cast<std::uintptr_t>(&fake_game_delete));
        const uintptr_t root = reinterpret_cast<uintptr_t>(game.root);
        std::memcpy(image.base + 0x233FE78, &root, sizeof(root));
        game.set_session(game.session);
        frame(game.app, 1);

        AnvilGameUnitRef fleet{};
        fleet.id = FakeWorld::kNavyId;
        std::memcpy(fleet.country.text, "RUS", 4);
        fleet.kind = ANVIL_GAME_UNIT_NAVY;
        std::int32_t list[8] = {};
        std::uint32_t count = 99;
        char text[32] = {};
        std::uint32_t length = 0;
        CHECK((world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) == ANVIL_ERROR_WRONG_PHASE &&
              count == 99));  // between frames
        CHECK(world->region_name(0, text, sizeof(text), &length) == ANVIL_ERROR_WRONG_PHASE);
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            g_coast_list = {2, 0};
            g_sea_list = {1};
            g_sea_capacity = 0;
            g_freed = 0;
            CHECK((world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_COAST, list, 8, &count) == ANVIL_OK &&
                  count == 2 && list[0] == 2 && list[1] == 0));
            CHECK((g_explore_country == fake.rus && g_explore_navy == fake.navy));  // the owner and the fleet
            CHECK((g_freed == 2 && g_blocks.empty()));                               // both lists freed
            CHECK((world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) == ANVIL_OK &&
                  count == 1 && list[0] == 1));
            // A short buffer gets what fits and the whole count; none, the count alone.
            list[1] = -7;
            CHECK((world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_COAST, list, 1, &count) == ANVIL_OK &&
                  count == 2 && list[0] == 2 && list[1] == -7));
            CHECK((world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_COAST, nullptr, 0, &count) == ANVIL_OK &&
                  count == 2));
            // A large block (4 KiB or more) is freed from the start the game stored before it.
            g_sea_capacity = 1100;
            g_freed = 0;
            CHECK((world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) == ANVIL_OK &&
                  count == 1 && g_freed == 2 && g_blocks.empty()));
            g_sea_capacity = 0;
            // An index past the map's regions is garbage, and the lists are freed all the same.
            g_coast_list = {1, 3};
            g_freed = 0;
            count = 99;
            CHECK((world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_COAST, list, 8, &count) ==
                      ANVIL_ERROR_INTERNAL &&
                  count == 99 && g_freed == 2));
            g_coast_list = {};
            CHECK((world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_COAST, list, 8, &count) == ANVIL_OK &&
                  count == 0));
            // The arguments.
            CHECK(world->exploration_regions(nullptr, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_LAND, list, 8, &count) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            CHECK(world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_SEA, nullptr, 8, &count) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            AnvilGameUnitRef army = fleet;
            army.id = FakeWorld::kArmyId;
            army.kind = ANVIL_GAME_UNIT_ARMY;
            CHECK(world->exploration_regions(&army, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            army.kind = ANVIL_GAME_UNIT_NAVY;  // an army named a navy: the game's kind decides
            CHECK(world->exploration_regions(&army, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);
            AnvilGameUnitRef gone = fleet;
            gone.id = 0x77;
            CHECK(world->exploration_regions(&gone, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) == ANVIL_ERROR_NOT_FOUND);
            std::memcpy(gone.country.text, "RUSS", 4);  // no NUL: not a tag
            gone.id = fleet.id;
            CHECK(world->exploration_regions(&gone, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) ==
                  ANVIL_ERROR_INVALID_ARGUMENT);

            // Names and keys.
            CHECK((world->region_name(0, text, sizeof(text), &length) == ANVIL_OK &&
                  std::string(text) == "\xC3\x96stersj\xC3\xB6n" && length == 11));
            CHECK((world->region_key(0, text, sizeof(text), &length) == ANVIL_OK &&
                  std::string(text) == "baltic_region" && length == 13));
            CHECK((world->region_name(2, text, 5, &length) == ANVIL_OK && std::string(text) == "Katt" &&
                  length == 8));
            CHECK((world->region_key(1, nullptr, 0, &length) == ANVIL_OK && length == 9));
            CHECK((world->region_name(3, text, sizeof(text), &length) == ANVIL_ERROR_NOT_FOUND &&
                  world->region_name(-1, text, sizeof(text), &length) == ANVIL_ERROR_NOT_FOUND));
            CHECK(world->region_key(0, nullptr, 4, &length) == ANVIL_ERROR_INVALID_ARGUMENT);
            FakeWorld::set(regions[1], 0x7C, int32_t{5});  // listed at 1, holding another index
            CHECK(world->region_name(1, text, sizeof(text), &length) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(regions[1], 0x7C, int32_t{1});
            image.put_pointer(0x233FED8, 0);  // no map
            CHECK(world->region_name(0, text, sizeof(text), &length) == ANVIL_ERROR_INTERNAL);
            CHECK(world->exploration_regions(&fleet, ANVIL_GAME_EXPLORE_SEA, list, 8, &count) == ANVIL_ERROR_INTERNAL);
            image.put_pointer(0x233FED8, reinterpret_cast<uintptr_t>(map));
        };
        frame(game.app, 1);
        CHECK(ran);

        // The call allocates with the game's heap: a fault in it goes on to the crash handler
        // (docs/design.md §13.1, "Faults"), as any other exception does.
        jump_to(kExplore, reinterpret_cast<std::uintptr_t>(&faulting_explore_regions));
        struct Explore {
            const AnvilGameWorldService* world;
            const AnvilGameUnitRef* fleet;
            std::int32_t* list;
        } explore{world, &fleet, list};
        ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK(faults_through(
                [](void* c) {
                    const auto* e = static_cast<const Explore*>(c);
                    std::uint32_t n = 0;
                    (void)e->world->exploration_regions(e->fleet, ANVIL_GAME_EXPLORE_SEA, e->list, 8, &n);
                },
                &explore));
        };
        frame(game.app, 1);
        CHECK(ran);
        jump_to(kExplore, reinterpret_cast<std::uintptr_t>(&raising_explore_regions));
        ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK(passes_on(
                [](void* c) {
                    const auto* e = static_cast<const Explore*>(c);
                    std::uint32_t n = 0;
                    (void)e->world->exploration_regions(e->fleet, ANVIL_GAME_EXPLORE_SEA, e->list, 8, &n);
                },
                &explore));
        };
        frame(game.app, 1);
        CHECK(ran);
        g_in_frame_handler = nullptr;
        std::memcpy(image.base + kExplore, explore_bytes, sizeof(explore_bytes));

        anvil_game::WorldLayout l;
        std::vector<std::int32_t> none;
        std::string name;
        CHECK((anvil_game::read_exploration_regions(l, "RUS", 1, ANVIL_GAME_EXPLORE_SEA, none) ==
                  ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_region_text(l, 0, false, name) == ANVIL_ERROR_NOT_DECLARED));
    });

    co_yield "anvil-game.world: diplomacy";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        CHECK((world != nullptr && ANVIL_GAME_WORLD_HAS(world, country_subjects) &&
              world->size == sizeof(AnvilGameWorldService)));
        if (world == nullptr) return;
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_diplomacy();
        game.set_session(game.session);
        frame(game.app, 1);
        AnvilGameSession session{};
        CHECK(service->session(&session) == 1);

        AnvilGameRelation relations[4] = {};
        uint32_t count = 99;
        AnvilGameDiplomacyStatus status{};
        status.size = sizeof(status);
        CHECK((world->country_relations("RUS", ANVIL_GAME_RELATION_ALLIANCE, relations, 4, &count) ==
                  ANVIL_ERROR_WRONG_PHASE &&
              world->diplomacy_status("RUS", "TUR", &status) == ANVIL_ERROR_WRONG_PHASE));  // between frames
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            // One alliance, the same object from either side.
            CHECK((world->country_relations("rus", ANVIL_GAME_RELATION_ALLIANCE, relations, 4, &count) == ANVIL_OK &&
                  count == 1 && std::strcmp(relations[0].first.text, "RUS") == 0 &&
                  std::strcmp(relations[0].second.text, "TUR") == 0 && relations[0].start.year == 1700 &&
                  relations[0].start.month == 1 && relations[0].start.day == 1 &&
                  relations[0].start.session == session.number && relations[0].start.size == sizeof(AnvilGameDate) &&
                  relations[0].end.size == 0 && relations[0].end.year == 0));
            CHECK((world->country_relations("TUR", ANVIL_GAME_RELATION_ALLIANCE, relations, 4, &count) == ANVIL_OK &&
                  count == 1 && std::strcmp(relations[0].first.text, "RUS") == 0));
            // Military access has a list per side.
            CHECK((world->country_relations("RUS", ANVIL_GAME_RELATION_MILITARY_ACCESS, relations, 4, &count) ==
                      ANVIL_OK &&
                  count == 1 && std::strcmp(relations[0].first.text, "RUS") == 0));
            CHECK((world->country_relations("RUS", ANVIL_GAME_RELATION_GIVING_MILITARY_ACCESS, relations, 4, &count) ==
                      ANVIL_OK &&
                  count == 0));
            CHECK((world->country_relations("TUR", ANVIL_GAME_RELATION_GIVING_MILITARY_ACCESS, relations, 4, &count) ==
                      ANVIL_OK &&
                  count == 1 && std::strcmp(relations[0].second.text, "TUR") == 0));
            CHECK((world->country_relations("RUS", ANVIL_GAME_RELATION_WARNING, relations, 4, &count) == ANVIL_OK &&
                  count == 1 && std::strcmp(relations[0].first.text, "TUR") == 0 && relations[0].start.size == 0 &&
                  relations[0].end.year == 1720 && relations[0].end.session == session.number));
            CHECK((world->country_relations("RUS", ANVIL_GAME_RELATION_ROYAL_MARRIAGE, relations, 4, &count) ==
                      ANVIL_OK &&
                  count == 0));
            CHECK((world->country_relations("RUS", ANVIL_GAME_RELATION_GUARANTEE, nullptr, 0, &count) == ANVIL_OK &&
                  count == 1));
            CHECK((world->country_relations("RUS", 8, relations, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country_relations(nullptr, 0, relations, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country_relations("RUS", 0, nullptr, 4, &count) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->country_relations("XXX", 0, relations, 4, &count) == ANVIL_ERROR_NOT_FOUND));
            // A relation that names neither country is not one of its own.
            FakeWorld::set(fake.relation[0], 0x18, game_tag("O00", 2, 7));
            CHECK(world->country_relations("TUR", ANVIL_GAME_RELATION_ALLIANCE, relations, 4, &count) ==
                  ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.relation[0], 0x18, game_tag("TUR", 1));

            char text[16] = {};
            uint32_t length = 0;
            CHECK((world->subject_type("RUS", "tur", text, sizeof text, &length) == ANVIL_OK &&
                  std::strcmp(text, "vassal") == 0 && length == 6));
            CHECK((world->subject_type("RUS", "TUR", text, 4, &length) == ANVIL_OK && std::strcmp(text, "vas") == 0 &&
                  length == 6));
            CHECK((world->subject_type("TUR", "RUS", text, sizeof text, &length) == ANVIL_ERROR_NOT_FOUND &&
                  world->subject_type("RUS", "XXX", text, sizeof text, &length) == ANVIL_ERROR_NOT_FOUND &&
                  world->subject_type("RUS", nullptr, text, sizeof text, &length) == ANVIL_ERROR_INVALID_ARGUMENT));

            CHECK((world->diplomacy_status("RUS", "tur", &status) == ANVIL_OK && status.size == sizeof(status) &&
                  status.opinion == -108 && status.timed_sum == -399 && status.trust == 99 && status.favors == 37590 &&
                  status.flags == ANVIL_GAME_DIPLOMACY_TRUCE));
            CHECK((world->diplomacy_status("TUR", "RUS", &status) == ANVIL_OK && status.opinion == -200 &&
                  status.timed_sum == 0 && status.trust == 50 && status.favors == 0 && status.flags == 0));
            CHECK((world->diplomacy_status("RUS", "RUS", &status) == ANVIL_ERROR_INVALID_ARGUMENT &&
                  world->diplomacy_status("RUS", "O00", &status) == ANVIL_ERROR_NOT_FOUND &&  // owns no province
                  world->diplomacy_status("O00", "RUS", &status) == ANVIL_ERROR_NOT_FOUND &&
                  world->diplomacy_status("RUS", "XXX", &status) == ANVIL_ERROR_NOT_FOUND &&
                  world->diplomacy_status("RUS", "TUR", nullptr) == ANVIL_ERROR_INVALID_ARGUMENT));
            // A struct as an older header knows it: nothing behind its size is written.
            struct Older {
                uint32_t size;
                int32_t opinion;
                uint32_t guard;
            } older{offsetof(AnvilGameDiplomacyStatus, timed_sum), 0, 0xA5A5A5A5u};
            CHECK((world->diplomacy_status("RUS", "TUR", reinterpret_cast<AnvilGameDiplomacyStatus*>(&older)) ==
                      ANVIL_OK &&
                  older.opinion == -108 && older.guard == 0xA5A5A5A5u));
            // The cache does not reach TUR yet: no fallback, no read past its end.
            FakeWorld::set(fake.rus, 0x2388, reinterpret_cast<uintptr_t>(fake.rus_opinions + 1));
            CHECK(world->diplomacy_status("RUS", "TUR", &status) == ANVIL_ERROR_NOT_FOUND);
            FakeWorld::set(fake.rus, 0x2388, reinterpret_cast<uintptr_t>(fake.rus_opinions + 3));
            // A status that is not this country's.
            FakeWorld::set(fake.rus_statuses[1], 0, reinterpret_cast<uintptr_t>(fake.tur + 0x14F8));
            CHECK(world->diplomacy_status("RUS", "TUR", &status) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.rus_statuses[1], 0, reinterpret_cast<uintptr_t>(fake.rus + 0x14F8));
            FakeWorld::set(fake.rus_statuses[1], 0x10, game_tag("O00", 2, 7));
            CHECK(world->diplomacy_status("RUS", "TUR", &status) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.rus_statuses[1], 0x10, game_tag("TUR", 1));

            AnvilGameTag tags[4] = {};
            CHECK((world->country_rivals("RUS", tags, 4, &count) == ANVIL_OK && count == 1 &&
                  std::strcmp(tags[0].text, "TUR") == 0));
            CHECK((world->country_rivals("TUR", nullptr, 0, &count) == ANVIL_OK && count == 0));
            FakeWorld::set(fake.rival_node, 0x28, reinterpret_cast<uintptr_t>(fake.rival_node));  // a loop
            CHECK(world->country_rivals("RUS", tags, 4, &count) == ANVIL_ERROR_INTERNAL);
            FakeWorld::set(fake.rival_node, 0x28, uintptr_t{0});
            AnvilGameTag overlord{};
            CHECK((world->country_overlord("TUR", &overlord) == ANVIL_OK && std::strcmp(overlord.text, "RUS") == 0));
            CHECK((world->country_overlord("RUS", &overlord) == ANVIL_ERROR_NOT_FOUND &&
                  world->country_overlord("RUS", nullptr) == ANVIL_ERROR_INVALID_ARGUMENT));
            CHECK((world->country_subjects("RUS", tags, 4, &count) == ANVIL_OK && count == 1 &&
                  std::strcmp(tags[0].text, "TUR") == 0));
            CHECK((world->country_subjects("TUR", tags, 4, &count) == ANVIL_OK && count == 0));
        };
        frame(game.app, 1);
        CHECK(ran);
        g_in_frame_handler = nullptr;

        anvil_game::WorldLayout l;
        std::vector<anvil_game::RelationEntry> none;
        std::vector<AnvilGameTag> no_tags;
        AnvilGameTag tag{};
        std::string text;
        AnvilGameDiplomacyStatus nothing{};
        CHECK((anvil_game::read_relations(l, "RUS", 0, none) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_subject_type(l, "RUS", "TUR", text) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_diplomacy_status(l, "RUS", "TUR", nothing) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_rivals(l, "RUS", no_tags) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_overlord(l, "RUS", tag) == ANVIL_ERROR_NOT_DECLARED &&
              anvil_game::read_subjects(l, "RUS", no_tags) == ANVIL_ERROR_NOT_DECLARED));
    });

    co_yield "anvil-game: the campaign's events after outer frames";
    anvil_test::guarded([&] {
        constexpr int32_t kDay = 24;
        constexpr int32_t k31Dec = 43'800'000 + 1719 * 365 * kDay + 364 * kDay;
        game.set_date(k31Dec - 2 * kDay);
        frame(game.app, 1);  // far ahead: a day and a month
        campaign.clear();
        game.set_date(k31Dec - kDay);
        frame(game.app, 1);
        CHECK((campaign == std::vector<std::string>{"day 1 1719.12.30"}));
        // A frame inside a game update moves the date; the next outer frame reports it.
        game.set_date(k31Dec);
        frame(game.app, 0);
        CHECK(campaign.size() == 1);
        frame(game.app, 1);
        CHECK((campaign.size() == 2 && campaign[1] == "day 1 1719.12.31"));
        campaign.clear();
        game.set_date(k31Dec + kDay);
        frame(game.app, 1);
        CHECK((campaign == std::vector<std::string>{"day 1 1720.1.1", "month 1 1720.1.1", "year 1 1720.1.1"}));

        // Wars: the Great War ran from the start; a new one is told on the next day, once.
        auto& fake_wars = *reinterpret_cast<int32_t*>(game.root + 0x1E3C);
        campaign.clear();
        fake_wars = 2;
        frame(game.app, 1);
        CHECK(campaign.empty());  // no new day: the wars are not read
        game.set_date(k31Dec + 2 * kDay);
        frame(game.app, 1);
        CHECK((campaign == std::vector<std::string>{"day 1 1720.1.2", "war started Small TUR RUS"}));
        game.set_date(k31Dec + 3 * kDay);
        frame(game.app, 1);
        CHECK(campaign.size() == 3);
        fake_wars = 1;
        game.set_date(k31Dec + 4 * kDay);
        frame(game.app, 1);
        CHECK((campaign.size() == 5 && campaign[4] == "war ended Small TUR RUS"));

        // A new war at the Great War's address (anvil#538): its history now
        // dates it, so the next day ends the old war and starts the new one.
        auto* great = *reinterpret_cast<uint8_t**>(*reinterpret_cast<uintptr_t*>(game.root + 0x1E30));
        alignas(8) static uint8_t entry[0x48] = {};
        alignas(8) static uintptr_t node[3] = {};
        FakeWorld::set(entry, 0x10, int32_t{k31Dec + 4 * kDay});
        node[0] = reinterpret_cast<uintptr_t>(entry);
        FakeWorld::set(great, 0x128, reinterpret_cast<uintptr_t>(node));
        std::memcpy(great + 0x28, "Third War", 9);
        campaign.clear();
        game.set_date(k31Dec + 5 * kDay);
        frame(game.app, 1);
        CHECK((campaign == std::vector<std::string>{"day 1 1720.1.5", "war ended Great War RUS TUR",
                                                    "war started Third War RUS TUR"}));
        game.set_date(k31Dec + 6 * kDay);
        frame(game.app, 1);
        CHECK(campaign.size() == 4);  // the same war the next day
        // An entry of year 1 does not date a war: the game's start-date getter of a war skips it.
        FakeWorld::set(entry, 0x10, int32_t{anvil_game::kUnsetDate});
        std::memcpy(great + 0x28, "Great War", 9);
        game.set_date(k31Dec + 7 * kDay);
        frame(game.app, 1);
        CHECK((campaign.size() == 7 && campaign[5] == "war ended Third War RUS TUR" &&
              campaign[6] == "war started Great War RUS TUR"));
        FakeWorld::set(great, 0x128, uintptr_t{0});
        game.set_date(k31Dec + 8 * kDay);
        frame(game.app, 1);
        CHECK(campaign.size() == 8);  // no history at all: the same start date, nothing told

        // Province owners: compared on each new day, one event per province.
        auto* provinces = *reinterpret_cast<uint8_t**>(game.root + 0x1CA8);
        const auto province = [&](int id) { return provinces + id * FakeWorld::kProvinceSize; };
        const uint64_t moskva_owner = *reinterpret_cast<uint64_t*>(province(1) + 0x468);
        const uint64_t wasteland_owner = *reinterpret_cast<uint64_t*>(province(2) + 0x468);
        CHECK(owners_heard.empty());  // nothing changed so far
        FakeWorld::set(province(1), 0x468, game_tag("TUR", 1));
        FakeWorld::set(province(2), 0x468, game_tag("RUS", 0));
        frame(game.app, 1);
        CHECK(owners_heard.empty());  // no new day: the owners are not read
        game.set_date(k31Dec + 9 * kDay);
        frame(game.app, 1);
        CHECK((owners_heard == std::vector<std::string>{"1 TUR RUS", "2 RUS -"}));
        game.set_date(k31Dec + 10 * kDay);
        frame(game.app, 1);
        CHECK(owners_heard.size() == 2);  // told once
        // A read that fails (province 3 holds another ID) skips the day: nothing looks changed.
        FakeWorld::set(province(1), 0x468, moskva_owner);
        FakeWorld::set(province(3), 0x20, 7);
        game.set_date(k31Dec + 11 * kDay);
        frame(game.app, 1);
        CHECK(owners_heard.size() == 2);
        FakeWorld::set(province(3), 0x20, 3);
        game.set_date(k31Dec + 12 * kDay);
        frame(game.app, 1);
        CHECK((owners_heard.size() == 3 && owners_heard[2] == "1 RUS TUR"));
        FakeWorld::set(province(2), 0x468, wasteland_owner);
        game.set_date(k31Dec + 13 * kDay);
        frame(game.app, 1);
        CHECK((owners_heard.size() == 4 && owners_heard[3] == "2 - RUS"));
        owners_heard.clear();

        // The player's country: formed, observed, then a new session starts a new baseline.
        campaign.clear();
        FakeWorld::set(game.root, 0x1E60, game_tag("TUR", 1));
        frame(game.app, 1);
        CHECK((campaign == std::vector<std::string>{"player RUS TUR"}));
        FakeWorld::set(game.root, 0x1E60, game_tag("O00", 2, 7));
        FakeWorld::set(game.root, 0x1E68, game_tag("RUS", 0));
        frame(game.app, 1);
        CHECK((campaign.size() == 2 && campaign[1] == "player TUR RUS"));
        frame(game.app, 1);
        CHECK(campaign.size() == 2);
        campaign.clear();
        const auto set_session = reinterpret_cast<void (*)(void*, void*)>(image.address(0x756A30));
        FakeWorld::set(game.root, 0x1E60, game_tag("TUR", 1));
        game.set_date(k31Dec - 100 * kDay);
        fake_wars = 2;
        set_session(game.root, game.session);
        frame(game.app, 1);
        CHECK((campaign.empty() && owners_heard.empty()));
        fake_wars = 1;
    });

    co_yield "anvil-game.peace: the game's peace treaty, told after the outer frame before the wars";
    anvil_test::guarded([&] {
        constexpr int32_t kDay = 24;
        const auto execute = reinterpret_cast<void (*)(void*)>(image.address(0x976730));
        auto& fake_wars = *reinterpret_cast<int32_t*>(game.root + 0x1E3C);
        const uint64_t great = *reinterpret_cast<uintptr_t*>(*reinterpret_cast<uintptr_t*>(game.root + 0x1E30));
        // The offer: TUR gives to O00, a separate peace in the Great War (RUS and O00
        // against TUR), which O00 demanded; two of its three valid terms are chosen.
        alignas(8) static uint8_t offer[0x1C0];
        alignas(8) static uint8_t terms[3][0x30];
        static uintptr_t valid[3];
        for (int i = 0; i < 3; ++i) valid[i] = reinterpret_cast<uintptr_t>(terms[i]);
        terms[0][0x20] = 1;
        terms[2][0x20] = 1;
        const auto set_offer = [&](uint64_t giver, uint64_t taker, bool demand, int count) {
            FakeWorld::set(offer, 0x10, giver);
            FakeWorld::set(offer, 0x18, taker);
            offer[0x20] = demand ? 1 : 0;
            FakeWorld::set(offer, 0x88, reinterpret_cast<uintptr_t>(valid));
            FakeWorld::set(offer, 0x90, reinterpret_cast<uintptr_t>(valid + count));
        };
        CHECK(ANVIL_GAME_SUPPORTS(service, ANVIL_GAME_CAN_EVENT_PEACE));
        int32_t date = 0;
        std::memcpy(&date, game.root + 0x1DD0, sizeof date);

        // Signed in a frame without a new day: told after it.
        set_offer(game_tag("TUR", 1), game_tag("O00", 2, 7), true, 3);
        campaign.clear();
        const int runs = g_fake_peaces;
        execute(offer);
        CHECK((g_fake_peaces == runs + 1 && campaign.empty()));
        frame(game.app, 1);
        CHECK((campaign == std::vector<std::string>{"peace TUR O00 flags=1 terms=2 war=" + std::to_string(great)}));
        frame(game.app, 1);
        CHECK(campaign.size() == 1);  // told once

        // A white peace RUS offered to TUR, which ends the Great War on that day: the
        // day, then the peace, then the war's end.
        campaign.clear();
        set_offer(game_tag("TUR", 1), game_tag("RUS", 0), false, 0);
        std::memset(terms[1], 0, sizeof terms[1]);
        execute(offer);
        fake_wars = 0;
        game.set_date(date + kDay);
        frame(game.app, 1);
        // The fake list empties, so its other war ends that day too, after the peace.
        const bool white = campaign.size() == 4 && campaign[0].rfind("day 1 ", 0) == 0 &&
                           campaign[1] == "peace TUR RUS flags=2 terms=0 war=" + std::to_string(great) &&
                           campaign[2] == "war ended Great War RUS TUR" && campaign[3] == "war ended Small TUR RUS";
        CHECK(white);
        if (!white) {
            for (const std::string& e : campaign) std::printf("    heard: %s\n", e.c_str());
        }
        fake_wars = 1;
        game.set_date(date + 2 * kDay);
        frame(game.app, 1);  // the war's start again, as a new war

        // Two on one side (RUS and O00 both attack): no war between them, war 0.
        campaign.clear();
        set_offer(game_tag("O00", 2, 7), game_tag("RUS", 0), false, 1);
        execute(offer);
        frame(game.app, 1);
        CHECK((campaign == std::vector<std::string>{"peace O00 RUS flags=0 terms=1 war=0"}));

        // An offer whose terms cannot be read (their vector in the null page): the game
        // still runs the treaty, nobody is told.
        campaign.clear();
        FakeWorld::set(offer, 0x88, uintptr_t{0x10});
        FakeWorld::set(offer, 0x90, uintptr_t{0x18});
        const int before = g_fake_peaces;
        execute(offer);
        frame(game.app, 1);
        CHECK((g_fake_peaces == before + 1 && campaign.empty()));

        // Signed on another thread: told on the main thread, after the frame.
        set_offer(game_tag("TUR", 1), game_tag("O00", 2, 7), true, 1);
        std::thread([&] { execute(offer); }).join();
        frame(game.app, 1);
        CHECK((campaign == std::vector<std::string>{"peace TUR O00 flags=1 terms=1 war=" + std::to_string(great)}));

        // In a frame that ends the session (a save loaded), the treaty is dropped.
        campaign.clear();
        const auto set_session = reinterpret_cast<void (*)(void*, void*)>(image.address(0x756A30));
        execute(offer);
        set_session(game.root, game.session);
        frame(game.app, 1);
        CHECK(campaign.empty());
        frame(game.app, 1);
        CHECK(campaign.empty());
        game.set_date(date);
    });

    co_yield "anvil-game.commands: the unit panel's commands, posted to the session";
    anvil_test::guarded([&] {
        const auto* commands = static_cast<const AnvilGameCommandsService*>(
            bus.get_service(ANVIL_GAME_COMMANDS_SERVICE, ANVIL_GAME_COMMANDS_SERVICE_VERSION));
        CHECK((commands != nullptr && ANVIL_GAME_COMMANDS_HAS(commands, post)));
        CHECK(contains(log, "anvil-game: service anvil-game.commands v1 to v3: drill yes, merge yes, split yes, "
                            "event option yes, speed yes, explore yes (sea and coast yes, stop yes), move yes, areas yes"));
        CHECK(bus.get_service(ANVIL_GAME_COMMANDS_SERVICE, 1) == commands);
        CHECK(bus.get_service(ANVIL_GAME_COMMANDS_SERVICE, 2) == commands);
        if (commands == nullptr) return;
        // Every type of this build, asked before posting (ADR 0024); no new version for them.
        for (uint32_t type = ANVIL_GAME_COMMANDS_CAN_DRILL; type <= ANVIL_GAME_COMMANDS_CAN_SUPPRESS_AREA; ++type) {
            CHECK(ANVIL_GAME_COMMANDS_SUPPORTS(commands, type));
        }
        CHECK((!ANVIL_GAME_COMMANDS_SUPPORTS(commands, 0) && !ANVIL_GAME_COMMANDS_SUPPORTS(commands, 10)));
        CHECK((ANVIL_GAME_COMMANDS_SUPPORTS(commands, ANVIL_GAME_COMMANDS_CAN_EXPLORE_SEA) &&
              ANVIL_GAME_COMMANDS_SUPPORTS(commands, ANVIL_GAME_COMMANDS_CAN_EXPLORE_COAST)));
        CHECK(bus.get_service(ANVIL_GAME_COMMANDS_SERVICE, ANVIL_GAME_COMMANDS_SERVICE_VERSION + 1) == nullptr);
        // The game's functions, verified at load, now jump to the stand-ins.
        const auto jump = [&](uint32_t rva, const void* target) {
            image.put(rva, {0x48, 0xB8});
            image.put_pointer(rva + 2, reinterpret_cast<uintptr_t>(target));
            image.put(rva + 10, {0xFF, 0xE0});
        };
        jump(0x14CA2D0, reinterpret_cast<const void*>(&fake_command_post));
        jump(0x1A332D4, reinterpret_cast<const void*>(&fake_command_new));
        jump(0xD671A0, reinterpret_cast<const void*>(&fake_drill_command));
        jump(0xD63680, reinterpret_cast<const void*>(&fake_split_command));
        jump(0xD5FF20, reinterpret_cast<const void*>(&fake_merge_command));
        jump(0xD6CD30, reinterpret_cast<const void*>(&fake_stop_command));
        jump(0x10BC2D0, reinterpret_cast<const void*>(&fake_option_selected));
        // The idler's game (+0x330 on Steam) and its session (+0x370), with the hot-join flag at +0x7D7.
        alignas(8) static uint8_t application[0x400] = {};
        alignas(8) static uint8_t session[0x880] = {};
        FakeWorld::set(game.session, 0x330, reinterpret_cast<uintptr_t>(application));
        FakeWorld::set(application, 0x370, reinterpret_cast<uintptr_t>(session));
        // RUS again, with a second army in Moskva that does not drill.
        FakeWorld& fake = *new FakeWorld;
        fake.install(game.root, image);
        fake.install_units(game.session, image);
        alignas(8) static uint8_t army2[0x260] = {};
        alignas(8) static uint8_t node2[0x20] = {};
        std::memcpy(army2, fake.army, sizeof army2);
        constexpr uint64_t kArmy2 = 0x000003EB00000036;
        FakeWorld::set(army2, 0x20, kArmy2);
        FakeWorld::set(army2, 0x1F8, reinterpret_cast<uintptr_t>(fake.idle));
        FakeWorld::set(node2, 0, reinterpret_cast<uintptr_t>(army2));
        FakeWorld::set(fake.unit_nodes[1], 0x10, reinterpret_cast<uintptr_t>(node2));
        FakeWorld::set(fake.rus, 0xD18 + 0x10, int32_t{3});
        FakeWorld::set(game.root, 0x1E60, game_tag("RUS", 0));
        game.set_session(game.session);
        frame(game.app, 1);

        // anvil.control, as the core registers it, and the gameplay plugin it knows.
        static AnvilControlService control{};
        control.size = sizeof(control);
        control.plugin_of = fake_plugin_of;
        bus.register_service("anvil", ANVIL_CONTROL_SERVICE, ANVIL_CONTROL_VERSION, &control);
        g_command_caller = new AnvilPlugin;
        AnvilPlugin* caller = g_command_caller;

        const AnvilGameUnitRef army = {FakeWorld::kArmyId, {"RUS"}, ANVIL_GAME_UNIT_ARMY};
        const AnvilGameUnitRef idle = {kArmy2, {"rus"}, ANVIL_GAME_UNIT_ARMY};
        const AnvilGameUnitRef navy = {FakeWorld::kNavyId, {"RUS"}, ANVIL_GAME_UNIT_NAVY};
        AnvilGameUnitRef refs[2] = {army, idle};
        AnvilGameCommand c{};
        c.size = sizeof(c);
        c.type = ANVIL_GAME_COMMAND_DRILL;
        c.flags = ANVIL_GAME_COMMAND_START;
        c.count = 2;
        c.units = refs;
        AnvilGameCommandResult out{};
        out.size = sizeof(out);
        CHECK(commands->post(caller, &c, &out) == ANVIL_ERROR_WRONG_PHASE);  // between frames
        CHECK(g_game_commands.calls.empty());

        const std::string session_text = pointer_text(session);
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            CHECK(commands->post(plugin, &c, &out) == ANVIL_ERROR_UNSUPPORTED);  // anvil-game is no gameplay plugin
            // Start over both: the drilling one is skipped, the other gets the button's command.
            CHECK((commands->post(caller, &c, &out) == ANVIL_OK && out.posted == 1 && out.skipped == 1 && out.refused == 0));
            CHECK((g_game_commands.calls ==
                   std::vector<std::string>{"new 68", "drill " + pointer_text(army2) + " 36", "post " + session_text}));
            g_game_commands.calls.clear();
            // Stop: the drilling one.
            c.flags = 0;
            CHECK((commands->post(caller, &c, &out) == ANVIL_OK && out.posted == 1 && out.skipped == 1));
            CHECK((g_game_commands.calls.size() == 3 &&
                  g_game_commands.calls[1] == "drill " + pointer_text(fake.army) + " 36"));
            g_game_commands.calls.clear();
            // Split the three regiments: two go.
            c.type = ANVIL_GAME_COMMAND_SPLIT;
            c.count = 1;
            CHECK((commands->post(caller, &c, &out) == ANVIL_OK && out.posted == 1 && out.skipped == 0));
            CHECK((g_game_commands.calls ==
                   std::vector<std::string>{"new 78", "split " + pointer_text(fake.army) + " 2", "post " + session_text}));
            g_game_commands.calls.clear();
            // Merge the two armies in Moskva, into the first.
            c.type = ANVIL_GAME_COMMAND_MERGE;
            c.count = 2;
            CHECK((commands->post(caller, &c, &out) == ANVIL_OK && out.posted == 1));
            CHECK((g_game_commands.calls ==
                   std::vector<std::string>{"new 68", "merge " + pointer_text(fake.army) + " " + pointer_text(army2) + " (2)",
                                            "post " + session_text}));
            g_game_commands.calls.clear();
            // Refused by the session: freed through slot 0.
            g_game_commands.allowed = false;
            CHECK((commands->post(caller, &c, &out) == ANVIL_OK && out.posted == 0 && out.refused == 1));
            CHECK((g_game_commands.calls.size() == 4 && g_game_commands.calls[3] == "free 1"));
            g_game_commands.allowed = true;
            g_game_commands.calls.clear();

            // Stop the navy's sea exploration: the stop-mission command with the navy, its id and the
            // land button's reason 0x36, as the siege panel's Cancel builds it; asked, then posted.
            alignas(8) static uint8_t exploring[0x10] = {};
            static uintptr_t exploring_vtable[11] = {};
            image.put(0x1761F78, {0xB8, 0x05, 0x00, 0x00, 0x00, 0xC3});  // mov eax,5 (EXPLORE); ret
            exploring_vtable[10] = image.address(0x1761F78);
            FakeWorld::set(exploring, 0, reinterpret_cast<uintptr_t>(exploring_vtable));
            FakeWorld::set(fake.navy, 0x1F8, reinterpret_cast<uintptr_t>(exploring));
            AnvilGameUnitRef fleet[1] = {navy};
            AnvilGameCommand stop{};
            stop.size = sizeof(stop);
            stop.type = ANVIL_GAME_COMMAND_EXPLORE;
            stop.explore = ANVIL_GAME_EXPLORE_STOP;
            stop.count = 1;
            stop.units = fleet;
            CHECK((commands->post(caller, &stop, &out) == ANVIL_OK && out.posted == 1 && out.skipped == 0 &&
                  out.refused == 0));
            CHECK((g_game_commands.calls == std::vector<std::string>{"new 70", "stop", "valid", "post " + session_text}));
            if (!g_game_commands.posted.empty()) {
                const void* made = g_game_commands.posted.back();
                CHECK(at_offset<uintptr_t>(made, 0x50) == reinterpret_cast<uintptr_t>(fake.navy));
                CHECK(at_offset<uint64_t>(made, 0x58) == FakeWorld::kNavyId);
                CHECK(at_offset<uint8_t>(made, 0x60) == 0x36);
            }
            g_game_commands.calls.clear();
            // Its IsValid says no: freed through slot 0, not posted.
            g_command_valid = false;
            CHECK((commands->post(caller, &stop, &out) == ANVIL_OK && out.posted == 0 && out.refused == 1));
            CHECK((g_game_commands.calls == std::vector<std::string>{"new 70", "stop", "valid", "free 1"}));
            g_command_valid = true;
            g_game_commands.calls.clear();
            // An idle navy is skipped, nothing built.
            FakeWorld::set(fake.navy, 0x1F8, reinterpret_cast<uintptr_t>(fake.idle));
            CHECK((commands->post(caller, &stop, &out) == ANVIL_OK && out.posted == 0 && out.skipped == 1));
            CHECK(g_game_commands.calls.empty());

            // Nothing reaches the game: a navy with an army, a foreign or gone unit, a hot-join, a suspended caller.
            refs[1] = navy;
            CHECK(commands->post(caller, &c, &out) == ANVIL_ERROR_INVALID_ARGUMENT);
            refs[1] = {FakeWorld::kArmyId, {"TUR"}, ANVIL_GAME_UNIT_ARMY};
            CHECK(commands->post(caller, &c, &out) == ANVIL_ERROR_NOT_FOUND);
            refs[1] = {777, {"RUS"}, ANVIL_GAME_UNIT_ARMY};
            CHECK(commands->post(caller, &c, &out) == ANVIL_ERROR_NOT_FOUND);
            refs[1] = idle;
            session[0x7D7] = 1;
            CHECK(commands->post(caller, &c, &out) == ANVIL_ERROR_WRONG_PHASE);
            session[0x7D7] = 0;
            g_command_caller_suspended = 1;
            CHECK(commands->post(caller, &c, &out) == ANVIL_ERROR_SUSPENDED);
            g_command_caller_suspended = 0;
            // Observe mode: the player has no units of its own.
            FakeWorld::set(game.root, 0x1E60, game_tag("O00", 2, 7));
            FakeWorld::set(game.root, 0x1E68, game_tag("RUS", 0));
            CHECK(commands->post(caller, &c, &out) == ANVIL_ERROR_NOT_FOUND);
            FakeWorld::set(game.root, 0x1E60, game_tag("RUS", 0));
            CHECK(g_game_commands.calls.empty());

            // An event window in the idler's pop-ups (head at +0x78 on Steam), after another pop-up:
            // pending id 7, waiting, the buttons of options 0 (enabled) and 2 (disabled).
            alignas(8) static uint8_t other[0x10] = {};
            alignas(8) static uint8_t window[0x3E8] = {};
            alignas(8) static uint8_t nodes[2][0x20] = {};
            alignas(8) static uint8_t button0[0x130] = {}, button2[0x130] = {};
            alignas(8) static uint8_t button_nodes[2][0x20] = {};
            FakeWorld::set(window, 0, image.address(0x1D590F8));  // the event window's vtable on Steam
            FakeWorld::set(window, 0x120, int32_t{7});
            window[0x124] = 1;
            FakeWorld::set_short_string(button0 + 0x38, "6053_0");
            FakeWorld::set_short_string(button2 + 0x38, "6053_2");
            FakeWorld::set(button2, 0x124, int32_t{3});
            FakeWorld::set(button_nodes[0], 0, reinterpret_cast<uintptr_t>(button0));
            FakeWorld::set(button_nodes[0], 0x10, reinterpret_cast<uintptr_t>(button_nodes[1]));
            FakeWorld::set(button_nodes[1], 0, reinterpret_cast<uintptr_t>(button2));
            FakeWorld::set(window, 0x208, reinterpret_cast<uintptr_t>(button_nodes[0]));
            FakeWorld::set(nodes[0], 0, reinterpret_cast<uintptr_t>(other));
            FakeWorld::set(nodes[0], 0x10, reinterpret_cast<uintptr_t>(nodes[1]));
            FakeWorld::set(nodes[1], 0, reinterpret_cast<uintptr_t>(window));
            FakeWorld::set(game.session, 0x78, reinterpret_cast<uintptr_t>(nodes[0]));
            FakeWorld::set(session, 0x58, uintptr_t{1});  // a server
            session[0x55] = 1;                               // single player
            AnvilGameCommand e{};
            e.size = sizeof(e);
            e.type = ANVIL_GAME_COMMAND_EVENT_OPTION;
            e.pending_event_id = 7;
            CHECK((commands->post(caller, &e, &out) == ANVIL_OK && out.posted == 1));
            CHECK((g_game_commands.calls == std::vector<std::string>{"option " + pointer_text(window) + " 0"}));
            CHECK((commands->post(caller, &e, &out) == ANVIL_OK && out.skipped == 1));  // the keep-alive flag is clear now
            window[0x124] = 1;
            e.option_index = 2;
            CHECK(commands->post(caller, &e, &out) == ANVIL_ERROR_WRONG_PHASE);
            e.option_index = 1;
            CHECK(commands->post(caller, &e, &out) == ANVIL_ERROR_INVALID_ARGUMENT);
            e.option_index = 0;
            e.pending_event_id = 8;
            CHECK(commands->post(caller, &e, &out) == ANVIL_ERROR_NOT_FOUND);
            e.pending_event_id = 7;
            // Neither a dummy session nor posting allowed: refused, the window untouched.
            session[0x55] = 0;
            session[0x80D] = 0;
            CHECK((commands->post(caller, &e, &out) == ANVIL_OK && out.refused == 1 && window[0x124] == 1));
            session[0x80D] = 1;
            CHECK((commands->post(caller, &e, &out) == ANVIL_OK && out.posted == 1));
            CHECK(g_game_commands.calls.size() == 2);
            FakeWorld::set(game.session, 0x78, uintptr_t{0});
        };
        frame(game.app, 1);
        CHECK(ran);
        g_in_frame_handler = nullptr;
        for (void* p : g_game_commands.posted) std::free(p);
        g_game_commands.posted.clear();
        FakeWorld::set(game.root, 0x1E60, game_tag("TUR", 1));
    });

    co_yield "anvil-game: the world and the commands are closed while a session ends, also by a save loaded in the game";
    anvil_test::guarded([&] {
        const auto* world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        const auto* commands = static_cast<const AnvilGameCommandsService*>(
            bus.get_service(ANVIL_GAME_COMMANDS_SERVICE, ANVIL_GAME_COMMANDS_SERVICE_VERSION));
        CHECK((world != nullptr && commands != nullptr && g_command_caller != nullptr));
        if (world == nullptr || commands == nullptr || g_command_caller == nullptr) return;
        FakeWorld::set(game.root, 0x1E60, game_tag("RUS", 0));
        game.set_session(game.session);
        frame(game.app, 1);
        CHECK(service->session(nullptr) == 1);
        static AnvilGameUnitRef army = {FakeWorld::kArmyId, {"RUS"}, ANVIL_GAME_UNIT_ARMY};
        static AnvilGameCommand stop{};
        stop.size = sizeof(stop);
        stop.type = ANVIL_GAME_COMMAND_DRILL;
        stop.count = 1;
        stop.units = &army;
        // What a SESSION handler gets from the world and the commands: "ended player 5 limit 0 post 5 in 0".
        std::vector<std::string> answers;
        g_game_commands.calls.clear();
        g_in_session_handler = [&](const AnvilGameSession& s) {
            AnvilGameTag tag{};
            AnvilGameCommandResult out{};
            out.size = sizeof(out);
            const AnvilResult player = world->player(&tag);
            const int32_t limit = world->province_limit();
            const AnvilResult posted = commands->post(g_command_caller, &stop, &out);
            answers.push_back(std::string(s.change == ANVIL_GAME_SESSION_STARTED ? "started" : "ended") + " player " +
                              std::to_string(player) + " limit " + std::to_string(limit) + " post " +
                              std::to_string(posted) + " in " + std::to_string(service->session(nullptr)));
        };
        const auto closed = [](const char* change) {
            return std::string(change) + " player " + std::to_string(ANVIL_ERROR_WRONG_PHASE) + " limit 0 post " +
                   std::to_string(ANVIL_ERROR_WRONG_PHASE) + " in 0";
        };
        const std::string open = "started player " + std::to_string(ANVIL_OK) + " limit 4 post " +
                                 std::to_string(ANVIL_OK) + " in 1";

        // An exit to the menu, then the save again: closed on ENDED, open on STARTED.
        game.set_session(nullptr);
        frame(game.app, 1);
        CHECK(((answers == std::vector<std::string>{closed("ended")}) && g_game_commands.calls.empty()));
        game.set_session(game.session);
        frame(game.app, 1);
        CHECK((answers == std::vector<std::string>{closed("ended"), open}));
        CHECK(g_game_commands.calls.size() == 3);  // STARTED's post reached the new session
        answers.clear();
        g_game_commands.calls.clear();

        // A save loaded from the game menu: ENDED and STARTED in one frame. ENDED gets the same
        // answers as after the exit, not the new save's world, and nothing is posted into it.
        const auto set_session = reinterpret_cast<void (*)(void*, void*)>(image.address(0x756A30));
        game.set_session(nullptr);
        for (int i = 0; i < 5; ++i) set_session(game.root, game.session);
        frame(game.app, 1);
        CHECK((answers == std::vector<std::string>{closed("ended"), open}));
        CHECK((g_game_commands.calls.size() == 3 && g_game_commands.calls[0] == "new 68"));  // STARTED's post only

        g_in_session_handler = nullptr;
        g_game_commands.calls.clear();
        for (void* p : g_game_commands.posted) std::free(p);
        g_game_commands.posted.clear();
        FakeWorld::set(game.root, 0x1E60, game_tag("TUR", 1));
    });

    co_yield "anvil-game: anvil-script's world window opens the simulation's reads inside the game's update";
    anvil_test::guarded([&] {
        static const AnvilGameWorldService* world = nullptr;
        static const AnvilGameCommandsService* commands = nullptr;
        static const AnvilGameCameraService* camera = nullptr;
        world = static_cast<const AnvilGameWorldService*>(
            bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION));
        commands = static_cast<const AnvilGameCommandsService*>(
            bus.get_service(ANVIL_GAME_COMMANDS_SERVICE, ANVIL_GAME_COMMANDS_SERVICE_VERSION));
        camera = static_cast<const AnvilGameCameraService*>(
            bus.get_service(ANVIL_GAME_CAMERA_SERVICE, ANVIL_GAME_CAMERA_SERVICE_VERSION));
        const auto* windows = static_cast<const AnvilGameWorldWindowService*>(
            bus.get_service(ANVIL_GAME_WORLD_WINDOW_SERVICE, ANVIL_GAME_WORLD_WINDOW_SERVICE_VERSION));
        CHECK((world != nullptr && commands != nullptr && camera != nullptr && g_command_caller != nullptr &&
              windows != nullptr && windows->size == sizeof(AnvilGameWorldWindowService)));
        // Version 2, which a plugin asks for to read here, is the same table.
        CHECK(bus.get_service(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION_2) == world);
        // Its later province flags (ADR 0024).
        if (world != nullptr) {
            CHECK((ANVIL_GAME_WORLD_SUPPORTS(world, ANVIL_GAME_WORLD_CAN_PROVINCE_HRE) &&
                  ANVIL_GAME_WORLD_SUPPORTS(world, ANVIL_GAME_WORLD_CAN_PROVINCE_CITY) &&
                  ANVIL_GAME_WORLD_SUPPORTS(world, ANVIL_GAME_WORLD_CAN_PROVINCE_COASTAL) &&
                  ANVIL_GAME_WORLD_SUPPORTS(world, ANVIL_GAME_WORLD_CAN_PROVINCE_STATE) &&
                  !ANVIL_GAME_WORLD_SUPPORTS(world, 0) && !ANVIL_GAME_WORLD_SUPPORTS(world, 5)));
        }
        if (world == nullptr || commands == nullptr || camera == nullptr || g_command_caller == nullptr ||
            windows == nullptr) {
            return;
        }

        // The window is anvil-script's alone.
        static const AnvilGameWorldWindow* window = nullptr;
        g_script_plugin = new AnvilPlugin;
        CHECK(windows->claim(nullptr, &window) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(windows->claim(g_script_plugin, nullptr) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK((windows->claim(g_command_caller, &window) == ANVIL_ERROR_WRONG_KIND && window == nullptr));
        CHECK((windows->claim(g_script_plugin, &window) == ANVIL_OK && window != nullptr &&
              window->size == sizeof(AnvilGameWorldWindow)));
        if (window == nullptr) return;

        FakeWorld::set(game.root, 0x1E60, game_tag("RUS", 0));
        game.set_session(game.session);
        frame(game.app, 1);
        CHECK(service->session(nullptr) != 0);

        // What a callback sees from inside the game's update: "player limit / selection view at camera post".
        static AnvilGameUnitRef army = {FakeWorld::kArmyId, {"RUS"}, ANVIL_GAME_UNIT_ARMY};
        static AnvilGameCommand stop{};
        stop.size = sizeof(stop);
        stop.type = ANVIL_GAME_COMMAND_DRILL;
        stop.count = 1;
        stop.units = &army;
        static const auto look = []() -> std::string {
            AnvilGameTag tag{};
            AnvilGameUnitRef unit{};
            std::uint32_t count = 0;
            std::int32_t province = 0;
            AnvilGameCameraView view{};
            view.size = sizeof(view);
            AnvilGameCommandResult out{};
            out.size = sizeof(out);
            std::string seen = std::to_string(world->player(&tag)) + " " + std::to_string(world->province_limit()) + " /";
            for (const AnvilResult r :
                 {world->selected_units(&unit, 1, &count), world->province_view(&province),
                  world->selected_province(&province), world->province_at(0, 0, &province), world->unit_at(0, 0, &unit),
                  camera->view(&view), camera->pan(1, 0), commands->post(g_command_caller, &stop, &out)}) {
                seen += " " + std::to_string(r);
            }
            return seen;
        };
        const std::string phase = std::to_string(ANVIL_ERROR_WRONG_PHASE);
        std::string frame_only = " /";
        for (int i = 0; i < 8; ++i) frame_only += " " + phase;
        const std::string closed = phase + " 0" + frame_only;
        const std::string open = std::to_string(ANVIL_OK) + " 4" + frame_only;

        static std::vector<std::string> seen;
        static std::uint32_t entered = 0, nested = 0;
        seen.clear();
        g_game_commands.calls.clear();
        g_inside_frame = [] {
            seen.push_back(look());  // no window: as before
            entered = window->enter();
            seen.push_back(look());  // the simulation's reads answer; this client's view and the commands do not
            nested = window->enter();
            window->leave();
            seen.push_back(look());  // an inner window closed, the outer one still open
            window->leave();
            seen.push_back(look());
        };
        frame(game.app, 1);
        CHECK((entered == 1 && nested == 1));
        CHECK((seen == std::vector<std::string>{closed, open, open, closed}));
        CHECK(g_game_commands.calls.empty());  // nothing was posted from inside the update

        // Off the main thread nothing opens, and a leave there closes nothing.
        seen.clear();
        g_inside_frame = [] {
            entered = window->enter();
            std::thread([] {
                nested = window->enter();
                seen.push_back(look());
                window->leave();
            }).join();
            seen.push_back(look());
            window->leave();
        };
        frame(game.app, 1);
        CHECK((entered == 1 && nested == 0 && (seen == std::vector<std::string>{closed, open})));

        // A save that loads inside the update (the game puts a session into its root) keeps the
        // world closed in the window too, until the next frame reports the new session.
        seen.clear();
        g_inside_frame = [] {
            const auto set_session = reinterpret_cast<void (*)(void*, void*)>(g_set_session_address);
            set_session(g_window_root, g_window_session);
            window->enter();
            seen.push_back(look());
            window->leave();
        };
        g_set_session_address = reinterpret_cast<void*>(image.address(0x756A30));
        g_window_root = game.root;
        g_window_session = game.session;
        frame(game.app, 1);
        CHECK((seen == std::vector<std::string>{closed}));

        // The new session's first frame has run: open again. Outside a session: closed.
        seen.clear();
        g_inside_frame = [] {
            window->enter();
            seen.push_back(look());
            window->leave();
        };
        frame(game.app, 1);
        game.set_session(nullptr);
        frame(game.app, 1);  // the update of this frame still belongs to the session; its end closes it
        frame(game.app, 1);
        CHECK((seen == std::vector<std::string>{open, open, closed}));
        g_inside_frame = nullptr;

        // After a frame nothing changed: the whole world answers without a window.
        bool ran = false;
        g_in_frame_handler = [&] {
            ran = true;
            AnvilGameTag tag{};
            std::int32_t province = 0;
            CHECK((world->player(&tag) == ANVIL_OK && world->selected_province(&province) != ANVIL_ERROR_WRONG_PHASE));
        };
        game.set_session(game.session);
        frame(game.app, 1);
        frame(game.app, 1);
        CHECK(ran);
        for (void* posted : g_game_commands.posted) std::free(posted);
        g_game_commands.posted.clear();
        g_game_commands.calls.clear();
        FakeWorld::set(game.root, 0x1E60, game_tag("TUR", 1));
    });

    co_yield "anvil-game: a benchmark start quits on the core's event, on the main thread";
    anvil_test::guarded([&] {
        CHECK(contains(log, "anvil-game: benchmark start: the game quits after ready once every participant is done"));
        g_pushed.clear();
        // From another thread, as the core publishes it.
        std::thread([&] { bus.publish(ANVIL_BENCHMARK_EVENT_QUIT, nullptr); }).join();
        CHECK(g_pushed.empty());  // only after the next frame of the main loop
        frame(game.app, 1);
        CHECK((g_pushed == std::vector<uint32_t>{0x100}));
        CHECK(std::any_of(log.begin(), log.end(), [](const std::string& l) {
            return l.starts_with("anvil-game: benchmark start: SDL_QUIT pushed (frame ") && l.ends_with(", result 1)");
        }));

        // Someone took over SDL's table: no quit.
        image.put_pointer(0x1FB02C0, image.address(0x1761F20));
        bus.publish(ANVIL_BENCHMARK_EVENT_QUIT, nullptr);
        frame(game.app, 1);
        CHECK((g_pushed == std::vector<uint32_t>{0x100}));
        CHECK(contains(log, "anvil-game: benchmark start: SDL's SDL_PushEvent slot points elsewhere; not quitting"));
        image.put_pointer(0x1FB02C0, image.address(0x1746B90));
    });

    if (g_failures != 0) {
        for (const auto& l : log) std::printf("    log: %s\n", l.c_str());
    }
    co_return 0;
}

ANVIL_SEQUENCE(main_steps, main_sequence(anvil_test::argc(), anvil_test::argv()),
    "anvil-game: the session tracker",
    "anvil-game: the pending tracker",
    "anvil-game: dates decode as the game counts them",
    "anvil-game: the date's events",
    "anvil-game: text and tags of the world",
    "anvil-game: the wars' changes",
    "anvil-game: a new war at a reused address (anvil#538)",
    "anvil-game: the crash note names a province ID past the map and an idea loop on the stack",
    "anvil-game: the work queue",
    "anvil-game: the restart's rules (ADR 0012)",
    "anvil-game.commands: the rules, with a fake game",
    "anvil-game.commands: the game speed, with a fake game (version 3)",
    "anvil-game.commands: exploring and moving, with a fake game (version 3)",
    "anvil-game.commands: a fleet's sea and coast exploration of a listed region (1.29.0)",
    "anvil-game.commands: siege and rebel suppression by area, with a fake game (version 3)",
    "anvil-game: supports answers for this build's symbols (ADR 0024)",
    "anvil-game.commands: choosing an event option, with a fake game",
    "anvil-game: symbols verify and the plugin loads",
    "anvil-game: frames before readiness, nested frames, other threads",
    "anvil-game: readiness once, from the game's ready flag",
    "anvil-game: work runs on the main thread after the next frame, before its event",
    "anvil-game: sessions from the game root; the policy suspends in ironman and multiplayer",
    "anvil-game: a fault while reading the session changes nothing",
    "anvil-game: a save loaded from the game menu ends the session and starts the next",
    "anvil-game.save and .load: the game's own save and load, told after the outer frame",
    "anvil-game: the main menu from the front end's state, not over a loading screen",
    "anvil-game: restart() writes the game's own flags after the next frame (ADR 0012)",
    "anvil-game: out of sync from the handler and the game-speed object",
    "anvil-game: the game's write folder from PhysFS, once it is set",
    "anvil-game: the write folder's path",
    "anvil-game: the speed from the root and the pause from the game-speed object",
    "anvil-game: the GUI's keyboard from its text receiver and the shortcut editor",
    "anvil-game.camera: the map camera, and a pan as the arrow keys make it",
    "anvil-game.primitives: the game's allocator, strings, root, live date and console",
    "anvil-game: only anvil-game publishes its events",
    "anvil-game.world: reads on the main thread after an outer frame, in a session",
    "anvil-game.world: units and the selection",
    "anvil-game.world: a lookup by id reads up to its unit or war, not the whole list",
    "anvil-game.world: rulers, flags and variables",
    "anvil-game.world: a variable by its name, from its bucket",
    "anvil-game.world: pending events and statistics",
    "anvil-game.world: timed modifiers and the province view",
    "anvil-game.world: the selected province, the province and the unit under a point",
    "anvil-game.world: regions and the regions a fleet may explore",
    "anvil-game.world: diplomacy",
    "anvil-game: the campaign's events after outer frames",
    "anvil-game.peace: the game's peace treaty, told after the outer frame before the wars",
    "anvil-game.commands: the unit panel's commands, posted to the session",
    "anvil-game: the world and the commands are closed while a session ends, also by a save loaded in the game",
    "anvil-game: anvil-script's world window opens the simulation's reads inside the game's update",
    "anvil-game: a benchmark start quits on the core's event, on the main thread");
TEST_CASE("anvil-game: the session tracker", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: the session tracker"); }
TEST_CASE("anvil-game: the pending tracker", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: the pending tracker"); }
TEST_CASE("anvil-game: dates decode as the game counts them", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: dates decode as the game counts them"); }
TEST_CASE("anvil-game: the date's events", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: the date's events"); }
TEST_CASE("anvil-game: text and tags of the world", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: text and tags of the world"); }
TEST_CASE("anvil-game: the wars' changes", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: the wars' changes"); }
TEST_CASE("anvil-game: a new war at a reused address (anvil#538)", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: a new war at a reused address (anvil#538)"); }
TEST_CASE("anvil-game: the crash note names a province ID past the map and an idea loop on the stack", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: the crash note names a province ID past the map and an idea loop on the stack"); }
TEST_CASE("anvil-game: the work queue", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: the work queue"); }
TEST_CASE("anvil-game: the restart's rules (ADR 0012)", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: the restart's rules (ADR 0012)"); }
TEST_CASE("anvil-game.commands: the rules, with a fake game", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.commands: the rules, with a fake game"); }
TEST_CASE("anvil-game.commands: the game speed, with a fake game (version 3)", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.commands: the game speed, with a fake game (version 3)"); }
TEST_CASE("anvil-game.commands: exploring and moving, with a fake game (version 3)", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.commands: exploring and moving, with a fake game (version 3)"); }
TEST_CASE("anvil-game.commands: a fleet's sea and coast exploration of a listed region (1.29.0)", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.commands: a fleet's sea and coast exploration of a listed region (1.29.0)"); }
TEST_CASE("anvil-game.commands: siege and rebel suppression by area, with a fake game (version 3)", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.commands: siege and rebel suppression by area, with a fake game (version 3)"); }
TEST_CASE("anvil-game: supports answers for this build's symbols (ADR 0024)", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: supports answers for this build's symbols (ADR 0024)"); }
TEST_CASE("anvil-game.commands: choosing an event option, with a fake game", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.commands: choosing an event option, with a fake game"); }
TEST_CASE("anvil-game: symbols verify and the plugin loads", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: symbols verify and the plugin loads"); }
TEST_CASE("anvil-game: frames before readiness, nested frames, other threads", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: frames before readiness, nested frames, other threads"); }
TEST_CASE("anvil-game: readiness once, from the game's ready flag", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: readiness once, from the game's ready flag"); }
TEST_CASE("anvil-game: work runs on the main thread after the next frame, before its event", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: work runs on the main thread after the next frame, before its event"); }
TEST_CASE("anvil-game: sessions from the game root; the policy suspends in ironman and multiplayer", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: sessions from the game root; the policy suspends in ironman and multiplayer"); }
TEST_CASE("anvil-game: a fault while reading the session changes nothing", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: a fault while reading the session changes nothing"); }
TEST_CASE("anvil-game: a save loaded from the game menu ends the session and starts the next", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: a save loaded from the game menu ends the session and starts the next"); }
TEST_CASE("anvil-game.save and .load: the game's own save and load, told after the outer frame", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.save and .load: the game's own save and load, told after the outer frame"); }
TEST_CASE("anvil-game: the main menu from the front end's state, not over a loading screen", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: the main menu from the front end's state, not over a loading screen"); }
TEST_CASE("anvil-game: restart() writes the game's own flags after the next frame (ADR 0012)", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: restart() writes the game's own flags after the next frame (ADR 0012)"); }
TEST_CASE("anvil-game: out of sync from the handler and the game-speed object", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: out of sync from the handler and the game-speed object"); }
TEST_CASE("anvil-game: the game's write folder from PhysFS, once it is set", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: the game's write folder from PhysFS, once it is set"); }
TEST_CASE("anvil-game: the write folder's path", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: the write folder's path"); }
TEST_CASE("anvil-game: the speed from the root and the pause from the game-speed object", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: the speed from the root and the pause from the game-speed object"); }
TEST_CASE("anvil-game: the GUI's keyboard from its text receiver and the shortcut editor", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: the GUI's keyboard from its text receiver and the shortcut editor"); }
TEST_CASE("anvil-game.camera: the map camera, and a pan as the arrow keys make it", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.camera: the map camera, and a pan as the arrow keys make it"); }
TEST_CASE("anvil-game.primitives: the game's allocator, strings, root, live date and console", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.primitives: the game's allocator, strings, root, live date and console"); }
TEST_CASE("anvil-game: only anvil-game publishes its events", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: only anvil-game publishes its events"); }
TEST_CASE("anvil-game.world: reads on the main thread after an outer frame, in a session", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.world: reads on the main thread after an outer frame, in a session"); }
TEST_CASE("anvil-game.world: units and the selection", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.world: units and the selection"); }
TEST_CASE("anvil-game.world: a lookup by id reads up to its unit or war, not the whole list", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.world: a lookup by id reads up to its unit or war, not the whole list"); }
TEST_CASE("anvil-game.world: rulers, flags and variables", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.world: rulers, flags and variables"); }
TEST_CASE("anvil-game.world: a variable by its name, from its bucket", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.world: a variable by its name, from its bucket"); }
TEST_CASE("anvil-game.world: pending events and statistics", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.world: pending events and statistics"); }
TEST_CASE("anvil-game.world: timed modifiers and the province view", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.world: timed modifiers and the province view"); }
TEST_CASE("anvil-game.world: the selected province, the province and the unit under a point", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.world: the selected province, the province and the unit under a point"); }
TEST_CASE("anvil-game.world: regions and the regions a fleet may explore", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.world: regions and the regions a fleet may explore"); }
TEST_CASE("anvil-game.world: diplomacy", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.world: diplomacy"); }
TEST_CASE("anvil-game: the campaign's events after outer frames", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: the campaign's events after outer frames"); }
TEST_CASE("anvil-game.peace: the game's peace treaty, told after the outer frame before the wars", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.peace: the game's peace treaty, told after the outer frame before the wars"); }
TEST_CASE("anvil-game.commands: the unit panel's commands, posted to the session", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game.commands: the unit panel's commands, posted to the session"); }
TEST_CASE("anvil-game: the world and the commands are closed while a session ends, also by a save loaded in the game", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: the world and the commands are closed while a session ends, also by a save loaded in the game"); }
TEST_CASE("anvil-game: anvil-script's world window opens the simulation's reads inside the game's update", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: anvil-script's world window opens the simulation's reads inside the game's update"); }
TEST_CASE("anvil-game: a benchmark start quits on the core's event, on the main thread", "[anvil_game_plugin_tests]") { main_steps.step("anvil-game: a benchmark start quits on the core's event, on the main thread"); }

