// anvil-script: the standard plugin that lets a gameplay plugin add effects of
// its own to EU4's script language (docs/adr/0008-plugin-script-effects.md,
// docs/spec/script-effects-v1.md).
//
// The game has no table of effect names: the effect member reader
// (effect_read_member, 0x5DEC50 on Steam) is a switch over the lexer's tokens
// through which every container effect parses its members. A function hook on
// its start compares the member's key with the registered keys; for one of them
// it builds an effect object of its own (the game's
// constructor, a copy of the game's vtable with five slots replaced, the
// parent's Append, the token), as the game builds its simple effects. Every
// other member goes on to the game.
//
// The parse runs on whichever threads the game parses on; the key table is
// complete and read-only by then (Registry::close on the first call).
//
// The Day end (docs/adr/0009-day-end.md): a function hook on the game
// state's daily update (daily_tick) calls the game's day, then the subscribers in
// the order they subscribed, on the main thread, before the day's command
// compares checksums.
//
// has_dlc for plugin names (anvil#316, docs/spec/has-dlc-v1.md): a function
// hook on the has_dlc trigger's assign (has_dlc_assign) takes a name "anvil:<id>" for itself and gives
// that trigger a copy of the game's vtable whose Evaluate answers from a table
// fixed when a session starts or ends. Every other name goes on to the game.
#include <anvil/anvil.hpp>
#include <anvil/anvil_game.h>
#include <anvil/anvil_script.h>

#define NOMINMAX
#include <windows.h>

#include "anvil_control.h"
#include "day_end.hpp"
#include "dlc_gate.hpp"
#include "registry.hpp"
#include "scripted.hpp"
#include "triggers.hpp"
#include "world_window.h"
#include "text.hpp"
#include "symbols.gen.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <new>
#include <string>

namespace {

using namespace anvil_script;

constexpr std::size_t kEffectSize = 0x38;  // the game's effect object
constexpr std::size_t kSlots = 19;         // the effect vtable, 0x98 bytes
constexpr std::size_t kSlotDeletingDtor = 0;
constexpr std::size_t kSlotReadBlock = 3;  // the block reader: void (reader&)
constexpr std::size_t kSlotReadMember = 4;
constexpr std::size_t kSlotGetDesc = 13;   // the description: string (scope&, string, int, bool)
constexpr std::size_t kSlotExecute = 15;   // the execute: void (scope&, int)
constexpr std::size_t kTokenText = 4;      // a token: lexer id, then the text
constexpr std::size_t kMaxValue = 255;
constexpr std::size_t kMaxLine = 511;
// The token the parser passes for a name the lexer does not know, which is
// what a key of a plugin is (0xF, seen in the game: eu4-engine-lab#77; the
// lexer's own token lookup answers 0xC, but that is not what reaches the member reader). The
// game's keywords start at 0xB and its data words are dynamic ids above them.
constexpr int kUnknownToken = 0xF;
constexpr int kOpenBraceToken = 3;  // the lexer's id of '{'
constexpr std::size_t kMaxMembers = 32;
constexpr std::size_t kMaxMemberName = 63;

// A block effect's members, kept for the effect's life. A member's name and
// value are one allocation: the name, a zero, the value, a zero.
struct Members {
    std::uint32_t count;
    AnvilScriptMember list[kMaxMembers];
};

// Our effect: the game's object, then what we keep.
struct Effect {
    std::uint8_t base[kEffectSize];
    std::uint32_t entry;
    std::uint32_t length;
    char value[kMaxValue + 1];
    Members* members;  // a block's (key = { ... }); nullptr for key = value
};

struct Layout {
    std::size_t lhs = 0, rhs = 0, children = 0, token = 0, assign_slot = 0;
    std::size_t scope_province = 0, scope_tag = 0, scope_override = 0, scope_override_valid = 0;
} g_layout;

Registry g_registry;
anvil::HookOf<sym::effect_read_member> g_read_member;
DayEndList g_day_end;
anvil::HookOf<sym::daily_tick> g_daily_tick;
std::size_t g_date_offset = 0;
std::atomic<std::uint64_t> g_days{0};
std::atomic<DWORD> g_day_thread{0};
std::atomic<bool> g_day_thread_logged{false};
const AnvilControlService* g_control = nullptr;
void* g_vtable[kSlots];
// A block effect's vtable: ours, with our member reader for the block's members.
void* g_block_vtable[kSlots];
bool g_blocks = false;  // the game's block reader is the one this plugin knows
using GetDescFn = void* (*)(void* effect, void* out, void* scope, void* prefix, int indent, bool flag);
GetDescFn g_base_get_desc = nullptr;

std::atomic<std::uint64_t> g_calls{0};
std::array<std::atomic<std::uint64_t>, kMaxEffects> g_parsed{};
// The reasons already logged per key (one line per key and reason).
enum Reason : std::uint32_t {
    kGameWord = 1,
    kBlock = 2,
    kLongValue = 4,
    kNoMemory = 8,
    kExecuteThrew = 16,
    kDescribeThrew = 32,
    kNestedBlock = 64,
    kMemberLimit = 128,
};
std::array<std::atomic<std::uint32_t>, kMaxEffects> g_logged{};

template <class T> T read_at(const void* base, std::size_t offset) {
    T value;
    std::memcpy(&value, static_cast<const std::uint8_t*>(base) + offset, sizeof value);
    return value;
}

void log_once(int index, Reason reason, const char* why) {
    if (g_logged[static_cast<std::size_t>(index)].fetch_or(reason) & reason) return;
    const Entry& e = g_registry.entry(index);
    anvil::Host{}.warn("{}: {}; the game reads it as its own (an unknown effect is skipped with a line in error.log)",
                       e.key, why);
}

// A member of a block that the effect does not get. One line per key and reason.
void log_member_once(int index, Reason reason, const char* why) noexcept {
    if (g_logged[static_cast<std::size_t>(index)].fetch_or(reason) & reason) return;
    try {
        anvil::Host{}.warn("{}: {}; the member is left out (logged once per key)", g_registry.entry(index).key, why);
    } catch (...) {
    }
}

// A plugin's callback that broke its contract and threw: the game's call goes
// on without it (from a noexcept slot it would end the process). One line per
// key and callback.
void log_threw(int index, Reason reason, const char* callback) noexcept {
    if (g_logged[static_cast<std::size_t>(index)].fetch_or(reason) & reason) return;
    try {
        anvil::Host{}.warn("{}: the plugin's {} threw a C++ exception; the game goes on without it (logged once)",
                           g_registry.entry(index).key, callback);
    } catch (...) {
    }
}

bool caller_of(const AnvilPlugin* plugin, AnvilControlPlugin& out) {
    out = AnvilControlPlugin{};
    out.size = sizeof(out);
    return g_control != nullptr && plugin != nullptr && g_control->plugin_of(plugin, &out) != 0;
}

// Whether each effect's and each Day end subscriber's owner is suspended
// (design §13), by the entry's index. The core suspends and resumes only when
// a session starts or ends, before any plugin hears of it, so the answers are
// asked there (and at each registration, and when the game is ready) instead
// of at every execution: anvil.control's plugin_of walks the plugin list
// under two locks.
std::array<std::atomic<bool>, kMaxEffects> g_effect_suspended{};
std::array<std::atomic<bool>, anvil_script::kMaxDayEnd> g_day_end_suspended{};

void refresh_suspended() noexcept {
    const auto ask = [](const AnvilPlugin* owner) {
        AnvilControlPlugin info;
        return caller_of(owner, info) && info.suspended != 0;
    };
    for (std::size_t i = 0; i < g_registry.size(); ++i) {
        g_effect_suspended[i].store(ask(g_registry.entry(static_cast<int>(i)).owner), std::memory_order_relaxed);
    }
    for (std::size_t i = 0; i < g_day_end.size(); ++i) {
        g_day_end_suspended[i].store(ask(g_day_end.entry(i).owner), std::memory_order_relaxed);
    }
}

bool effect_suspended(std::uint32_t entry) noexcept {
    return g_effect_suspended[entry].load(std::memory_order_relaxed);
}

// anvil-game's world window (its world_window.h), claimed when the game is
// ready, since anvil-game may load after this plugin. Null with an anvil-game
// that has none: anvil-game.world then stays closed in the callbacks, as it
// was until 1.28.
std::atomic<const AnvilGameWorldWindow*> g_window{nullptr};

// While one lives, anvil-game.world's simulation reads answer on this thread
// (ADR 0017): around a Day end's callbacks, an effect's execute and its
// description, which the game runs on its main thread where it reads and
// writes the world itself.
class WorldWindow {
public:
    WorldWindow() noexcept
        : window_(g_window.load(std::memory_order_acquire)), open_(window_ != nullptr && window_->enter() != 0) {}
    ~WorldWindow() {
        if (open_) window_->leave();
    }
    WorldWindow(const WorldWindow&) = delete;
    WorldWindow& operator=(const WorldWindow&) = delete;

private:
    const AnvilGameWorldWindow* window_;
    bool open_;
};

// The offset of the seed in the game's scope; 0 on a build without the
// scripted effects' symbols.
std::size_t g_scope_seed = 0;

std::uint32_t scope_seed(const void* scope) noexcept {
    return g_scope_seed != 0 ? read_at<std::uint32_t>(scope, g_scope_seed) : 0;
}

AnvilScriptCall call_of(Effect* e, void* scope) {
    AnvilScriptCall call{};
    call.size = sizeof(call);
    call.key = g_registry.entry(static_cast<int>(e->entry)).key;
    call.value = e->value;
    call.scope.size = sizeof(call.scope);
    // The scope's own fields, as the game's simple effects read them: the
    // effect's scope bits (ROOT, FROM, ...) are never set on ours.
    call.scope.province = read_at<int>(scope, g_layout.scope_province);
    if (call.scope.province < 0) call.scope.province = 0;
    const bool override_tag = read_at<std::uint8_t>(scope, g_layout.scope_override_valid) != 0;
    const auto* tag = static_cast<const std::uint8_t*>(scope) + (override_tag ? g_layout.scope_override : g_layout.scope_tag);
    if (tag[7] != 0) {  // the country tag's valid byte
        for (int i = 0; i < 3 && tag[i] >= 0x20 && tag[i] < 0x7F; ++i) call.scope.country[i] = static_cast<char>(tag[i]);
    }
    if (e->members != nullptr) {
        call.members = e->members->list;
        call.member_count = e->members->count;
    }
    return call;
}

// --- the five slots of our vtable ---------------------------------------------

void* deleting_dtor(void* self, unsigned flags) noexcept {
    auto* e = static_cast<Effect*>(self);
    if (Members* members = e->members) {
        for (std::uint32_t i = 0; i < members->count; ++i) ::operator delete(const_cast<char*>(members->list[i].name));
        ::operator delete(members);
        e->members = nullptr;
    }
    anvil::Host{}.call(sym::effect_dtor, self);
    if (flags & 1) ::operator delete(self);
    return self;
}

bool assign(void* self, const void* token) noexcept {
    auto* e = static_cast<Effect*>(self);
    const char* text = static_cast<const char*>(token) + kTokenText;
    const std::size_t n = strnlen(text, kMaxValue);
    std::memcpy(e->value, text, n);
    e->value[n] = 0;
    e->length = static_cast<std::uint32_t>(n);
    return true;
}

// Slot 4 of a block effect: the game's block reader gives it each
// `name = value` of the block, with the name and the value in the reader's
// tokens, as it gives the game's own containers theirs.
void block_member(void* self, void* reader, int) noexcept {
    auto* e = static_cast<Effect*>(self);
    const int index = static_cast<int>(e->entry);
    const char* name = static_cast<const char*>(reader) + g_layout.lhs + kTokenText;
    const auto* rhs = static_cast<const std::uint8_t*>(reader) + g_layout.rhs;
    const char* value = reinterpret_cast<const char*>(rhs + kTokenText);
    if (read_at<std::int32_t>(rhs, 0) == kOpenBraceToken) {
        // name = { ... }: the game's reader takes the tokens up to its closing brace.
        anvil::Host{}.call(sym::reader_skip_block, reader);
        log_member_once(index, kNestedBlock, "a member whose value is a block (name = { ... }) is not read");
        return;
    }
    Members* members = e->members;
    const std::size_t n = strnlen(name, kMaxMemberName + 1);
    const std::size_t v = strnlen(value, kMaxValue + 1);
    if (members == nullptr || n == 0 || n > kMaxMemberName || v > kMaxValue || members->count == kMaxMembers) {
        log_member_once(index, kMemberLimit,
                        "a block takes 32 members, each a name of 1 to 63 bytes and a value of at most 255 bytes");
        return;
    }
    char* text = static_cast<char*>(::operator new(n + v + 2, std::nothrow));
    if (text == nullptr) {
        log_member_once(index, kNoMemory, "out of memory");
        return;
    }
    std::memcpy(text, name, n);
    text[n] = 0;
    std::memcpy(text + n + 1, value, v);
    text[n + 1 + v] = 0;
    members->list[members->count] = AnvilScriptMember{text, text + n + 1};
    ++members->count;
}

void execute(void* self, void* scope, int) noexcept {
    auto* e = static_cast<Effect*>(self);
    const Entry& entry = g_registry.entry(static_cast<int>(e->entry));
    if (effect_suspended(e->entry)) return;  // as if the plugin were missing
    const AnvilScriptCall call = call_of(e, scope);
    const WorldWindow window;
    // The runs of scripted effects from inside take their seeds from the
    // scope the game gave this effect, which every client has the same.
    const InCallback inside(entry.owner, Callback::Execute, scope_seed(scope));
    try {
        entry.execute(entry.context, &call);
    } catch (...) {
        log_threw(static_cast<int>(e->entry), kExecuteThrew, "execute");
    }
}

struct MeiText {
    std::uint32_t size;
    int (*game_text_utf8)(void);
};

bool game_text_is_utf8() {
    static const anvil::Table<MeiText> mei = anvil::Host{}.service_table<MeiText>("mei.text", 1);
    return mei.has(&MeiText::game_text_utf8) && mei.call(&MeiText::game_text_utf8) != 0;
}

// ADR 0007's rule, as anvil-map applies it (docs/spec/map-modes-v1.md section 7):
// UTF-8 when Mei says the game keeps UTF-8, Windows-1252 with '?' otherwise,
// cut at the first byte that is not UTF-8; text is literal, so '$' stays and
// the game's colour sign U+00A7, which has no escape, becomes '?'. A describe
// line is one line: line breaks are dropped (the service adds the one the
// game's lines end with).
std::string game_text(const char* utf8) {
    std::string text = anvil_map::game_text(utf8, game_text_is_utf8());
    text.erase(std::remove(text.begin(), text.end(), '\n'), text.end());
    return text;
}

void* get_desc(void* self, void* out, void* scope, void* prefix, int indent, bool flag) noexcept {
    // The base frees the prefix the caller passed by value (MSVC: the callee
    // owns it) and writes an empty string, which holds no heap memory.
    g_base_get_desc(self, out, scope, prefix, indent, flag);
    auto* e = static_cast<Effect*>(self);
    const Entry& entry = g_registry.entry(static_cast<int>(e->entry));
    if (entry.describe == nullptr || effect_suspended(e->entry)) return out;
    const AnvilScriptCall call = call_of(e, scope);
    char line[kMaxLine + 1] = {};
    const WorldWindow window;
    const InCallback inside(entry.owner, Callback::Describe, 0);
    try {
        if (entry.describe(entry.context, &call, line, sizeof line) == 0) return out;
    } catch (...) {  // as no line: the tooltip keeps the base's empty one
        log_threw(static_cast<int>(e->entry), kDescribeThrew, "describe");
        return out;
    }
    line[kMaxLine] = 0;
    // The game's own lines end with a line break, and the parent adds the
    // indentation (eu4-engine-lab#77): without it the next line joins ours.
    // noexcept: out of memory here would be std::terminate. The tooltip then
    // keeps the base's empty line instead of the plugin's.
    try {
        const std::string text = game_text(line);
        if (!text.empty()) anvil::Host{}.call(sym::cstring_from_text, out, (text + "\n").c_str());
    } catch (...) {
    }
    return out;
}

// --- the hook ---------------------------------------------------------------------

void detour_read_member(void* self, void* reader, int token) noexcept {
    g_registry.close();
    g_calls.fetch_add(1, std::memory_order_relaxed);
    const char* key = static_cast<const char*>(reader) + g_layout.lhs + kTokenText;
    const int index = g_registry.find(key);
    if (index < 0) return g_read_member.next(self, reader, token);

    const auto* rhs = static_cast<const std::uint8_t*>(reader) + g_layout.rhs;
    const char* value = reinterpret_cast<const char*>(rhs + kTokenText);
    if (token != kUnknownToken) {
        log_once(index, kGameWord, "the key is a word of the game or of its data, so the plugin's effect is not used");
        return g_read_member.next(self, reader, token);
    }
    // A block: only for a key registered for one, and only when the value's
    // token is the lexer's opening brace. Any other "{" (a key registered
    // without the flag, a quoted "{") goes to the game, as in version 1.
    const bool brace = value[0] == '{' && value[1] == 0;
    const bool block = brace && g_registry.entry(index).block && read_at<std::int32_t>(rhs, 0) == kOpenBraceToken;
    if (brace && !block) {
        log_once(index, kBlock, "a block value (key = { ... }) on an effect that was not registered to take one");
        return g_read_member.next(self, reader, token);
    }
    if (strnlen(value, kMaxValue + 1) > kMaxValue) {
        log_once(index, kLongValue, "a value longer than 255 bytes");
        return g_read_member.next(self, reader, token);
    }
    void* memory = ::operator new(sizeof(Effect), std::nothrow);
    auto* members = block ? static_cast<Members*>(::operator new(sizeof(Members), std::nothrow)) : nullptr;
    if (memory == nullptr || (block && members == nullptr)) {
        ::operator delete(memory);
        ::operator delete(members);
        log_once(index, kNoMemory, "out of memory");
        return g_read_member.next(self, reader, token);
    }
    std::memset(memory, 0, sizeof(Effect));
    if (members != nullptr) std::memset(members, 0, sizeof(Members));
    anvil::Host host;
    host.call(sym::effect_ctor, memory);
    auto* e = static_cast<Effect*>(memory);
    void** vptr = block ? g_block_vtable : g_vtable;
    std::memcpy(e->base, &vptr, sizeof vptr);
    e->entry = static_cast<std::uint32_t>(index);
    e->members = members;
    void* child = e;
    host.call(sym::array_append, static_cast<void*>(static_cast<std::uint8_t*>(self) + g_layout.children), &child);
    if (block) {
        // As the game reads a container of its own: the object is in its
        // parent, then its block reader takes the members up to the closing
        // brace and gives each to block_member.
        std::memcpy(e->base + g_layout.token, &token, sizeof token);
        using ReadBlockFn = void (*)(void*, void*);
        reinterpret_cast<ReadBlockFn>(g_block_vtable[kSlotReadBlock])(e, reader);
    } else {
        using AssignFn = bool (*)(void*, const void*);
        reinterpret_cast<AssignFn>(g_vtable[g_layout.assign_slot])(e, rhs);
        std::memcpy(e->base + g_layout.token, &token, sizeof token);
    }
    g_parsed[static_cast<std::size_t>(index)].fetch_add(1, std::memory_order_relaxed);
}

// --- the Day end -----------------------------------------------------------------

std::array<std::atomic<bool>, anvil_script::kMaxDayEnd> g_day_end_threw{};

void log_day_end_threw(std::size_t index, const AnvilPlugin* owner) noexcept {
    if (g_day_end_threw[index].exchange(true)) return;
    try {
        AnvilControlPlugin info;
        const std::string who = caller_of(owner, info) && info.id != nullptr ? info.id : "a plugin";
        anvil::Host{}.warn("day end: a subscriber of {} threw a C++ exception; the other subscribers ran (logged once)",
                           who);
    } catch (...) {
    }
}

void detour_daily_tick(void* game_state) noexcept {
    // Closed before the game's day, so a subscription from inside it is refused too.
    g_day_end.close();
    g_daily_tick.next(game_state);
    g_days.fetch_add(1, std::memory_order_relaxed);
    const std::size_t n = g_day_end.size();
    if (n == 0) return;
    const DWORD thread = GetCurrentThreadId();
    DWORD first = 0;
    if (!g_day_thread.compare_exchange_strong(first, thread) && first != thread &&
        !g_day_thread_logged.exchange(true)) {
        anvil::Host{}.warn("day end on thread {}, the first was on thread {}; the game's day moved threads", thread,
                           first);
    }
    const std::int32_t hours = read_at<std::int32_t>(game_state, g_date_offset);
    const AnvilScriptDay day = decode_day(hours);
    const WorldWindow window;
    for (std::size_t i = 0; i < n; ++i) {
        const DayEndEntry& e = g_day_end.entry(i);
        if (g_day_end_suspended[i].load(std::memory_order_relaxed)) continue;
        // The runs of scripted effects from inside take their seeds from the
        // date and the subscriber's place, which every client has the same.
        const InCallback inside(e.owner, Callback::DayEnd, day_seed(hours) + static_cast<std::uint32_t>(i));
        // "Must not throw" (anvil_script.h); one that does is skipped for this
        // day, and the others still run.
        try {
            e.callback(e.context, &day);
        } catch (...) {
            log_day_end_threw(i, e.owner);
        }
    }
}

// The services' bodies: their C entries below let no exception leave.
AnvilResult subscribe_day_end(AnvilPlugin* self, AnvilScriptDayEnd callback, void* context);
AnvilResult register_effect(AnvilPlugin* self, const AnvilScriptEffect* effect, std::uint32_t allowed_flags);

AnvilResult svc_subscribe_day_end(AnvilPlugin* self, AnvilScriptDayEnd callback, void* context) {
    try {
        return subscribe_day_end(self, callback, context);
    } catch (const std::bad_alloc&) {
        return ANVIL_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return ANVIL_ERROR_INTERNAL;
    }
}

AnvilResult svc_register_effect(AnvilPlugin* self, const AnvilScriptEffect* effect) {
    try {
        return register_effect(self, effect, 0);
    } catch (const std::bad_alloc&) {
        return ANVIL_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return ANVIL_ERROR_INTERNAL;
    }
}

// Version 2: an effect may take a block, where the game's block reader is known.
AnvilResult svc_register_effect_v2(AnvilPlugin* self, const AnvilScriptEffect* effect) {
    try {
        return register_effect(self, effect, g_blocks ? ANVIL_SCRIPT_EFFECT_BLOCK : 0u);
    } catch (const std::bad_alloc&) {
        return ANVIL_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return ANVIL_ERROR_INTERNAL;
    }
}

AnvilResult subscribe_day_end(AnvilPlugin* self, AnvilScriptDayEnd callback, void* context) {
    AnvilControlPlugin info;
    const bool known = caller_of(self, info);
    std::string why;
    const AnvilResult r = g_day_end.add(known, known && info.affects_gameplay != 0, self, callback, context, why);
    const std::string owner = known && info.id != nullptr ? std::string(info.id) : std::string("an unknown plugin");
    if (r == ANVIL_OK) {
        refresh_suspended();
        anvil::Host{}.info("{} subscribed to the day end", owner);
    } else {
        anvil::Host{}.warn("{}: day end refused: {}", owner, why);
    }
    return r;
}

const AnvilScriptDayEndService kDayEndService{sizeof(AnvilScriptDayEndService), svc_subscribe_day_end};

// --- the service ------------------------------------------------------------------

AnvilResult register_effect(AnvilPlugin* self, const AnvilScriptEffect* effect, std::uint32_t allowed_flags) {
    AnvilControlPlugin info;
    Caller caller;
    if (caller_of(self, info)) {
        caller.known = true;
        caller.id = info.id != nullptr ? info.id : "";
        caller.affects_gameplay = info.affects_gameplay != 0;
        caller.early = info.early != 0;
    }
    std::string why;
    const AnvilResult r = g_registry.add(caller, self, effect, why, allowed_flags);
    const char* key = effect != nullptr && effect->key != nullptr ? effect->key : "(none)";
    const std::string owner = caller.known ? caller.id : std::string("an unknown plugin");
    if (r == ANVIL_OK) {
        refresh_suspended();
        anvil::Host{}.info("{} registered {}", owner, key);
    } else {
        anvil::Host{}.warn("{}: {} refused: {}", owner, key, why);
    }
    return r;
}

const AnvilScriptEffectsService kService{sizeof(AnvilScriptEffectsService), svc_register_effect};
const AnvilScriptEffectsService kServiceV2{sizeof(AnvilScriptEffectsService), svc_register_effect_v2};

// --- a mod's scripted effects (docs/adr/0018-scripted-effect-runs.md) -----------------
//
// A run builds what the game builds when a script names a scripted effect:
// the template by its name, the effect object with its arguments, its
// children read by the game's parser, and the validation the game runs on
// every effect it has read. Then it executes that object on a scope of its
// own, through the object's own execute slot, as the game executes any effect.
// Every step is the game's function; nothing of the world is written here.

constexpr std::size_t kMaxScope = 0x200;
constexpr std::size_t kMaxScriptedEffect = 0x400;
// The tag "---": no country (the valid byte, +7, is clear).
constexpr std::uint64_t kNoTag = 0x00000000002D2D2Dull;

struct ScriptedLayout {
    std::size_t effect_size = 0, arguments = 0, valid_slot = 0;
    std::size_t scope_size = 0, scope_seed = 0;
} g_scripted_layout;
std::uintptr_t g_image_base = 0, g_image_end = 0;
std::atomic<const AnvilGameWorldService*> g_world{nullptr};
std::mutex g_built_mutex;
BuiltTable g_built;
std::atomic<std::uint64_t> g_runs{0}, g_builds{0};
std::atomic<std::uint32_t> g_run_logged{0};  // bit r: a refusal with result r is in the log

// A string and a pair of strings as the game lays them out. The game's own
// constructor fills them (its heap), and the game's functions take them over
// or destroy them: nothing here frees one.
struct GameString {
    std::uint8_t bytes[32];
};
struct GamePair {
    GameString name, value;
};

bool in_image(const void* pointer) noexcept {
    const auto address = reinterpret_cast<std::uintptr_t>(pointer);
    return address >= g_image_base && address < g_image_end;
}

// An object's virtual function; nullptr when the object's vtable or the slot
// is not eu4.exe's.
void* slot_of(const void* object, std::size_t slot) noexcept {
    void* const* vtable = read_at<void* const*>(object, 0);
    if (!in_image(vtable) || !in_image(vtable + slot)) return nullptr;
    return in_image(vtable[slot]) ? vtable[slot] : nullptr;
}

void destroy_scripted(void* effect) noexcept {
    using DeletingDtorFn = void* (*)(void*, unsigned);
    // Flags 0: the game destroys the object and frees nothing; the memory is ours.
    if (void* dtor = slot_of(effect, kSlotDeletingDtor)) reinterpret_cast<DeletingDtorFn>(dtor)(effect, 0);
    ::operator delete(effect);
}

// The effect object for a request, built by the game; nullptr with `result`
// and `why` set.
void* build_scripted(const RunRequest& request, AnvilResult& result, std::string& why) {
    anvil::Host host;
    void* templates = host.call(sym::scripted_effect_templates);
    GameString name;
    host.call(sym::cstring_from_text, static_cast<void*>(&name), request.effect.c_str());
    // The game takes the name by value: it destroys it.
    void* scripted_template = host.call(sym::scripted_effect_find, templates, static_cast<void*>(&name));
    using ValidFn = bool (*)(void*);
    void* valid = scripted_template != nullptr ? slot_of(scripted_template, g_scripted_layout.valid_slot) : nullptr;
    if (valid == nullptr || !reinterpret_cast<ValidFn>(valid)(scripted_template)) {
        why = "the game has no scripted effect of that name";
        result = ANVIL_ERROR_NOT_FOUND;
        return nullptr;
    }
    void* effect = ::operator new(g_scripted_layout.effect_size, std::nothrow);
    if (effect == nullptr) {
        why = "out of memory";
        result = ANVIL_ERROR_OUT_OF_MEMORY;
        return nullptr;
    }
    std::memset(effect, 0, g_scripted_layout.effect_size);
    host.call(sym::scripted_effect_ctor, effect, scripted_template);
    void* arguments = static_cast<std::uint8_t*>(effect) + g_scripted_layout.arguments;
    for (const auto& argument : request.arguments) {
        // The append moves both strings into the array.
        GamePair pair;
        host.call(sym::cstring_from_text, static_cast<void*>(&pair.name), argument.first.c_str());
        host.call(sym::cstring_from_text, static_cast<void*>(&pair.value), argument.second.c_str());
        host.call(sym::argument_append, arguments, static_cast<void*>(&pair));
    }
    host.call(sym::scripted_effect_build, effect);
    host.call(sym::effect_validate, effect);
    if (slot_of(effect, kSlotExecute) == nullptr) {
        destroy_scripted(effect);
        why = "the scripted effect's object is not the one this plugin knows";
        result = ANVIL_ERROR_INTERNAL;
        return nullptr;
    }
    g_builds.fetch_add(1, std::memory_order_relaxed);
    return effect;
}

AnvilResult run_checked(const RunRequest& request, std::string& why) {
    anvil::Host host;
    std::uint64_t tag = kNoTag;
    if (request.province > 0) {
        const AnvilGameWorldService* world = g_world.load(std::memory_order_acquire);
        const std::int32_t limit = world != nullptr ? world->province_limit() : 0;
        if (limit <= 0) {
            why = "a run on a province needs anvil-game.world, which checks the ID";
            return ANVIL_ERROR_UNSUPPORTED;
        }
        if (request.province >= limit) {
            why = "no province with that ID";
            return ANVIL_ERROR_NOT_FOUND;
        }
    } else {
        void* const* countries = host.data(sym::countries);
        if (countries != nullptr && *countries != nullptr) {
            host.call(sym::country_tag_find, *countries, static_cast<void*>(&tag), static_cast<const char*>(request.country),
                      true);
        }
        if ((tag >> 56) == 0) {
            why = "no country with that tag";
            return ANVIL_ERROR_NOT_FOUND;
        }
    }

    void* effect = nullptr;
    {
        std::lock_guard lock(g_built_mutex);
        effect = g_built.acquire(request.key);
    }
    bool kept = effect != nullptr;
    if (effect == nullptr) {
        AnvilResult result = ANVIL_ERROR_INTERNAL;
        effect = build_scripted(request, result, why);
        if (effect == nullptr) return result;
        void* evicted = nullptr;
        try {
            std::lock_guard lock(g_built_mutex);
            kept = g_built.add(request.key, effect, evicted);
        } catch (...) {  // out of memory for the table: the effect runs once and goes
            kept = false;
        }
        if (evicted != nullptr) destroy_scripted(evicted);
    }
    {
        const InRun in;
        alignas(16) std::uint8_t scope[kMaxScope] = {};
        host.call(sym::scope_ctor, static_cast<void*>(scope), tag, request.province, static_cast<int>(request.seed));
        using ExecuteFn = void (*)(void*, void*, int);
        reinterpret_cast<ExecuteFn>(slot_of(effect, kSlotExecute))(effect, scope, 0);
        host.call(sym::scope_dtor, static_cast<void*>(scope));
    }
    g_runs.fetch_add(1, std::memory_order_relaxed);
    if (kept) {
        std::lock_guard lock(g_built_mutex);
        g_built.release(request.key);
    } else {
        destroy_scripted(effect);
    }
    return ANVIL_OK;
}

AnvilResult run_scripted(AnvilPlugin* self, const AnvilScriptRun* run) {
    AnvilControlPlugin info;
    const bool known = caller_of(self, info);
    RunRequest request;
    std::string why;
    AnvilResult r = check_run(known, known && info.affects_gameplay != 0, self, run, current_frame(), request, why);
    if (r == ANVIL_OK) r = run_checked(request, why);
    if (r != ANVIL_OK) {
        const std::uint32_t bit = 1u << (static_cast<std::uint32_t>(r) & 31u);
        if (!(g_run_logged.fetch_or(bit) & bit)) {
            const std::string owner = known && info.id != nullptr ? std::string(info.id) : std::string("an unknown plugin");
            const char* effect = run != nullptr && run->effect != nullptr && valid_effect_name(std::string_view(
                                     run->effect, strnlen(run->effect, kMaxName + 1)))
                                     ? run->effect
                                     : "(no name)";
            anvil::Host{}.warn("{}: run of the scripted effect {} refused: {} (logged once per reason)", owner, effect,
                               why);
        }
    }
    return r;
}

AnvilResult svc_run_scripted(AnvilPlugin* self, const AnvilScriptRun* run) {
    try {
        return run_scripted(self, run);
    } catch (const std::bad_alloc&) {
        return ANVIL_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return ANVIL_ERROR_INTERNAL;
    }
}

const AnvilScriptScriptedEffectsService kScriptedService{sizeof(AnvilScriptScriptedEffectsService), svc_run_scripted};

// --- game triggers on a scope (docs/adr/0020-game-triggers.md) ----------------------
//
// compile does what the game does when it reads an event's trigger: the root
// trigger's constructor, then the game's block reader on the root's readable
// part, with a reader over a text lexer over a file in memory (the text in
// place of a file on disk), and the validation the game runs on a root
// trigger it has read. evaluate makes a scope as the game's highlight of a
// decision's provinces does and calls the root's evaluation, the AND block's.
// Every step is the game's function; nothing of the world is written here.

constexpr std::size_t kTriggerRootBytes = 0x100;  // the root trigger, 0x78 bytes
constexpr std::size_t kMemoryFileBytes = 0x100;   // the file in memory, 0x58
constexpr std::size_t kLexerBytes = 0x400;        // the text lexer, 0x220
constexpr std::size_t kReaderBytes = 0x1000;      // the reader, 0x6A8
constexpr std::size_t kRootSlotEvaluate = 6;      // bool (scope&)
constexpr std::size_t kRootSlotValidate = 13;     // bool ()
constexpr std::size_t kPersistentSlotRead = 3;    // the block reader: void (reader&)
constexpr std::uint32_t kMaxFaultLines = 20;

struct TriggerLayout {
    std::size_t persistent = 0;    // the root trigger's readable part
    std::size_t reader_fault = 0;  // the reader's fault flag
    std::size_t scope_size = 0;
    std::size_t sub_province = 0, sub_tag = 0;  // a sub-scope's province and country
} g_trigger_layout;
TriggerTable g_triggers;
std::atomic<const AnvilGameService*> g_game_service{nullptr};
// The root trigger's objects, as one made at the game's ready shows them:
// unknown until then, and false for good on a build whose objects differ.
std::atomic<int> g_triggers_known{-1};
std::atomic<std::uint64_t> g_evaluations{0};
std::atomic<std::uint32_t> g_compile_logged{0}, g_evaluate_logged{0};  // bit r: a refusal with result r logged
std::atomic<std::uint32_t> g_fault_lines{0};

void* zeroed(std::size_t size) noexcept {
    void* memory = ::operator new(size, std::nothrow);
    if (memory != nullptr) std::memset(memory, 0, size);
    return memory;
}

// One of the game's objects in our memory: its deleting destructor with flags
// 0 (destroy, free nothing), then our memory.
void destroy_object(void* object) noexcept {
    if (object == nullptr) return;
    using DeletingDtorFn = void* (*)(void*, unsigned);
    if (void* dtor = slot_of(object, kSlotDeletingDtor)) reinterpret_cast<DeletingDtorFn>(dtor)(object, 0);
    ::operator delete(object);
}

void* persistent_of(void* root) noexcept {
    return static_cast<std::uint8_t*>(root) + g_trigger_layout.persistent;
}

// The root trigger's vtable and its readable part's must be the ones whose
// slots this plugin calls.
bool known_root(void* root) {
    anvil::Host host;
    return slot_of(root, kSlotDeletingDtor) != nullptr &&
           slot_of(root, kRootSlotEvaluate) == host.address(sym::and_trigger_evaluate) &&
           slot_of(root, kRootSlotValidate) == host.address(sym::trigger_root_validate) &&
           slot_of(persistent_of(root), kPersistentSlotRead) == host.address(sym::effect_read_block);
}

// At the game's ready: one root trigger made and destroyed, to see its slots.
void probe_triggers() {
    void* root = zeroed(kTriggerRootBytes);
    if (root == nullptr) return;  // out of memory: the next ready tries again
    anvil::Host host;
    host.call(sym::trigger_root_ctor, root);
    const bool known = known_root(root);
    destroy_object(root);
    if (g_triggers_known.exchange(known ? 1 : 0) != 0 && !known) {
        host.warn("the root trigger's vtable is not the one this plugin knows: anvil-script.triggers answers "
                  "ANVIL_ERROR_UNSUPPORTED");
    }
}

const AnvilGameService* game_service() {
    const AnvilGameService* game = g_game_service.load(std::memory_order_acquire);
    if (game != nullptr) return game;
    game = anvil::Host{}.service<AnvilGameService>(ANVIL_GAME_SERVICE, ANVIL_GAME_SERVICE_VERSION);
    if (game == nullptr || game->size < offsetof(AnvilGameService, main_thread_id) + sizeof(game->main_thread_id)) {
        return nullptr;
    }
    g_game_service.store(game, std::memory_order_release);
    return game;
}

void find_world(const anvil::Host& host);

const AnvilGameWorldService* world_service() {
    const AnvilGameWorldService* world = g_world.load(std::memory_order_acquire);
    if (world == nullptr) {
        find_world(anvil::Host{});
        world = g_world.load(std::memory_order_acquire);
    }
    return world;
}

bool on_main_thread(const AnvilGameService* game) {
    const std::uint32_t main = game->main_thread_id();
    return main != 0 && main == GetCurrentThreadId();
}

// The country's tag as the game keeps it; false when the game has none.
bool find_country(const char* text, std::uint64_t& tag) {
    anvil::Host host;
    tag = kNoTag;
    void* const* countries = host.data(sym::countries);
    if (countries != nullptr && *countries != nullptr) {
        host.call(sym::country_tag_find, *countries, static_cast<void*>(&tag), text, true);
    }
    return (tag >> 56) != 0;
}

// The game's reader on the text, into a new root trigger; nullptr with
// `result` and `why` set.
void* parse_trigger(const std::string& text, const std::string& source, AnvilResult& result, std::string& why) {
    anvil::Host host;
    void* root = zeroed(kTriggerRootBytes);
    void* file = zeroed(kMemoryFileBytes);
    void* lexer = zeroed(kLexerBytes);
    void* reader = zeroed(kReaderBytes);
    if (root == nullptr || file == nullptr || lexer == nullptr || reader == nullptr) {
        for (void* memory : {root, file, lexer, reader}) ::operator delete(memory);
        why = "out of memory";
        result = ANVIL_ERROR_OUT_OF_MEMORY;
        return nullptr;
    }
    // Type 1 (text), mode 0 (read), and none of the three owns what it is
    // given: each is destroyed here. The text goes in with a line break after
    // it: in the game, `owned_by = ROOT` with nothing after ROOT compared the
    // owner with no country (true on unowned provinces only), while the same
    // text with a space after it compared it with ROOT.
    const std::string bytes = text + '\n';
    host.call(sym::memory_file_ctor, file, static_cast<const void*>(bytes.data()), static_cast<int>(bytes.size()), 1, 0,
              false);
    host.call(sym::text_lexer_ctor, lexer, file, false);
    GameString name;
    host.call(sym::cstring_from_text, static_cast<void*>(&name), source.c_str());
    host.call(sym::reader_ctor, reader, lexer, static_cast<const void*>(&name), false);
    host.call(sym::string_free, static_cast<void*>(&name));
    host.call(sym::trigger_root_ctor, root);

    bool fault = true, valid = false;
    if (known_root(root)) {
        host.call(sym::effect_read_block, persistent_of(root), reader);
        fault = read_at<std::uint8_t>(reader, g_trigger_layout.reader_fault) != 0;
        valid = !fault && host.call(sym::trigger_root_validate, root);
    }
    host.call(sym::reader_dtor, reader);
    ::operator delete(reader);
    destroy_object(lexer);
    destroy_object(file);
    if (fault || !valid) {
        destroy_object(root);
        why = fault ? "the game's reader reported a fault in the text; its lines are in error.log"
                    : "the game refused the trigger it read";
        result = ANVIL_ERROR_INVALID_ARGUMENT;
        return nullptr;
    }
    return root;
}

AnvilResult compile_trigger(AnvilPlugin* self, const char* text, const char* source, AnvilScriptTrigger** out,
                            std::string& why) {
    AnvilControlPlugin info;
    if (text == nullptr || out == nullptr || !caller_of(self, info)) {
        why = "NULL arguments, or a caller the core does not know";
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    *out = nullptr;
    const AnvilGameService* game = game_service();
    if (game == nullptr || g_triggers_known.load() == 0) {
        why = game == nullptr ? "anvil-game.game is not there" : "the game's trigger objects are not the ones this plugin knows";
        return ANVIL_ERROR_UNSUPPORTED;
    }
    if (game->ready() == 0 || !on_main_thread(game) || g_triggers_known.load() != 1) {
        why = "not on the main thread of a game that is ready";
        return ANVIL_ERROR_WRONG_PHASE;
    }
    const std::string_view body(text, strnlen(text, kMaxTriggerText + 1));
    if (!valid_trigger_text(body, why)) return ANVIL_ERROR_INVALID_ARGUMENT;
    const std::string name = source != nullptr ? std::string(source, strnlen(source, kMaxTriggerSource + 1))
                                               : std::string(info.id != nullptr ? info.id : "anvil-script");
    if (!valid_trigger_source(name)) {
        why = "a source that is not 1-255 bytes of printable ASCII";
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    if (!g_triggers.room_for(self)) {
        why = "the plugin holds 1024 compiled triggers";
        return ANVIL_ERROR_LIMIT;
    }
    AnvilResult result = ANVIL_ERROR_INTERNAL;
    void* root = parse_trigger(std::string(body), name, result, why);
    if (root == nullptr) {
        if (result == ANVIL_ERROR_INVALID_ARGUMENT && g_fault_lines.fetch_add(1) < kMaxFaultLines) {
            anvil::Host{}.warn("{}: trigger {} refused: {} (at most {} such lines)", info.id != nullptr ? info.id : "?",
                               name, why, kMaxFaultLines);
            why.clear();  // logged here, not once per reason
        }
        return result;
    }
    if (!g_triggers.add(self, root)) {
        destroy_object(root);
        why = "the plugin holds 1024 compiled triggers";
        return ANVIL_ERROR_LIMIT;
    }
    *out = static_cast<AnvilScriptTrigger*>(root);
    return ANVIL_OK;
}

AnvilResult evaluate_trigger(AnvilPlugin* self, const AnvilScriptTrigger* trigger, const AnvilScriptTriggerScope* scope,
                             std::uint32_t* out, std::string& why) {
    AnvilControlPlugin info;
    if (trigger == nullptr || scope == nullptr || out == nullptr ||
        scope->size < offsetof(AnvilScriptTriggerScope, root) + sizeof(scope->root) || !caller_of(self, info)) {
        why = "NULL arguments, a scope's size that does not cover root, or a caller the core does not know";
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    void* root = g_triggers.acquire(self, trigger);
    if (root == nullptr) {
        why = "a trigger that is not the caller's";
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    struct Finish {
        void* root;
        ~Finish() { destroy_object(g_triggers.finish(root)); }
    } finish{root};

    const AnvilGameWorldService* world = world_service();
    const AnvilGameService* game = game_service();
    if (world == nullptr || game == nullptr) {
        why = "anvil-game.world is not there";
        return ANVIL_ERROR_UNSUPPORTED;
    }
    const std::int32_t limit = world->province_limit();
    if (limit <= 0 || !on_main_thread(game)) {
        why = "where anvil-game.world does not answer";
        return ANVIL_ERROR_WRONG_PHASE;
    }
    TriggerScope checked;
    if (const AnvilResult r = check_trigger_scope(*scope, checked, why); r != ANVIL_OK) return r;
    std::uint64_t country = kNoTag, root_tag = kNoTag;
    if (checked.province >= limit) {
        why = "no province with that ID";
        return ANVIL_ERROR_NOT_FOUND;
    }
    if ((checked.country[0] != 0 && !find_country(checked.country, country)) ||
        (checked.root[0] != 0 && !find_country(checked.root, root_tag))) {
        why = "no country with that tag";
        return ANVIL_ERROR_NOT_FOUND;
    }

    anvil::Host host;
    alignas(16) std::uint8_t outer[kMaxScope] = {};
    bool answer = false;
    if (checked.root[0] == 0) {
        // The scope is its own ROOT.
        host.call(sym::scope_ctor, static_cast<void*>(outer), country, checked.province, 0);
        answer = host.call(sym::and_trigger_evaluate, root, static_cast<void*>(outer));
    } else {
        // ROOT's scope, then the game's sub-scope of it with the province (and
        // the tag ---) or the country, as the game's highlight makes it.
        alignas(16) std::uint8_t inner[kMaxScope] = {};
        host.call(sym::scope_ctor, static_cast<void*>(outer), root_tag, 0, 0);
        host.call(sym::subscope_ctor, static_cast<void*>(inner), 0, static_cast<void*>(outer));
        std::memcpy(inner + g_trigger_layout.sub_province, &checked.province, sizeof checked.province);
        std::memcpy(inner + g_trigger_layout.sub_tag, &country, sizeof country);
        answer = host.call(sym::and_trigger_evaluate, root, static_cast<void*>(inner));
        host.call(sym::scope_dtor, static_cast<void*>(inner));
    }
    host.call(sym::scope_dtor, static_cast<void*>(outer));
    g_evaluations.fetch_add(1, std::memory_order_relaxed);
    *out = answer ? 1u : 0u;
    return ANVIL_OK;
}

void log_trigger_refusal(std::atomic<std::uint32_t>& logged, AnvilPlugin* self, const char* what, AnvilResult r,
                         const std::string& why) {
    if (r == ANVIL_OK || why.empty()) return;
    const std::uint32_t bit = 1u << (static_cast<std::uint32_t>(r) & 31u);
    if (logged.fetch_or(bit) & bit) return;
    AnvilControlPlugin info;
    const std::string owner = caller_of(self, info) && info.id != nullptr ? std::string(info.id) : "an unknown plugin";
    anvil::Host{}.warn("{}: {} refused: {} (logged once per reason)", owner, what, why);
}

AnvilResult svc_compile_trigger(AnvilPlugin* self, const char* text, const char* source, AnvilScriptTrigger** out) {
    try {
        std::string why;
        const AnvilResult r = compile_trigger(self, text, source, out, why);
        log_trigger_refusal(g_compile_logged, self, "a trigger's compile", r, why);
        return r;
    } catch (const std::bad_alloc&) {
        return ANVIL_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return ANVIL_ERROR_INTERNAL;
    }
}

AnvilResult svc_evaluate_trigger(AnvilPlugin* self, const AnvilScriptTrigger* trigger,
                                 const AnvilScriptTriggerScope* scope, std::uint32_t* out) {
    try {
        std::string why;
        const AnvilResult r = evaluate_trigger(self, trigger, scope, out, why);
        log_trigger_refusal(g_evaluate_logged, self, "a trigger's evaluation", r, why);
        return r;
    } catch (const std::bad_alloc&) {
        return ANVIL_ERROR_OUT_OF_MEMORY;
    } catch (...) {
        return ANVIL_ERROR_INTERNAL;
    }
}

void svc_release_trigger(AnvilPlugin* self, AnvilScriptTrigger* trigger) {
    if (trigger != nullptr) destroy_object(g_triggers.release(self, trigger));
}

const AnvilScriptTriggersService kTriggersService{sizeof(AnvilScriptTriggersService), svc_compile_trigger,
                                                  svc_evaluate_trigger, svc_release_trigger};

// A session ended: how much the triggers were asked in it.
void report_triggers(const void* payload) {
    AnvilGameSession s{};
    if (payload != nullptr) std::memcpy(&s, payload, std::min<std::size_t>(sizeof s, *static_cast<const std::uint32_t*>(payload)));
    if (s.change != ANVIL_GAME_SESSION_ENDED) return;
    const std::uint64_t evaluations = g_evaluations.exchange(0);
    if (evaluations == 0) return;
    anvil::Host{}.info("triggers in session {}: {} evaluation(s); {} compiled trigger(s) held", s.number, evaluations,
                       g_triggers.size());
}

// --- has_dlc for plugin names ------------------------------------------------------

constexpr std::size_t kTriggerSlots = 16;    // the has_dlc trigger's vtable, a trigger's 16 virtual slots
constexpr std::size_t kSlotEvaluate = 6;     // the evaluate: bool (scope&)
constexpr std::size_t kSlotAssign = 7;       // the assign: bool (const token&)

GateTable g_gates;
anvil::HookOf<sym::has_dlc_assign> g_has_dlc_assign;
anvil::HookOf<sym::set_session> g_set_session;
void* g_gate_vtable[kTriggerSlots];
std::size_t g_gate_index_offset = 0;  // the padding after the DLC bits: our index
std::atomic<bool> g_gate_full_logged{false};

bool gate_evaluate(void* self, void*) noexcept {
    return g_gates.answer(read_at<std::int32_t>(self, g_gate_index_offset));
}

bool detour_has_dlc_assign(void* self, const void* token) noexcept {
    const char* text = static_cast<const char*>(token) + kTokenText;
    const std::string_view id = gate_id(std::string_view(text, strnlen(text, kMaxGateId + kDlcPrefix.size() + 1)));
    if (id.empty()) return g_has_dlc_assign.next(self, token);
    int index = -1;
    try {
        index = g_gates.intern(id);
    } catch (...) {
        return g_has_dlc_assign.next(self, token);  // out of memory: the game's own answer (false)
    }
    if (index < 0) {
        if (!g_gate_full_logged.exchange(true)) {
            anvil::Host{}.warn("has_dlc: more than {} plugin names; {} is left to the game, which answers false",
                               kMaxGates, text);
        }
        return g_has_dlc_assign.next(self, token);
    }
    // The game's constructor cleared the DLC bits, so its own tooltip, which
    // the copy keeps, names no DLC. The index goes into the padding behind them.
    std::memcpy(static_cast<std::uint8_t*>(self) + g_gate_index_offset, &index, sizeof index);
    void** vptr = g_gate_vtable;
    std::memcpy(self, &vptr, sizeof vptr);
    return true;
}

// The game puts a session into its root as a save or a new game loads (also
// from the game menu, where the same object comes back): from here until the
// session event, has_dlc answers false (G5, #545). Before, a load and its
// first frame read the previous session's answers.
void detour_set_session(void* root, void* session) noexcept {
    g_gates.close();
    g_set_session.next(root, session);
}

// A session started or ended: has_dlc's answers for it. Anvil suspends plugins
// before any plugin hears of the session, so the entries say who acts now.
void on_gate_session(const void* payload) {
    AnvilGameSession s{};
    if (payload != nullptr) std::memcpy(&s, payload, std::min<std::size_t>(sizeof s, *static_cast<const std::uint32_t*>(payload)));
    const bool allowed = s.change == ANVIL_GAME_SESSION_STARTED && s.multiplayer == 0;
    const bool was_closed = g_gates.closed();
    const std::uint64_t closed_answers = g_gates.closed_answers();
    std::vector<std::string> active;
    AnvilControlStatus status{};
    status.size = sizeof status;
    if (g_control != nullptr) g_control->status(&status);
    for (std::uint32_t i = 0; allowed && g_control != nullptr && i < status.plugins; ++i) {
        AnvilControlPlugin p{};
        p.size = sizeof p;
        if (g_control->plugin(i, &p) == 0 || p.id == nullptr || p.state == nullptr) continue;
        if (std::strcmp(p.state, "loaded") == 0 && p.suspended == 0) active.emplace_back(p.id);
    }
    g_gates.update(allowed, active);
    if (g_gates.size() == 0) return;
    if (was_closed) anvil::Host{}.info("has_dlc while the session loaded: {} answer(s), all no", closed_answers);
    std::string answers;
    for (std::size_t i = 0; i < g_gates.size(); ++i) {
        if (!answers.empty()) answers += ", ";
        answers += g_gates.id(static_cast<int>(i)) + (g_gates.answer(static_cast<int>(i)) ? " yes" : " no");
    }
    anvil::Host{}.info("has_dlc for this {}: {}", allowed ? "session" : (s.change == ANVIL_GAME_SESSION_STARTED ? "multiplayer session" : "menu"), answers);
}

bool g_effects = false, g_day_end_hooked = false, g_gate = false, g_scripted = false, g_triggers_on = false;

void on_session(const void* payload) {
    refresh_suspended();
    if (g_gate) on_gate_session(payload);
    if (g_triggers_on) report_triggers(payload);
}

std::string day_end_subscribers() {
    if (!g_day_end_hooked) return "day end: not on this build";
    std::string ids;
    for (std::size_t i = 0; i < g_day_end.size(); ++i) {
        AnvilControlPlugin info;
        if (!ids.empty()) ids += ", ";
        ids += caller_of(g_day_end.entry(i).owner, info) && info.id != nullptr ? info.id : "?";
    }
    return ids.empty() ? "day end: no subscriber" : "day end: " + ids;
}

std::string gate_names() {
    if (!g_gate) return "has_dlc for plugins: not on this build";
    if (g_gates.size() == 0) return "has_dlc for plugins: no name parsed";
    std::string names;
    for (std::size_t i = 0; i < g_gates.size(); ++i) {
        if (!names.empty()) names += ", ";
        names += g_gates.id(static_cast<int>(i)) + " " + std::to_string(g_gates.parsed(static_cast<int>(i)));
    }
    return "has_dlc for plugins: " + names;
}

void claim_window(const anvil::Host& host) {
    const auto* service = host.service<AnvilGameWorldWindowService>(ANVIL_GAME_WORLD_WINDOW_SERVICE,
                                                                    ANVIL_GAME_WORLD_WINDOW_SERVICE_VERSION);
    const AnvilGameWorldWindow* window = nullptr;
    if (service == nullptr || service->size < offsetof(AnvilGameWorldWindowService, claim) + sizeof(service->claim) ||
        service->claim(host.self(), &window) != ANVIL_OK || window == nullptr ||
        window->size < offsetof(AnvilGameWorldWindow, leave) + sizeof(window->leave)) {
        host.info("anvil-game has no world window: anvil-game.world stays closed at a Day end and in an effect");
        return;
    }
    g_window.store(window, std::memory_order_release);
    host.info("anvil-game.world answers at a Day end and in an effect's execute and description");
}

// A run on a province asks anvil-game.world whether the ID is a province's.
void find_world(const anvil::Host& host) {
    const auto* world = host.service<AnvilGameWorldService>(ANVIL_GAME_WORLD_SERVICE, ANVIL_GAME_WORLD_SERVICE_VERSION);
    if (world != nullptr &&
        world->size >= offsetof(AnvilGameWorldService, province_limit) + sizeof(world->province_limit)) {
        g_world.store(world, std::memory_order_release);
    }
}

void report_ready() {
    anvil::Host host;
    // Every plugin has loaded by now: one that registered before the core
    // knew whether it is suspended has its answer from here on.
    refresh_suspended();
    claim_window(host);
    if (g_scripted || g_triggers_on) find_world(host);
    if (g_triggers_on) probe_triggers();
    const std::size_t n = g_registry.size();
    const std::string day_end = day_end_subscribers() + "; " + gate_names();
    if (!g_effects) {
        host.info("game ready: no effects on this build; {}", day_end);
        return;
    }
    if (n == 0) {
        host.info("game ready: no registered effect; effect_read_member ran {} times; {}", g_calls.load(), day_end);
        return;
    }
    std::string counts;
    for (std::size_t i = 0; i < n; ++i) {
        if (!counts.empty()) counts += ", ";
        counts += std::string(g_registry.entry(static_cast<int>(i)).key) + " " + std::to_string(g_parsed[i].load());
    }
    host.info("game ready: parsed {} (effect_read_member ran {} times); {}", counts, g_calls.load(), day_end);
}

bool all(std::initializer_list<bool> values) {
    return std::all_of(values.begin(), values.end(), [](bool v) { return v; });
}

struct AnvilScript : anvil::Plugin {
    void load(anvil::Host& host) override {
        g_control = host.service<AnvilControlService>(ANVIL_CONTROL_SERVICE, ANVIL_CONTROL_VERSION);
        if (g_control == nullptr ||
            g_control->size < offsetof(AnvilControlService, plugin_of) + sizeof(g_control->plugin_of)) {
            throw anvil::Error(ANVIL_ERROR_UNSUPPORTED, "anvil.control has no plugin_of; this Anvil is older than the plugin");
        }
        // Each service needs only its own symbols (spec day-end-v1 section 7):
        // a build without one set, or with a vtable this plugin does not know,
        // still gets the others.
        g_effects = all({host.present(sym::effect_read_member), host.present(sym::effect_lhs_site),
                         host.present(sym::effect_assign_site), host.present(sym::effect_set_token),
                         host.present(sym::effect_ctor), host.present(sym::effect_vtable_site),
                         host.present(sym::effect_dtor), host.present(sym::array_append),
                         host.present(sym::scope_province_site), host.present(sym::scope_country_site),
                         host.present(sym::cstring_from_text), host.present(sym::effect_deleting_dtor),
                         host.present(sym::effect_describe_base), host.present(sym::effect_execute)});
        g_image_base = host.game().image_base;
        g_image_end = g_image_base + host.game().image_size;
        g_day_end_hooked = host.present(sym::daily_tick) && host.present(sym::daily_tick_date_site);
        g_gate = host.present(sym::has_dlc_assign) && host.present(sym::has_dlc_make) &&
                 host.present(sym::has_dlc_evaluate);
        if (!g_effects && !g_day_end_hooked && !g_gate) {
            throw anvil::Error(ANVIL_ERROR_NOT_DECLARED,
                               "neither the effects', the day end's nor has_dlc's symbols are on this build");
        }
        if (g_gate) g_gate = load_gate(host);
        else host.warn("has_dlc's symbols are absent on this build: no plugin names in has_dlc");
        if (g_effects) g_effects = load_effects(host);
        else host.warn("the effects' symbols are absent on this build: no anvil-script.effects");
        if (g_day_end_hooked) {
            g_date_offset = host.value(sym::daily_tick_date_site, "date");
            host.hook(g_daily_tick, sym::daily_tick, &detour_daily_tick);
            host.register_service(ANVIL_SCRIPT_DAY_END_SERVICE, ANVIL_SCRIPT_DAY_END_SERVICE_VERSION, kDayEndService);
        } else {
            host.warn("the day end's symbols are absent on this build: no anvil-script.day_end");
        }
        // A run needs a callback to be inside: without the effects and the Day end
        // there is no caller.
        g_scripted = (g_effects || g_day_end_hooked) &&
                     all({host.present(sym::scripted_effect_templates), host.present(sym::scripted_effect_find),
                          host.present(sym::scripted_effect_make_site), host.present(sym::scripted_effect_ctor),
                          host.present(sym::argument_append), host.present(sym::scripted_effect_build),
                          host.present(sym::effect_validate), host.present(sym::scope_ctor),
                          host.present(sym::scope_dtor), host.present(sym::country_tag_find),
                          host.present(sym::country_database_site), host.present(sym::cstring_from_text)});
        if (g_scripted) g_scripted = load_scripted(host);
        else host.warn("the scripted effects' symbols are absent on this build: no anvil-script.scripted_effects");
        // A question needs no callback: any plugin asks after a frame.
        g_triggers_on = all({host.present(sym::trigger_root_ctor), host.present(sym::trigger_root_validate),
                             host.present(sym::and_trigger_evaluate), host.present(sym::memory_file_ctor),
                             host.present(sym::text_lexer_ctor), host.present(sym::reader_ctor),
                             host.present(sym::reader_dtor), host.present(sym::reader_fault_site),
                             host.present(sym::subscope_ctor), host.present(sym::string_free),
                             host.present(sym::effect_read_block), host.present(sym::scope_ctor),
                             host.present(sym::scope_dtor), host.present(sym::country_tag_find),
                             host.present(sym::country_database_site), host.present(sym::cstring_from_text)});
        if (g_triggers_on) g_triggers_on = load_triggers(host);
        else host.warn("the triggers' symbols are absent on this build: no anvil-script.triggers");
        if (!g_effects && !g_day_end_hooked && !g_gate) {
            throw anvil::Error(ANVIL_ERROR_BYTES_MISMATCH,
                               "the effect's and the has_dlc trigger's vtables are not the ones this plugin knows, and "
                               "the day end's symbols are absent on this build");
        }
        host.subscribe(ANVIL_GAME_EVENT_SESSION, [](std::string_view, const void* payload) { on_session(payload); });
        // A multiplayer lobby suspends outside a session (anvil#466), where an
        // anvil-game publishes it; the core hears this one first too.
        host.subscribe("anvil-game.lobby", [](std::string_view, const void*) { refresh_suspended(); });
        host.subscribe("anvil-game.ready", [] { report_ready(); });
    }

    // The trigger's layout and the game's vtable must be the ones this plugin
    // knows; anything else leaves has_dlc to the game.
    static bool load_gate(anvil::Host& host) {
        const std::size_t size = host.value(sym::has_dlc_make, "trigger_size");
        const std::size_t bits = host.value(sym::has_dlc_make, "dlc_bits");
        void* const* game = host.data(sym::dlc_vtable);
        const std::uintptr_t base = host.game().image_base;
        const std::uintptr_t end = base + host.game().image_size;
        bool inside = game != nullptr;
        for (std::size_t i = 0; inside && i < kTriggerSlots; ++i) {
            const auto slot = reinterpret_cast<std::uintptr_t>(game[i]);
            inside = slot >= base && slot < end;
        }
        // The slot replaced and the one hooked must be the functions this
        // plugin knows: the vtable's 16 slots are copied as they are, and its
        // length is not in the game's data (no RTTI), so the slots stand for it.
        if (!inside || game[kSlotAssign] != host.address(sym::has_dlc_assign) ||
            game[kSlotEvaluate] != host.address(sym::has_dlc_evaluate) || bits + 8 > size) {
            host.warn("the has_dlc trigger's vtable is not the one this plugin knows: no plugin names in has_dlc");
            return false;
        }
        g_gate_index_offset = bits + 4;
        std::memcpy(g_gate_vtable, game, sizeof g_gate_vtable);
        g_gate_vtable[kSlotEvaluate] = reinterpret_cast<void*>(&gate_evaluate);
        host.hook(g_has_dlc_assign, sym::has_dlc_assign, &detour_has_dlc_assign);
        if (host.present(sym::set_session)) host.hook(g_set_session, sym::set_session, &detour_set_session);
        else host.warn("set_session is absent on this build: has_dlc keeps the previous session's answers while a save loads");
        return true;
    }

    // The sizes and offsets a run uses, from the bytes the symbols verified;
    // one this plugin has no room for leaves the service out.
    static bool load_scripted(anvil::Host& host) {
        g_scripted_layout.effect_size = host.value(sym::scripted_effect_make_site, "size");
        g_scripted_layout.valid_slot = host.value(sym::scripted_effect_make_site, "valid") / sizeof(void*);
        g_scripted_layout.arguments = host.value(sym::scripted_effect_ctor, "arguments");
        g_scripted_layout.scope_size = host.value(sym::scope_dtor, "size");
        g_scripted_layout.scope_seed = host.value(sym::scope_ctor, "seed");
        if (g_scripted_layout.effect_size > kMaxScriptedEffect ||
            g_scripted_layout.arguments + 3 * sizeof(void*) > g_scripted_layout.effect_size ||
            g_scripted_layout.scope_size > kMaxScope ||
            g_scripted_layout.scope_seed + sizeof(std::uint32_t) > g_scripted_layout.scope_size) {
            host.warn("the scripted effect's or the scope's layout is not the one this plugin knows: no "
                      "anvil-script.scripted_effects");
            return false;
        }
        g_scope_seed = g_scripted_layout.scope_seed;
        host.register_service(ANVIL_SCRIPT_SCRIPTED_EFFECTS_SERVICE, ANVIL_SCRIPT_SCRIPTED_EFFECTS_SERVICE_VERSION,
                              kScriptedService);
        return true;
    }

    // The offsets compile and evaluate use, from the bytes the symbols
    // verified; one this plugin has no room for, or two symbols that disagree,
    // leave the service out.
    static bool load_triggers(anvil::Host& host) {
        g_trigger_layout.persistent = host.value(sym::trigger_root_ctor, "persistent");
        const std::size_t last = host.value(sym::trigger_root_ctor, "last");
        g_trigger_layout.reader_fault = host.value(sym::reader_ctor, "fault");
        const std::size_t own_lexer = host.value(sym::reader_ctor, "own_lexer");
        g_trigger_layout.scope_size = host.value(sym::scope_dtor, "size");
        g_trigger_layout.sub_province = host.value(sym::subscope_ctor, "province");
        g_trigger_layout.sub_tag = host.value(sym::subscope_ctor, "tag");
        if (g_trigger_layout.reader_fault != host.value(sym::reader_fault_site, "fault") ||
            own_lexer != host.value(sym::reader_dtor, "own_lexer") || own_lexer + 4 > kReaderBytes ||
            g_trigger_layout.persistent + sizeof(void*) > last || last + sizeof(void*) > kTriggerRootBytes ||
            g_trigger_layout.scope_size > kMaxScope ||
            g_trigger_layout.sub_province + sizeof(std::int32_t) > g_trigger_layout.scope_size ||
            g_trigger_layout.sub_tag + sizeof(std::uint64_t) > g_trigger_layout.scope_size) {
            host.warn("the root trigger's, the reader's or the scope's layout is not the one this plugin knows: no "
                      "anvil-script.triggers");
            return false;
        }
        host.register_service(ANVIL_SCRIPT_TRIGGERS_SERVICE, ANVIL_SCRIPT_TRIGGERS_SERVICE_VERSION, kTriggersService);
        return true;
    }

    // The effect's layout and the game's vtable must be the ones this plugin
    // knows; anything else leaves effects to the game, and the Day end and
    // has_dlc still load.
    static bool load_effects(anvil::Host& host) {
        g_layout.lhs = host.value(sym::effect_lhs_site, "lhs");
        g_layout.rhs = host.value(sym::effect_assign_site, "rhs");
        g_layout.children = host.value(sym::effect_assign_site, "children");
        g_layout.token = host.value(sym::effect_set_token, "token");
        g_layout.assign_slot = host.value(sym::effect_assign_site, "assign") / sizeof(void*);
        g_layout.scope_province = host.value(sym::scope_province_site, "province");
        g_layout.scope_tag = host.value(sym::scope_country_site, "tag");
        g_layout.scope_override = host.value(sym::scope_country_site, "override");
        g_layout.scope_override_valid = host.value(sym::scope_country_site, "override_valid");

        // The game's vtable: its member reader slot must be the hooked function,
        // the slots we replace or call the functions this plugin knows, and the
        // slots we keep code of eu4.exe. The 19 slots are copied as they are;
        // the vtable's length is not in the game's data (no RTTI), so the known
        // slots stand for the class.
        void* const* game = host.data(sym::vtable);
        const std::uintptr_t base = host.game().image_base;
        const std::uintptr_t end = base + host.game().image_size;
        bool inside = true;
        for (std::size_t i = 0; i < kSlots; ++i) {
            const auto slot = reinterpret_cast<std::uintptr_t>(game[i]);
            inside = inside && slot >= base && slot < end;
        }
        if (!inside || game[kSlotReadMember] != host.address(sym::effect_read_member) ||
            game[kSlotDeletingDtor] != host.address(sym::effect_deleting_dtor) ||
            game[kSlotGetDesc] != host.address(sym::effect_describe_base) ||
            game[kSlotExecute] != host.address(sym::effect_execute) ||
            g_layout.assign_slot >= kSlots || g_layout.token + sizeof(int) > kEffectSize) {
            host.warn("the effect vtable is not the one this plugin knows: no anvil-script.effects");
            return false;
        }
        std::memcpy(g_vtable, game, sizeof g_vtable);
        g_base_get_desc = reinterpret_cast<GetDescFn>(game[kSlotGetDesc]);
        g_vtable[kSlotDeletingDtor] = reinterpret_cast<void*>(&deleting_dtor);
        g_vtable[g_layout.assign_slot] = reinterpret_cast<void*>(&assign);
        g_vtable[kSlotGetDesc] = reinterpret_cast<void*>(&get_desc);
        g_vtable[kSlotExecute] = reinterpret_cast<void*>(&execute);
        // A block effect: the same, with our reader for the block's members.
        // The block itself is read by the game's block reader, slot 3, which
        // must be the function this plugin knows.
        std::memcpy(g_block_vtable, g_vtable, sizeof g_block_vtable);
        g_block_vtable[kSlotReadMember] = reinterpret_cast<void*>(&block_member);
        g_blocks = host.present(sym::effect_read_block) && host.present(sym::reader_skip_block) &&
                   game[kSlotReadBlock] == host.address(sym::effect_read_block);
        if (!g_blocks) {
            host.warn("the game's block reader is not the one this plugin knows: no effects that take a block");
        }

        host.hook(g_read_member, sym::effect_read_member, &detour_read_member);
        host.register_service(ANVIL_SCRIPT_EFFECTS_SERVICE, ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION, kService);
        host.register_service(ANVIL_SCRIPT_EFFECTS_SERVICE, ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION_2, kServiceV2);
        return true;
    }
};

}  // namespace

ANVIL_PLUGIN(AnvilScript)
