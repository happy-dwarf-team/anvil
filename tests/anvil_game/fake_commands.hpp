// The stand-ins of the game's commands, primitives and console, and the listeners.
#pragma once

#include "anvil_game/fake_world.hpp"

namespace anvil_game_tests {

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
inline GameCommandsLog g_game_commands;
inline std::string pointer_text(const void* p) {
    char text[24];
    std::snprintf(text, sizeof text, "%p", p);
    return text;
}
inline void* fake_command_free(void* command, unsigned flags) {
    g_game_commands.calls.push_back("free " + std::to_string(flags));
    std::free(command);
    return command;
}
// Slot 8 (+0x40): the command's IsValid, as a move or a stop is asked before it is posted.
inline bool g_command_valid = true;
inline bool fake_command_is_valid(void*) {
    g_game_commands.calls.push_back("valid");
    return g_command_valid;
}
inline uintptr_t g_command_vtable[9] = {reinterpret_cast<uintptr_t>(&fake_command_free), 0, 0, 0, 0, 0, 0, 0,
                                 reinterpret_cast<uintptr_t>(&fake_command_is_valid)};
inline void* fake_command_new(size_t size) {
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
inline void* fake_operator_new(uint64_t size) {
    ++FakePrimitives::news;
    return std::malloc(size);
}
inline void fake_operator_delete(void* memory) {
    if (memory != nullptr) ++FakePrimitives::deletes;
    std::free(memory);
}
inline AnvilGameString* fake_string_assign(AnvilGameString* text, const char* chars, uint64_t count) {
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
inline void fake_string_clear(AnvilGameString* text) {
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
inline std::string fake_text(const AnvilGameString& s) {
    return std::string(s.capacity >= 16 ? s.text.pointer : s.text.buffer, static_cast<size_t>(s.length));
}
inline void* fake_console_dispatch(void* manager, FakeConsoleResult* result, const FakeTokens* tokens) {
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

inline void* fake_drill_command(void* command, const void* unit, uint8_t reason) {
    char text[64];
    std::snprintf(text, sizeof text, "drill %s %x", pointer_text(unit).c_str(), reason);
    g_game_commands.calls.push_back(text);
    return command;
}
inline void* fake_split_command(void* command, const void* unit, int32_t count) {
    g_game_commands.calls.push_back("split " + pointer_text(unit) + " " + std::to_string(count));
    return command;
}
// It walks the list as the merge command's constructor does: head, count, a node's unit and next.
inline void* fake_merge_command(void* command, const void* list) {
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
inline void* fake_stop_command(void* command) {
    g_game_commands.calls.push_back("stop");
    auto* bytes = static_cast<uint8_t*>(command);
    std::memset(bytes + 0x50, 0, 0x20);
    bytes[0x60] = 1;
    return command;
}
inline bool fake_command_post(void* session, void* command) {
    g_game_commands.calls.push_back("post " + pointer_text(session));
    if (!g_game_commands.allowed) return false;
    g_game_commands.posted.push_back(command);
    return true;
}

// The stand-in of option_selected (0x10BC2D0): what the button does, as far as the service sees it.
inline void fake_option_selected(void* window, int32_t option) {
    g_game_commands.calls.push_back("option " + pointer_text(window) + " " + std::to_string(option));
    static_cast<uint8_t*>(window)[0x124] = 0;
}

// What the world window's case hands to a captureless frame body.
inline void* g_set_session_address = nullptr;
inline void* g_window_root = nullptr;
inline void* g_window_session = nullptr;

// anvil.control's plugin_of, for one gameplay plugin and for anvil-script.
inline AnvilPlugin* g_command_caller = nullptr;
inline AnvilPlugin* g_script_plugin = nullptr;
inline int g_command_caller_suspended = 0;
inline int fake_plugin_of(const AnvilPlugin* plugin, AnvilControlPlugin* out) {
    if (plugin != nullptr && plugin == g_script_plugin) {
        out->id = "anvil-script";
        return 1;
    }
    if (plugin == nullptr || plugin != g_command_caller) return 0;
    out->id = "gp";
    out->affects_gameplay = 1;
    out->suspended = g_command_caller_suspended;
    return 1;
}

}  // namespace anvil_game_tests
