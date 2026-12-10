// The C++ wrapper over the plugin API 2 C header (docs/design.md §9).
// Header-only, C++20. What it adds over anvil_plugin.h:
//   - ANVIL_PLUGIN(Type): load() is straight-line code. A failing host call
//     throws anvil::Error; the macro turns any exception into a result, and
//     Anvil rolls back every change the plugin staged.
//   - Typed symbols from the header `anvil gen` writes (symbols.gen.hpp): a
//     detour, a call or a hook object that does not match the signature
//     declared in symbols.toml fails with a static_assert, and the compiler's
//     note names the symbol (sym::Types::<name>).
//   - Mid hooks, block replacements and event handlers take any callable. The
//     adapter catches what it throws, logs the first exception per change and
//     lets the game continue: Anvil's stubs have no unwind information.
//   - anvil::Host is a stateless value: anvil::Host{} works on any thread once
//     the plugin is loading, also inside hooks and in threads it starts; in a
//     callback a module's host registered it acts for that module.
//   - anvil::Table<T> reads and calls a service's table only as far as its
//     provider's `size` goes (Host::service_table).
//   - anvil::Change is a move-only handle: destroying it removes the change.
//   - Typed settings from the header `anvil gen` writes (settings.gen.hpp):
//     cfg::<name>.get(), and Host::subscribe_setting for restart = false
//     settings.
//
// Function-hook detours, redirect targets and import replacements are plain
// functions the game calls directly, so no adapter stands between them and the
// game: they must not throw (declare them noexcept, so a throw terminates
// instead of unwinding through game code).
//
// SPDX-License-Identifier: MIT
#pragma once

#include <anvil/anvil_plugin.h>
#include <anvil/anvil_symbols.hpp>

// anvil_game.h's tables, for anvil::Table::supports.
struct AnvilGameService;
struct AnvilGameWorldService;
struct AnvilGameCommandsService;

#include <algorithm>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <new>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace anvil {

using Cpu = AnvilCpuContext;

constexpr const char* result_name(AnvilResult result) noexcept {
    switch (result) {
    case ANVIL_OK: return "ok";
    case ANVIL_ERROR_INVALID_ARGUMENT: return "invalid argument";
    case ANVIL_ERROR_NOT_DECLARED: return "not declared in symbols.toml or settings.toml";
    case ANVIL_ERROR_WRONG_KIND: return "wrong kind of symbol or setting";
    case ANVIL_ERROR_CONFLICT: return "conflict with another change";
    case ANVIL_ERROR_UNSAFE_SITE: return "unsafe site";
    case ANVIL_ERROR_BYTES_MISMATCH: return "bytes mismatch";
    case ANVIL_ERROR_OUT_OF_MEMORY: return "out of memory";
    case ANVIL_ERROR_WRONG_PHASE: return "wrong phase";
    case ANVIL_ERROR_UNSUPPORTED: return "unsupported";
    case ANVIL_ERROR_INTERNAL: return "internal error";
    case ANVIL_ERROR_NOT_FOUND: return "not found";
    case ANVIL_ERROR_ALREADY_EXISTS: return "already exists";
    case ANVIL_ERROR_SUSPENDED: return "suspended in this session";
    case ANVIL_ERROR_LIMIT: return "over the limit";
    case ANVIL_ERROR_DISABLED: return "turned off by the player";
    }
    return "unknown result";
}

// A host call that failed, e.g. "hook_function speed_object: conflict with
// another change".
class Error : public std::exception {
public:
    Error(AnvilResult result, std::string message) : result_(result), message_(std::move(message)) {}
    AnvilResult result() const noexcept { return result_; }
    const char* what() const noexcept override { return message_.c_str(); }

private:
    AnvilResult result_;
    std::string message_;
};

// What a symbol of symbols.gen.hpp is.
template <class S>
concept FunctionSymbol = requires { typename S::Signature; } && std::derived_from<S, Function<typename S::Signature>>;
template <class S>
concept SiteSymbol = std::derived_from<S, Site>;
template <class S>
concept SlotSymbol = std::derived_from<S, Slot>;
// Code a hook can go to: a function or a site.
template <class S>
concept CodeSymbol = FunctionSymbol<S> || SiteSymbol<S>;

namespace detail {

// Set by ANVIL_PLUGIN before load() and never cleared: one plugin per DLL.
inline std::atomic<const AnvilHost*> g_host{nullptr};
inline std::atomic<AnvilPlugin*> g_self{nullptr};

inline const AnvilHost& host() {
    const AnvilHost* h = g_host.load(std::memory_order_acquire);
    if (h == nullptr) throw Error(ANVIL_ERROR_WRONG_PHASE, "anvil::Host used before anvil_plugin_load");
    return *h;
}

inline AnvilPlugin* self() noexcept { return g_self.load(std::memory_order_acquire); }

// The module whose callback this thread is running, or null: the plugin's
// code. Set around a mid hook's, block replacement's, event handler's or
// setting handler's callable that a module's host registered, so that
// anvil::Host{} there acts for that module.
inline thread_local AnvilPlugin* t_running = nullptr;

// The handle anvil::Host{} acts with on this thread.
inline AnvilPlugin* running() noexcept {
    AnvilPlugin* const module = t_running;
    return module != nullptr ? module : self();
}

// For one callback: the thread runs `owner`'s code (null: the plugin's).
// Written only when it changes, so a plugin's callback outside any module's
// costs one read of the thread's slot.
class RunningAs {
public:
    explicit RunningAs(AnvilPlugin* owner) noexcept : saved_(t_running), changed_(saved_ != owner) {
        if (changed_) t_running = owner;
    }
    RunningAs(const RunningAs&) = delete;
    RunningAs& operator=(const RunningAs&) = delete;
    ~RunningAs() {
        if (changed_) t_running = saved_;
    }

private:
    AnvilPlugin* saved_;
    bool changed_;
};

inline void log(AnvilLogLevel level, const char* text) noexcept {
    if (const AnvilHost* h = g_host.load(std::memory_order_acquire)) h->log(running(), level, text);
}

template <class S> constexpr const char* name_of() noexcept {
    if constexpr (requires { S::symbol_name; }) {
        return S::symbol_name;
    } else {
        return "(unnamed symbol)";
    }
}

inline void check(AnvilResult result, const char* call, std::string_view what) {
    if (result == ANVIL_OK) return;
    if (what.empty()) throw Error(result, std::format("{}: {}", call, result_name(result)));
    throw Error(result, std::format("{} {}: {}", call, what, result_name(result)));
}

inline std::string address_text(const void* address) { return std::format("{}", address); }

// Only named where a static_assert has already failed, so that no second
// error follows it; never defined.
template <class R> R unreachable();

template <class F> struct ResultOf;
template <class R, class... A> struct ResultOf<R(A...)> {
    using Type = R;
};

// The first exception that leaves a callback of one change is logged; the
// game continues as if the callback had returned.
inline void report(std::atomic<bool>& reported, const char* kind, const std::string& where,
                   const char* message) noexcept {
    if (reported.exchange(true)) return;
    try {
        const std::string text = std::format("{} {}: the callback threw ({}); the game continues, "
                                             "later exceptions of this callback are not logged",
                                             kind, where, message);
        log(ANVIL_LOG_ERROR, text.c_str());
    } catch (...) {
        log(ANVIL_LOG_ERROR, "a callback threw; the game continues");
    }
}

// A mid hook's or block replacement's callable. Never freed: a game thread
// may still be inside it after the change is removed. `owner`: the module
// whose host registered it, null for the plugin's (as in every adapter).
template <class F> struct CpuCallback {
    F fn;
    const char* kind;
    std::string where;
    AnvilPlugin* owner = nullptr;
    std::atomic<bool> reported{false};

    static void invoke(AnvilCpuContext* cpu, void* user) noexcept {
        auto* self = static_cast<CpuCallback*>(user);
        const RunningAs running(self->owner);
        try {
            if constexpr (std::invocable<F&, Cpu&>) {
                self->fn(*cpu);
            } else {
                self->fn();
            }
        } catch (const std::exception& e) {
            report(self->reported, self->kind, self->where, e.what());
        } catch (...) {
            report(self->reported, self->kind, self->where, "an unknown exception");
        }
    }
};

template <class F> struct EventCallback {
    F fn;
    std::string event;
    AnvilPlugin* owner = nullptr;
    std::atomic<bool> reported{false};

    static void invoke(const char* event, const void* payload, void* context) noexcept {
        auto* self = static_cast<EventCallback*>(context);
        const RunningAs running(self->owner);
        try {
            if constexpr (std::invocable<F&, std::string_view, const void*>) {
                self->fn(std::string_view(event), payload);
            } else if constexpr (std::invocable<F&, const void*>) {
                self->fn(payload);
            } else {
                self->fn();
            }
        } catch (const std::exception& e) {
            report(self->reported, "event", self->event, e.what());
        } catch (...) {
            report(self->reported, "event", self->event, "an unknown exception");
        }
    }
};

// A setting subscription's callable: gets the new value (or nothing) on the
// thread that changed it. Kept for the process.
template <class S, class F> struct SettingCallback {
    F fn;
    S setting;
    AnvilPlugin* owner = nullptr;
    std::atomic<bool> reported{false};

    static void invoke(AnvilSetting, void* context) noexcept {
        auto* self = static_cast<SettingCallback*>(context);
        const RunningAs running(self->owner);
        try {
            if constexpr (std::invocable<F&, typename S::Value>) {
                self->fn(self->setting.get());
            } else {
                self->fn();
            }
        } catch (const std::exception& e) {
            report(self->reported, "setting", S::setting_name, e.what());
        } catch (...) {
            report(self->reported, "setting", S::setting_name, "an unknown exception");
        }
    }
};

template <class F>
concept CpuCallable = std::invocable<F&, Cpu&> || std::invocable<F&>;
template <class F>
concept EventCallable =
    std::invocable<F&, std::string_view, const void*> || std::invocable<F&, const void*> || std::invocable<F&>;

}  // namespace detail

// A change's handle. Destroying it, assigning over it or reset() removes the
// change; release() keeps the change for the rest of the process.
class Change {
public:
    Change() noexcept = default;
    explicit Change(AnvilChange* handle) noexcept : handle_(handle) {}
    Change(Change&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}
    Change& operator=(Change&& other) noexcept {
        if (this != &other) {
            reset();
            handle_ = std::exchange(other.handle_, nullptr);
        }
        return *this;
    }
    Change(const Change&) = delete;
    Change& operator=(const Change&) = delete;
    ~Change() { reset(); }

    // Removes the change. A change that is already gone (e.g. rolled back
    // after a failed load) is no error.
    void reset() noexcept {
        if (AnvilChange* handle = std::exchange(handle_, nullptr)) {
            if (const AnvilHost* h = detail::g_host.load(std::memory_order_acquire)) h->remove(detail::self(), handle);
        }
    }
    AnvilChange* release() noexcept { return std::exchange(handle_, nullptr); }
    AnvilChange* get() const noexcept { return handle_; }
    explicit operator bool() const noexcept { return handle_ != nullptr; }

private:
    AnvilChange* handle_ = nullptr;
};

namespace detail {

// What a hook's or swap's change slot holds while a request on it runs.
inline AnvilChange* claiming() noexcept {
    static char tag;
    return reinterpret_cast<AnvilChange*>(&tag);
}

class ChangeSlot;

// A slot filled while its owner's Host::group was open, and the handle it got.
struct GroupFill {
    ChangeSlot* slot;
    AnvilChange* handle;
};

// The open groups of the plugin and its modules, by owner handle (anvil#533).
// A group is its owner's: a request of that owner from any thread joins it,
// and each module is an owner of its own. Never destroyed: a hook object in a
// global may outlive any static.
struct GroupRecords {
    // Held shared by a request from its host call until its slot is recorded,
    // and exclusively by Host::group around begin_group and around the commit
    // or abort, so a request is recorded exactly when Anvil staged it.
    std::shared_mutex gate;
    std::mutex mutex;  // guards `open` and the slots it names
    std::vector<std::pair<AnvilPlugin*, std::vector<GroupFill>>> open;
};
inline GroupRecords& group_records() noexcept {
    static GroupRecords* records = new GroupRecords();
    return *records;
}

// The change of a FunctionHook or PointerSwap. A request takes the slot with a
// compare-exchange, so two threads requesting a change on one object cannot
// both get through (the later handle would replace the earlier one, whose
// change could then never be removed).
class ChangeSlot {
public:
    ChangeSlot() = default;
    ChangeSlot(const ChangeSlot&) = delete;
    ChangeSlot& operator=(const ChangeSlot&) = delete;
    ~ChangeSlot() {
        remove();
        GroupRecords& records = group_records();
        std::lock_guard lock(records.mutex);
        for (auto& [owner, fills] : records.open) {
            std::erase_if(fills, [this](const GroupFill& f) { return f.slot == this; });
        }
    }

    bool active() const noexcept { return handle_.load(std::memory_order_acquire) != nullptr; }
    // Removes the change; nothing while another thread's request holds the slot.
    void remove() noexcept {
        AnvilChange* current = handle_.load(std::memory_order_acquire);
        while (current != nullptr && current != claiming()) {
            if (handle_.compare_exchange_weak(current, nullptr, std::memory_order_acq_rel, std::memory_order_acquire)) {
                Change(current).reset();
                return;
            }
        }
    }

    // Held for one request; released empty unless finish() gave it the handle.
    class Claim {
    public:
        Claim(ChangeSlot& slot, const char* call) : slot_(slot) {
            AnvilChange* expected = nullptr;
            if (!slot_.handle_.compare_exchange_strong(expected, claiming(), std::memory_order_acq_rel,
                                                       std::memory_order_acquire)) {
                throw Error(ANVIL_ERROR_INVALID_ARGUMENT,
                            std::format("{}: the hook object is in use; remove() it first", call));
            }
        }
        Claim(const Claim&) = delete;
        Claim& operator=(const Claim&) = delete;
        ~Claim() {
            if (!finished_) slot_.handle_.store(nullptr, std::memory_order_release);
        }
        // The request of `owner` succeeded. Called under the request's shared
        // hold of GroupRecords::gate.
        void finish(AnvilChange* handle, AnvilPlugin* owner) noexcept {
            slot_.handle_.store(handle, std::memory_order_release);
            finished_ = true;
            if (handle == nullptr) return;
            GroupRecords& records = group_records();
            std::lock_guard lock(records.mutex);
            for (auto& [open_owner, fills] : records.open) {
                if (open_owner != owner) continue;
                try {
                    fills.push_back({&slot_, handle});
                } catch (...) {  // out of memory: the slot keeps the handle until remove()
                }
            }
        }

    private:
        ChangeSlot& slot_;
        bool finished_ = false;
    };

    // The group that filled the slot was dropped, so Anvil removed `handle`:
    // empty the slot if it still holds it.
    void forget(AnvilChange* handle) noexcept {
        handle_.compare_exchange_strong(handle, nullptr, std::memory_order_acq_rel, std::memory_order_acquire);
    }

private:
    std::atomic<AnvilChange*> handle_{nullptr};
};

// Host::group's record of the slots its owner fills, from any thread, while
// the group is open. Opened and closed under the exclusive hold of the gate.
class GroupScope {
public:
    explicit GroupScope(AnvilPlugin* owner) : owner_(owner) {
        GroupRecords& records = group_records();
        std::lock_guard lock(records.mutex);
        records.open.emplace_back(owner, std::vector<GroupFill>());
    }
    GroupScope(const GroupScope&) = delete;
    GroupScope& operator=(const GroupScope&) = delete;
    ~GroupScope() { close(false); }
    // The group ended; when Anvil dropped its changes (`discarded`), the slots
    // still holding their handles are free again.
    void close(bool discarded) noexcept {
        if (closed_) return;
        closed_ = true;
        GroupRecords& records = group_records();
        std::lock_guard lock(records.mutex);
        const auto it = std::find_if(records.open.begin(), records.open.end(),
                                     [this](const auto& entry) { return entry.first == owner_; });
        if (it == records.open.end()) return;
        if (discarded) {
            for (const GroupFill& f : it->second) f.slot->forget(f.handle);
        }
        records.open.erase(it);
    }

private:
    AnvilPlugin* owner_;
    bool closed_ = false;
};

// Whether a failed request leaves a hook's `next` cell as it was: Anvil after
// 1.25.0 puts the cell's value back for every kind of change; 1.25.0 and older
// write NULL into it for a function hook, call redirect or import replacement.
inline bool restores_next(const AnvilHost& h) noexcept {
    const char* v = h.anvil_version;
    if (v == nullptr) return false;
    unsigned part[3] = {};
    for (int i = 0; i < 3; ++i) {
        if (*v < '0' || *v > '9') return false;
        for (; *v >= '0' && *v <= '9'; ++v) {
            part[i] = part[i] * 10 + static_cast<unsigned>(*v - '0');
            if (part[i] > 1000000) return false;
        }
        if (i < 2 && *v++ != '.') return false;
    }
    if (part[0] != 1) return part[0] > 1;
    if (part[1] != 25) return part[1] > 25;
    return part[2] > 0;
}

}  // namespace detail

// A function hook, call redirect or import replacement and the rest of its
// chain. Keep it where it outlives the change (a global or a member of the
// plugin): it holds `next` for a thread inside the detour. Anvil writes `next`
// into it before it enables the change, so a detour the game enters at once
// already has it (on a hook reused after remove(), only on an Anvil newer than
// 1.25.0). A request on a reused hook that fails leaves `next` as it was, so a
// thread still inside the detour of a removed change never reads a NULL the
// failed request got.
template <class F> class FunctionHook;
template <class R, class... A> class FunctionHook<R(A...)> {
public:
    using Signature = R(A...);
    using Pointer = R (*)(A...);

    FunctionHook() = default;
    FunctionHook(const FunctionHook&) = delete;
    FunctionHook& operator=(const FunctionHook&) = delete;

    // The rest of the chain: the next plugin's detour or the game's code.
    R next(A... args) const { return next_pointer()(args...); }
    Pointer next_pointer() const noexcept {
        return reinterpret_cast<Pointer>(std::atomic_ref<void*>(next_).load(std::memory_order_acquire));
    }
    // Whether the hook holds a change (or another thread is installing one).
    bool active() const noexcept { return change_.active(); }
    // A thread still inside the detour can still call next() afterwards.
    void remove() noexcept { change_.remove(); }

private:
    friend class Host;
    // Where Anvil writes `next` during a request (it writes it before it
    // enables the change): the hook's own cell, so a detour entered as soon as
    // the change is enabled finds `next`. On a reused hook that holds to an
    // Anvil that restores the cell when a request fails (`restores`); an older
    // one writes NULL there, so the reused hook gets `local` and a failed
    // request leaves the removed change's chain for a thread still inside its
    // detour.
    void** next_cell(void*& local, bool restores) noexcept {
        return restores || std::atomic_ref<void*>(next_).load(std::memory_order_acquire) == nullptr ? &next_
                                                                                                      : &local;
    }
    // A request that succeeded: Anvil wrote `next` into `cell` during the
    // call (and never changes it afterwards); a local is copied in only now.
    void finish(detail::ChangeSlot::Claim& claim, void** cell, void* local, AnvilChange* handle,
                AnvilPlugin* owner) noexcept {
        if (cell != &next_) std::atomic_ref<void*>(next_).store(local, std::memory_order_release);
        claim.finish(handle, owner);
    }
    detail::ChangeSlot change_;
    alignas(8) mutable void* next_ = nullptr;
};

// anvil::HookOf<sym::speed_object> is the hook type for that symbol.
template <auto Symbol>
    requires FunctionSymbol<decltype(Symbol)>
using HookOf = FunctionHook<typename decltype(Symbol)::Signature>;

// A pointer swap and the value it passes on. Anvil rewrites `previous` while
// the change lives, so the object must not move (a global or a member of the
// plugin). T is what the slot points to: a function type for a vtable entry
// or callback slot, or void.
template <class T = void> class PointerSwap {
public:
    PointerSwap() = default;
    PointerSwap(const PointerSwap&) = delete;
    PointerSwap& operator=(const PointerSwap&) = delete;

    // The rest of the chain, read on each use: another plugin's value or the
    // slot's original pointer.
    T* previous() const noexcept {
        return reinterpret_cast<T*>(std::atomic_ref<void*>(previous_).load(std::memory_order_acquire));
    }
    bool active() const noexcept { return change_.active(); }
    void remove() noexcept { change_.remove(); }

private:
    friend class Host;
    alignas(8) mutable void* previous_ = nullptr;
    detail::ChangeSlot change_;
};

// A key binding (settings.toml type "key", e.g. "Ctrl+Shift+F12"): the
// Windows virtual-key code with the modifiers above it, as the Win32 hot-key
// control encodes them. 0 is no binding.
struct Key {
    static constexpr std::int64_t shift_flag = 0x100;
    static constexpr std::int64_t ctrl_flag = 0x200;
    static constexpr std::int64_t alt_flag = 0x400;

    std::int64_t code = 0;

    constexpr int vk() const noexcept { return static_cast<int>(code & 0xFF); }
    constexpr bool shift() const noexcept { return (code & shift_flag) != 0; }
    constexpr bool ctrl() const noexcept { return (code & ctrl_flag) != 0; }
    constexpr bool alt() const noexcept { return (code & alt_flag) != 0; }
    constexpr explicit operator bool() const noexcept { return code != 0; }
    friend constexpr bool operator==(const Key&, const Key&) = default;
};

// A setting of settings.toml, as settings.gen.hpp declares it (cfg::<name>):
// get() reads the value Anvil validated (the default, the player's value or
// an ANVIL_<ID>_<NAME> override). T is bool, std::int64_t, double,
// std::string, anvil::Key or the setting's generated enum class.
template <class T> struct Setting {
    using Value = T;
    AnvilSetting id;

    T get() const {
        const AnvilHost& h = detail::host();
        if constexpr (std::is_same_v<T, bool>) {
            return h.setting_bool(detail::self(), id) != 0;
        } else if constexpr (std::is_same_v<T, std::int64_t>) {
            return h.setting_int(detail::self(), id);
        } else if constexpr (std::is_same_v<T, double>) {
            return h.setting_float(detail::self(), id);
        } else if constexpr (std::is_same_v<T, std::string>) {
            const char* text = h.setting_string(detail::self(), id);
            return text != nullptr ? std::string(text) : std::string();
        } else if constexpr (std::is_same_v<T, Key>) {
            return Key{h.setting_int(detail::self(), id)};
        } else {
            static_assert(std::is_enum_v<T>, "anvil::Setting<T>: T must be a type settings.gen.hpp uses");
            return static_cast<T>(h.setting_int(detail::self(), id));
        }
    }
};

// What Host::subscribe returns. end() stops the calls of the handler (Anvil
// 1.29.0 and later; an older Anvil keeps the subscription and end() answers
// ANVIL_ERROR_UNSUPPORTED); ending it again answers ANVIL_ERROR_NOT_FOUND. The
// handler stays allocated for the process, as a publish on another thread may
// still be running it. Dropping the value does not end the subscription.
class Subscription {
public:
    Subscription() = default;
    AnvilResult end() const noexcept {
        const AnvilHost* h = detail::g_host.load(std::memory_order_acquire);
        if (h == nullptr || callback_ == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
        if (!ANVIL_HOST_HAS(h, unsubscribe)) return ANVIL_ERROR_UNSUPPORTED;
        return h->unsubscribe(self_, event_, callback_, context_);
    }

private:
    friend class Host;
    Subscription(AnvilPlugin* self, const char* event, AnvilEventCallback callback, void* context) noexcept
        : self_(self), event_(event), callback_(callback), context_(context) {}
    AnvilPlugin* self_ = nullptr;
    const char* event_ = nullptr;  // the handler's own copy of the name
    AnvilEventCallback callback_ = nullptr;
    void* context_ = nullptr;
};

// A C table whose first field is `uint32_t size`: a service's, as
// Host::service_table gives it, or any other. Its provider may be older than
// the header this plugin was built with, so its table may end before a field
// the header declares, and reading that field reads past the provider's
// table. A Table reads or calls a field only when the provider's size covers
// it, as the ANVIL_*_HAS macros of the C headers do for one table each:
//
//     auto world = host.service_table<AnvilGameWorldService>(ANVIL_GAME_WORLD_SERVICE,
//                                                            ANVIL_GAME_WORLD_SERVICE_VERSION);
//     if (!world.has(&AnvilGameWorldService::province_cores)) { /* an older anvil-game */ }
//     world.call(&AnvilGameWorldService::province_cores, province, cores, 64, &count);
//
// The table itself lives for the process; a Table is its address, its size,
// a name for errors and the service version it was asked for.
template <class T>
concept SizedTable = std::is_standard_layout_v<T> && std::is_trivially_copyable_v<T> &&
                     requires { requires std::is_same_v<decltype(T::size), std::uint32_t>; } &&
                     (offsetof(T, size) == 0);

template <class T> class Table;

namespace detail {
// What a provider older than its service's `supports` has (ADR 0024, point
// 3): nothing it can tell, but for the tables of anvil-game, whose header
// (anvil_game.h) says what 1.28.0 and older have by the functions of their
// table, or by the service version the caller found. The numbers are the
// header's ANVIL_GAME_*_CAN_*; the lists never grow.
template <class T> struct BeforeSupports {
    static bool has(const Table<T>&, std::uint32_t) noexcept { return false; }
};
template <> struct BeforeSupports<::AnvilGameService> {
    template <class T> static bool has(const Table<T>& t, std::uint32_t capability) noexcept {
        switch (capability) {
        case 1:  // READY
        case 2:  // FRAME
        case 3:  // SESSION
            return static_cast<bool>(t);
        case 4:  // MAIN_MENU
            return t.has(&T::main_menu);
        case 5:   // OOS
        case 6:   // DAY
        case 7:   // MONTH
        case 8:   // YEAR
        case 9:   // PLAYER
        case 10:  // WAR
            return t.has(&T::out_of_sync);
        case 11:  // PENDING
            return t.has(&T::restart);
        default: return false;
        }
    }
};
template <> struct BeforeSupports<::AnvilGameWorldService> {
    template <class T> static bool has(const Table<T>& t, std::uint32_t capability) noexcept {
        return capability >= 1 && capability <= 3 && t.has(&T::province_key);  // HRE, CITY, COASTAL
    }
};
template <> struct BeforeSupports<::AnvilGameCommandsService> {
    template <class T> static bool has(const Table<T>& t, std::uint32_t capability) noexcept {
        if (!t || capability == 0 || capability > 9) return false;
        return t.version() >= (capability <= 3 ? 1u : capability == 4 ? 2u : 3u);  // 4: EVENT_OPTION
    }
};
}  // namespace detail

template <class T> class Table {
    static_assert(SizedTable<T>, "anvil::Table<T>: T must be a C table whose first field is uint32_t size");

public:
    Table() = default;
    // The table at `table` (null: none); only its size is read here. `name`
    // names it in call()'s errors; `version` is the service version it was
    // asked for.
    explicit Table(const T* table, std::string_view name = {}, std::uint32_t version = 0)
        : table_(table), size_(table != nullptr ? table->size : 0), version_(version), name_(name) {}

    explicit operator bool() const noexcept { return table_ != nullptr; }
    // The provider's size: how many bytes of T its table has.
    std::uint32_t size() const noexcept { return size_; }
    // The service version Host::service_table asked for; 0 for another table.
    std::uint32_t version() const noexcept { return version_; }
    // The table's address, whatever its size: read it only as far as size().
    const T* data() const noexcept { return table_; }
    // The whole table, when the provider's is at least as long as T; null for
    // none and for an older provider's shorter table.
    const T* get() const noexcept { return size_ >= sizeof(T) ? table_ : nullptr; }

    // Whether the provider's table has `field` and, for a function pointer,
    // gives a function there.
    template <class M> bool has(M T::*field) const noexcept {
        const std::optional<M> value = read(field);
        if constexpr (std::is_pointer_v<M>) {
            return value.has_value() && *value != nullptr;
        } else {
            return value.has_value();
        }
    }
    // The value of `field`; std::nullopt when the provider's table ends
    // before it.
    template <class M> std::optional<M> read(M T::*field) const noexcept {
        if (table_ == nullptr || size_ < end_of(field)) return std::nullopt;
        return table_->*field;
    }
    // Calls the function in `field` with `args`. anvil::Error
    // (ANVIL_ERROR_UNSUPPORTED) when the provider's table ends before it (an
    // older provider) or gives no function there.
    template <class R, class... P, class... A> R call(R (*T::*field)(P...), A&&... args) const {
        R (*const function)(P...) = read(field).value_or(nullptr);
        if (function == nullptr) throw Error(ANVIL_ERROR_UNSUPPORTED, missing(end_of(field) - sizeof(function)));
        return function(std::forward<A>(args)...);
    }
    // Whether the provider has `capability`, a value its service numbers
    // (ANVIL_<SERVICE>_CAN_*, ADR 0024): its table has `supports` and it says
    // yes. For an anvil-game older than `supports` (1.28.0 and older) the
    // answer is the one its C header describes, from what its table has; for
    // another provider without `supports` it is no. Only for a table type
    // with `supports`.
    bool supports(std::uint32_t capability) const noexcept
        requires requires(const T& t) {
            { t.supports(capability) } -> std::convertible_to<int>;
        }
    {
        const auto function = read(&T::supports);
        if (!function.has_value()) return detail::BeforeSupports<T>::has(*this, capability);
        return *function != nullptr && (*function)(capability) != 0;
    }

private:
    const T* table_ = nullptr;
    std::uint32_t size_ = 0;
    std::uint32_t version_ = 0;
    std::string name_;

    // Where `field` ends in a table of T: T is standard-layout, so the same
    // in every table of T.
    template <class M> static std::size_t end_of(M T::*field) noexcept {
        static constexpr T probe{};
        const auto* const base = reinterpret_cast<const char*>(&probe);
        return static_cast<std::size_t>(reinterpret_cast<const char*>(&(probe.*field)) - base) + sizeof(M);
    }
    std::string missing(std::size_t offset) const {
        const std::string what = name_.empty() ? std::string("the table") : name_;
        if (table_ == nullptr) return what + ": not available";
        return std::format("{}: its table ({} bytes) has no function at offset {}; its provider is older than "
                           "this plugin's header",
                           what, size_, offset);
    }
};

// The host, as a value: copy it, capture it, or write anvil::Host{} anywhere
// once the plugin is loading; module() gives the host of one of its modules.
// anvil::Host{} acts for the plugin, except inside a callback that a module's
// host registered (a mid hook, block replacement, event or setting handler):
// there it acts for that module, as the host that registered it does.
// Function-hook detours, redirect targets and import replacements are plain
// functions the game calls, and the plugin's threads are its own, so there
// anvil::Host{} is the plugin's: a module's code there keeps a copy of the
// module's Host. Every change call throws anvil::Error when Anvil refuses it;
// logging never throws.
class Host {
public:
    const AnvilHost& c_api() const { return detail::host(); }
    AnvilPlugin* self() const noexcept { return handle_ != nullptr ? handle_ : detail::running(); }

    // The host of module `id`, which plugin.toml declares in [[modules]]
    // (Anvil 1.22.0; ADR 0011): every call on it acts for the
    // module, which Anvil suspends by its own affects_gameplay and opt-ins.
    // std::nullopt when the player turned the module off (its code should not
    // run then); anvil::Error for an undeclared module or an Anvil without
    // modules (ANVIL_ERROR_UNSUPPORTED). anvil::Host{} asks as the plugin,
    // also inside a module's callback; a module's own host has no modules.
    std::optional<Host> module(const char* id) const {
        const AnvilHost& h = c_api();
        if (!ANVIL_HOST_HAS(&h, module) || h.module == nullptr) {
            throw Error(ANVIL_ERROR_UNSUPPORTED, "module: this Anvil has no modules (1.22.0 or newer needed)");
        }
        AnvilPlugin* out = nullptr;
        const AnvilResult r = h.module(handle_ != nullptr ? handle_ : detail::self(), id, &out);
        if (r == ANVIL_ERROR_DISABLED) return std::nullopt;
        detail::check(r, "module", id);
        Host module_host;
        module_host.handle_ = out;
        return module_host;
    }

    const AnvilGameInfo& game() const { return *c_api().game; }
    // eu4.exe's SHA-256 (upper-case hex); empty until the host has verified it,
    // off the critical path, or from a host that does not give it. The host sets
    // it from another thread, so read it here rather than from game().sha256.
    std::string_view game_sha256() const {
        const AnvilGameInfo& g = game();
        if (g.size < offsetof(AnvilGameInfo, sha256) + sizeof(g.sha256)) return {};
        const char* const text =
            std::atomic_ref<const char*>(const_cast<const char*&>(g.sha256)).load(std::memory_order_acquire);
        return text != nullptr ? std::string_view(text) : std::string_view();
    }
    std::string_view anvil_version() const { return c_api().anvil_version; }
    std::filesystem::path plugin_dir() const { return c_api().plugin_dir(self()); }
    std::filesystem::path data_dir() const { return c_api().data_dir(self()); }

    // --- log ---------------------------------------------------------------
    void log(AnvilLogLevel level, std::string_view text) const noexcept {
        try {
            emit(level, std::string(text).c_str());
        } catch (...) {
        }
    }
    template <class... Args> void debug(std::format_string<Args...> f, Args&&... args) const noexcept {
        write(ANVIL_LOG_DEBUG, f, std::forward<Args>(args)...);
    }
    template <class... Args> void info(std::format_string<Args...> f, Args&&... args) const noexcept {
        write(ANVIL_LOG_INFO, f, std::forward<Args>(args)...);
    }
    template <class... Args> void warn(std::format_string<Args...> f, Args&&... args) const noexcept {
        write(ANVIL_LOG_WARNING, f, std::forward<Args>(args)...);
    }
    template <class... Args> void error(std::format_string<Args...> f, Args&&... args) const noexcept {
        write(ANVIL_LOG_ERROR, f, std::forward<Args>(args)...);
    }

    // --- changes on declared symbols (design §8) ----------------------------

    // Function hook: the detour must have the signature symbols.toml declares.
    template <class Sig, class S, class D> void hook(FunctionHook<Sig>& hook, const S& fn, D detour) const {
        static_assert(FunctionSymbol<S>, "anvil::Host::hook needs a function symbol (one with a `signature` in "
                                         "symbols.toml); the symbol is named in the note below");
        if constexpr (FunctionSymbol<S>) {
            static_assert(std::is_same_v<Sig, typename S::Signature>,
                          "anvil::Host::hook: the hook object is not the HookOf<> of this symbol; the symbol is "
                          "named in the note below");
            static_assert(std::is_convertible_v<D, typename S::Pointer>,
                          "anvil::Host::hook: the detour does not match the signature symbols.toml declares for "
                          "this symbol; the symbol is named in the note below");
            if constexpr (std::is_same_v<Sig, typename S::Signature> && std::is_convertible_v<D, typename S::Pointer>) {
                const typename S::Pointer target = detour;
                std::shared_lock gate(detail::group_records().gate);
                detail::ChangeSlot::Claim claim(hook.change_, "hook_function");
                AnvilChange* handle = nullptr;
                void* next = nullptr;
                void** const cell = hook.next_cell(next, detail::restores_next(c_api()));
                detail::check(c_api().hook_function(self(), fn.id, reinterpret_cast<void*>(target), cell, &handle),
                              "hook_function", detail::name_of<S>());
                hook.finish(claim, cell, next, handle, self());
            }
        }
    }

    // Innermost function hook (Anvil 1.28.0; design §8.2): as hook, but the
    // link sits after every plain function hook at the address, whatever the
    // load order. `next` is the game's function, or the next innermost link
    // (among innermost links the load order holds). The other function hooks
    // of this function still see every call, also the ones this detour
    // answers itself; changes inside the function's body and hooks of the
    // functions it calls do not run for those. anvil::Error
    // (ANVIL_ERROR_UNSUPPORTED) on an older Anvil.
    template <class Sig, class S, class D> void hook_innermost(FunctionHook<Sig>& hook, const S& fn, D detour) const {
        static_assert(FunctionSymbol<S>, "anvil::Host::hook_innermost needs a function symbol (one with a "
                                         "`signature` in symbols.toml); the symbol is named in the note below");
        if constexpr (FunctionSymbol<S>) {
            static_assert(std::is_same_v<Sig, typename S::Signature>,
                          "anvil::Host::hook_innermost: the hook object is not the HookOf<> of this symbol; the "
                          "symbol is named in the note below");
            static_assert(std::is_convertible_v<D, typename S::Pointer>,
                          "anvil::Host::hook_innermost: the detour does not match the signature symbols.toml "
                          "declares for this symbol; the symbol is named in the note below");
            if constexpr (std::is_same_v<Sig, typename S::Signature> && std::is_convertible_v<D, typename S::Pointer>) {
                const AnvilHost& h = c_api();
                if (!ANVIL_HOST_HAS(&h, hook_function_innermost) || h.hook_function_innermost == nullptr) {
                    throw Error(ANVIL_ERROR_UNSUPPORTED,
                                std::format("hook_function_innermost {}: this Anvil has no innermost hooks (1.28.0 "
                                            "or newer needed)",
                                            detail::name_of<S>()));
                }
                const typename S::Pointer target = detour;
                std::shared_lock gate(detail::group_records().gate);
                detail::ChangeSlot::Claim claim(hook.change_, "hook_function_innermost");
                AnvilChange* handle = nullptr;
                void* next = nullptr;
                void** const cell = hook.next_cell(next, detail::restores_next(h));
                detail::check(h.hook_function_innermost(self(), fn.id, reinterpret_cast<void*>(target), cell, &handle),
                              "hook_function_innermost", detail::name_of<S>());
                hook.finish(claim, cell, next, handle, self());
            }
        }
    }

    // Mid hook: `callback(anvil::Cpu&)` (or `callback()`) runs before the code
    // at a function or site symbol. It is kept for the process.
    template <class S, class F>
    [[nodiscard("keep the Change: destroying it removes the mid hook")]] Change mid_hook(const S& site,
                                                                                         F&& callback) const {
        static_assert(CodeSymbol<S>, "anvil::Host::mid_hook needs a site or function symbol; the symbol is named in "
                                     "the note below");
        static_assert(detail::CpuCallable<std::decay_t<F>>,
                      "anvil::Host::mid_hook: the callback must be callable as callback(anvil::Cpu&) or callback()");
        if constexpr (CodeSymbol<S> && detail::CpuCallable<std::decay_t<F>>) {
            return cpu_change<std::decay_t<F>>("mid_hook", detail::name_of<S>(), std::forward<F>(callback),
                                               [&](AnvilCpuCallback fn, void* user, AnvilChange** out) {
                                                   return c_api().mid_hook(self(), site.id, fn, user, out);
                                               });
        } else {
            return Change();
        }
    }

    // Block replacement: the declared bytes never run; `callback` runs instead
    // and the game resumes at the block's `resume` or end (unless it writes
    // cpu.rip).
    template <class S, class F>
    [[nodiscard("keep the Change: destroying it removes the block replacement")]] Change replace_block(
        const S& block, F&& callback) const {
        static_assert(CodeSymbol<S>, "anvil::Host::replace_block needs a site or function symbol; the symbol is "
                                     "named in the note below");
        static_assert(detail::CpuCallable<std::decay_t<F>>,
                      "anvil::Host::replace_block: the callback must be callable as callback(anvil::Cpu&) or "
                      "callback()");
        if constexpr (CodeSymbol<S> && detail::CpuCallable<std::decay_t<F>>) {
            return cpu_change<std::decay_t<F>>("replace_block", detail::name_of<S>(), std::forward<F>(callback),
                                               [&](AnvilCpuCallback fn, void* user, AnvilChange** out) {
                                                   return c_api().replace_block(self(), block.id, fn, user, out);
                                               });
        } else {
            return Change();
        }
    }

    // Call redirect at a `call rel32` site: `target` gets the call, `hook.next`
    // is the previous target. The site does not declare a signature, so the
    // hook object's type gives it.
    template <class Sig, class S, class D> void redirect(FunctionHook<Sig>& hook, const S& call_site, D target) const {
        static_assert(SiteSymbol<S>, "anvil::Host::redirect needs a site symbol (a `call rel32`); the symbol is "
                                     "named in the note below");
        static_assert(std::is_convertible_v<D, typename FunctionHook<Sig>::Pointer>,
                      "anvil::Host::redirect: the target does not match the hook object's signature");
        if constexpr (SiteSymbol<S> && std::is_convertible_v<D, typename FunctionHook<Sig>::Pointer>) {
            const typename FunctionHook<Sig>::Pointer fn = target;
            std::shared_lock gate(detail::group_records().gate);
            detail::ChangeSlot::Claim claim(hook.change_, "redirect_call");
            AnvilChange* handle = nullptr;
            void* next = nullptr;
            void** const cell = hook.next_cell(next, detail::restores_next(c_api()));
            detail::check(c_api().redirect_call(self(), call_site.id, reinterpret_cast<void*>(fn), cell, &handle),
                          "redirect_call", detail::name_of<S>());
            hook.finish(claim, cell, next, handle, self());
        }
    }

    // Byte patch within the symbol's declared bytes.
    template <class S>
    [[nodiscard("keep the Change: destroying it removes the byte patch")]] Change patch(
        const S& site, std::span<const std::uint8_t> bytes) const {
        static_assert(!SlotSymbol<S>, "anvil::Host::patch: a pointer slot is changed with swap(); the symbol is "
                                      "named in the note below");
        AnvilChange* handle = nullptr;
        detail::check(c_api().patch_bytes(self(), site.id, bytes.data(), bytes.size(), &handle), "patch_bytes",
                      detail::name_of<S>());
        return Change(handle);
    }
    template <class S>
    [[nodiscard("keep the Change: destroying it removes the byte patch")]] Change patch(
        const S& site, std::initializer_list<std::uint8_t> bytes) const {
        return patch(site, std::span<const std::uint8_t>(bytes.begin(), bytes.size()));
    }

    // Pointer swap on a slot symbol: it holds `value`, swap.previous() the
    // rest of the chain.
    template <class T, class S, class V> void swap(PointerSwap<T>& swap, const S& slot, V value) const {
        static_assert(SlotSymbol<S>, "anvil::Host::swap needs a pointer slot symbol (`points_to` in symbols.toml); "
                                     "the symbol is named in the note below");
        static_assert(std::is_convertible_v<V, T*>, "anvil::Host::swap: the value is not a T* of the PointerSwap<T>");
        if constexpr (SlotSymbol<S> && std::is_convertible_v<V, T*>) {
            T* const pointer = value;
            std::shared_lock gate(detail::group_records().gate);
            detail::ChangeSlot::Claim claim(swap.change_, "swap_pointer");
            AnvilChange* handle = nullptr;
            // `previous` cannot be a local: Anvil keeps the cell and rewrites it
            // whenever the chain changes.
            detail::check(c_api().swap_pointer(self(), slot.id, to_void(pointer), &swap.previous_, &handle),
                          "swap_pointer", detail::name_of<S>());
            claim.finish(handle, self());
        }
    }

    // Import replacement in eu4.exe's import table, e.g. ("KERNEL32.dll", "GetTickCount").
    template <class Sig, class D>
    void replace_import(FunctionHook<Sig>& hook, const char* module, const char* function, D replacement) const {
        static_assert(std::is_convertible_v<D, typename FunctionHook<Sig>::Pointer>,
                      "anvil::Host::replace_import: the replacement does not match the hook object's signature");
        if constexpr (std::is_convertible_v<D, typename FunctionHook<Sig>::Pointer>) {
            const typename FunctionHook<Sig>::Pointer fn = replacement;
            std::shared_lock gate(detail::group_records().gate);
            detail::ChangeSlot::Claim claim(hook.change_, "replace_import");
            AnvilChange* handle = nullptr;
            void* next = nullptr;
            void** const cell = hook.next_cell(next, detail::restores_next(c_api()));
            detail::check(c_api().replace_import(self(), module, function, reinterpret_cast<void*>(fn), cell, &handle),
                          "replace_import", std::string(module) + "!" + function);
            hook.finish(claim, cell, next, handle, self());
        }
    }

    // --- changes outside eu4.exe (e.g. Direct3D 9), by raw address ----------

    template <class Sig, class D>
    void hook_at(FunctionHook<Sig>& hook, void* address, D detour,
                 std::span<const std::uint8_t> expected_prologue = {}) const {
        static_assert(std::is_convertible_v<D, typename FunctionHook<Sig>::Pointer>,
                      "anvil::Host::hook_at: the detour does not match the hook object's signature");
        if constexpr (std::is_convertible_v<D, typename FunctionHook<Sig>::Pointer>) {
            const typename FunctionHook<Sig>::Pointer fn = detour;
            std::shared_lock gate(detail::group_records().gate);
            detail::ChangeSlot::Claim claim(hook.change_, "hook_function_at");
            AnvilChange* handle = nullptr;
            void* next = nullptr;
            void** const cell = hook.next_cell(next, detail::restores_next(c_api()));
            detail::check(c_api().hook_function_at(self(), address, data_or_null(expected_prologue),
                                                   expected_prologue.size(), reinterpret_cast<void*>(fn), cell,
                                                   &handle),
                          "hook_function_at", detail::address_text(address));
            hook.finish(claim, cell, next, handle, self());
        }
    }

    template <class F>
    [[nodiscard("keep the Change: destroying it removes the mid hook")]] Change mid_hook_at(
        void* address, F&& callback, std::span<const std::uint8_t> expected = {}) const {
        static_assert(detail::CpuCallable<std::decay_t<F>>,
                      "anvil::Host::mid_hook_at: the callback must be callable as callback(anvil::Cpu&) or callback()");
        if constexpr (detail::CpuCallable<std::decay_t<F>>) {
            return cpu_change<std::decay_t<F>>("mid_hook_at", detail::address_text(address), std::forward<F>(callback),
                                               [&](AnvilCpuCallback fn, void* user, AnvilChange** out) {
                                                   return c_api().mid_hook_at(self(), address, data_or_null(expected),
                                                                              expected.size(), fn, user, out);
                                               });
        } else {
            return Change();
        }
    }

    // After load: the changes `body` requests are enabled together, or none
    // when it throws (the exception goes on). Inside load() the load itself is
    // the group, so this throws ANVIL_ERROR_WRONG_PHASE there.
    //
    // The group is this host's (the plugin's, or the module's for a module
    // host), not this thread's: a request on this host from any thread while
    // it is open (a panel click, a thread `body` started) joins it, is
    // enabled only with the commit and dropped with an abort. A request on
    // another host (a module inside the plugin's group) is not part of it.
    //
    // When the group's changes are dropped (`body` throws, or Anvil refuses
    // the commit), the FunctionHooks and PointerSwaps filled in the group, on
    // any thread, are free again: active() is false and they take a new
    // request.
    template <class F> void group(F&& body) const {
        std::optional<detail::GroupScope> scope;
        {
            std::unique_lock gate(detail::group_records().gate);
            detail::check(c_api().begin_group(self()), "begin_group", "");
            try {
                scope.emplace(self());
            } catch (...) {
                c_api().abort_group(self());
                throw;
            }
        }
        try {
            std::forward<F>(body)();
        } catch (...) {
            std::unique_lock gate(detail::group_records().gate);
            c_api().abort_group(self());
            scope->close(true);
            throw;
        }
        AnvilResult committed = ANVIL_OK;
        {
            std::unique_lock gate(detail::group_records().gate);
            committed = c_api().commit_group(self());
            scope->close(committed != ANVIL_OK);
        }
        detail::check(committed, "commit_group", "");
    }

    // --- addresses and calls ------------------------------------------------

    // The verified function; call it with call() to have the arguments checked.
    template <class S> typename S::Pointer function(const S& fn) const {
        static_assert(FunctionSymbol<S>, "anvil::Host::function needs a function symbol; the symbol is named in the "
                                         "note below");
        return reinterpret_cast<typename S::Pointer>(address(fn));
    }

    // Calls a declared game function with arguments that fit its signature.
    template <class S, class... Args>
        requires FunctionSymbol<S>
    typename detail::ResultOf<typename S::Signature>::Type call(const S& fn, Args&&... args) const {
        using R = typename detail::ResultOf<typename S::Signature>::Type;
        static_assert(std::is_invocable_v<typename S::Pointer, Args...>,
                      "anvil::Host::call: the arguments do not match the signature symbols.toml declares for this "
                      "symbol; the symbol is named in the note below");
        if constexpr (std::is_invocable_v<typename S::Pointer, Args...>) {
            return function(fn)(std::forward<Args>(args)...);
        } else {
            return detail::unreachable<R>();
        }
    }

    // The verified address of any symbol.
    template <class S> void* address(const S& symbol) const {
        void* p = c_api().address_of(self(), symbol.id);
        if (p == nullptr) {
            throw Error(ANVIL_ERROR_NOT_DECLARED,
                        std::format("address_of {}: not declared, or absent on this game build", detail::name_of<S>()));
        }
        return p;
    }

    // False for a symbol symbols.toml declares `absent` on the running game
    // build (design §5.2): check it before calling, hooking or reading one.
    template <class S> bool present(const S& symbol) const { return c_api().address_of(self(), symbol.id) != nullptr; }

    // Typed data: a `type` symbol, or a typed rip_relative value (sym::root).
    template <class T> T* data(const Data<T>& d) const {
        if (d.value == nullptr) return static_cast<T*>(address(d));
        return reinterpret_cast<T*>(game().image_base + static_cast<std::uintptr_t>(value(d, d.value)));
    }

    // A value of symbols.toml `values` (rip_relative ones are RVAs).
    template <class S> std::uint64_t value(const S& symbol, const char* name) const {
        std::uint64_t out = 0;
        detail::check(c_api().symbol_value(self(), symbol.id, name, &out), "symbol_value",
                      std::format("{}.{}", detail::name_of<S>(), name));
        return out;
    }

    // --- services and events ---------------------------------------------------

    // `service` is a struct of function pointers whose first field is
    // `uint32_t size`; it must live for the process.
    template <class T> void register_service(const char* name, std::uint32_t version, const T& service) const {
        detail::check(c_api().register_service(self(), name, version, &service), "register_service", name);
    }
    // The provider's table as it registered it, or null. Its provider may be
    // older than this plugin's header, so read a field only after checking
    // the table's size (the header's ANVIL_*_HAS macro), or use
    // service_table.
    template <class T> const T* service(const char* name, std::uint32_t version) const {
        return static_cast<const T*>(c_api().get_service(self(), name, version));
    }
    // The same as a Table, which reads and calls only the fields the
    // provider's table has; an empty Table when no plugin registered `name`
    // in a version `version` reads.
    template <class T> Table<T> service_table(const char* name, std::uint32_t version) const {
        return Table<T>(service<T>(name, version), name, version);
    }

    // `handler(std::string_view event, const void* payload)`, `handler(payload)`
    // or `handler()`; kept for the process, or until the returned
    // Subscription's end().
    template <class F> Subscription subscribe(const char* event, F&& handler) const {
        static_assert(detail::EventCallable<std::decay_t<F>>,
                      "anvil::Host::subscribe: the handler must be callable as (std::string_view, const void*), "
                      "(const void*) or ()");
        if constexpr (detail::EventCallable<std::decay_t<F>>) {
            using Callback = detail::EventCallback<std::decay_t<F>>;
            auto* callback = new Callback{std::forward<F>(handler), event, callback_owner()};
            detail::check(c_api().subscribe(self(), event, &Callback::invoke, callback), "subscribe", event);
            return Subscription(self(), callback->event.c_str(), &Callback::invoke, callback);
        } else {
            return {};
        }
    }
    void publish(const char* event, const void* payload = nullptr) const {
        detail::check(c_api().publish(self(), event, payload), "publish", event);
    }

    // --- settings (settings.gen.hpp) ----------------------------------------------

    // `handler(new value)` or `handler()` runs after a restart = false setting
    // changes (in the overlay), on the thread that changed it; kept for the
    // process. A restart = true setting does not compile: it changes at the
    // next start only.
    template <class S, class F> void subscribe_setting(const S& setting, F&& handler) const {
        static_assert(!S::restart, "anvil::Host::subscribe_setting: this setting applies at the next start "
                                   "(restart = true in settings.toml), so it never changes while the game runs");
        static_assert(std::invocable<std::decay_t<F>&, typename S::Value> || std::invocable<std::decay_t<F>&>,
                      "anvil::Host::subscribe_setting: the handler must be callable as (value) or ()");
        if constexpr (!S::restart) {
            using Callback = detail::SettingCallback<S, std::decay_t<F>>;
            auto* callback = new Callback{std::forward<F>(handler), setting, callback_owner()};
            detail::check(c_api().subscribe_setting(self(), setting.id, &Callback::invoke, callback),
                          "subscribe_setting", S::setting_name);
        }
    }

private:
    // A module's handle (module()); null: the plugin's own.
    AnvilPlugin* handle_ = nullptr;

    // Whose code a callback this host registers is: the module's for a
    // module's host and for anvil::Host{} inside a module's callback, null
    // for the plugin's.
    AnvilPlugin* callback_owner() const noexcept { return handle_ != nullptr ? handle_ : detail::t_running; }

    // The log under this host's handle: a module's lines carry its key.
    void emit(AnvilLogLevel level, const char* text) const noexcept {
        if (const AnvilHost* h = detail::g_host.load(std::memory_order_acquire)) h->log(self(), level, text);
    }

    template <class... Args> void write(AnvilLogLevel level, std::format_string<Args...> f, Args&&... args) const noexcept {
        try {
            const std::string text = std::format(f, std::forward<Args>(args)...);
            emit(level, text.c_str());
        } catch (...) {
            emit(level, "(a log line could not be formatted)");
        }
    }

    template <class T> static void* to_void(T* pointer) noexcept {
        if constexpr (std::is_function_v<T>) {
            return reinterpret_cast<void*>(pointer);
        } else {
            return const_cast<void*>(static_cast<const volatile void*>(pointer));
        }
    }

    static const void* data_or_null(std::span<const std::uint8_t> bytes) noexcept {
        return bytes.empty() ? nullptr : bytes.data();
    }

    template <class F, class Callable, class Request>
    Change cpu_change(const char* call, std::string where, Callable&& callable, Request&& request) const {
        using Callback = detail::CpuCallback<F>;
        // Never freed: a game thread may still run it after the change is removed.
        auto* callback = new Callback{std::forward<Callable>(callable), call, where, callback_owner()};
        AnvilChange* handle = nullptr;
        detail::check(request(&Callback::invoke, callback, &handle), call, where);
        return Change(handle);
    }
};

// The plugin: one object, created by ANVIL_PLUGIN when Anvil loads the DLL
// and kept for the process.
class Plugin {
public:
    virtual ~Plugin() = default;
    // Request the changes here; they are enabled together when it returns.
    // Throw (or let a Host call throw) to refuse loading: Anvil rolls back.
    virtual void load(Host& host) = 0;
};

namespace detail {

inline void report_load(const char* what) noexcept {
    try {
        log(ANVIL_LOG_ERROR, std::format("load() failed: {}", what).c_str());
    } catch (...) {
        log(ANVIL_LOG_ERROR, "load() failed");
    }
}

template <class T> AnvilResult load_plugin(const AnvilHost* host, AnvilPlugin* plugin_self) noexcept {
    static_assert(std::derived_from<T, Plugin>, "ANVIL_PLUGIN(Type): Type must derive from anvil::Plugin");
    if (host == nullptr || host->api_version != ANVIL_API_VERSION || !ANVIL_HOST_HAS(host, publish)) {
        return ANVIL_ERROR_UNSUPPORTED;
    }
    g_self.store(plugin_self, std::memory_order_release);
    g_host.store(host, std::memory_order_release);
    try {
        Host h;
        // Kept for the process, also when load() fails: threads it started may
        // still use it.
        T* plugin = new T();
        plugin->load(h);
        return ANVIL_OK;
    } catch (const Error& e) {
        report_load(e.what());
        return e.result() != ANVIL_OK ? e.result() : ANVIL_ERROR_INTERNAL;
    } catch (const std::exception& e) {
        report_load(e.what());
        return ANVIL_ERROR_INTERNAL;
    } catch (...) {
        report_load("an unknown exception");
        return ANVIL_ERROR_INTERNAL;
    }
}

}  // namespace detail

}  // namespace anvil

// One line per plugin, in one source file: exports anvil_plugin_load, which
// creates the plugin object and calls its load().
#define ANVIL_PLUGIN(Type)                                                                               \
    extern "C" ANVIL_PLUGIN_EXPORT AnvilResult anvil_plugin_load(const AnvilHost* host, AnvilPlugin* self) { \
        return ::anvil::detail::load_plugin<Type>(host, self);                                           \
    }
