// The C++ SDK's hook and swap objects (include/anvil/anvil.hpp) against a fake
// host table: what a failed request leaves in a reused object, and that one
// request at a time holds an object. Also anvil::Table, and whom
// anvil::Host{} acts for inside a module's callbacks.
#include <anvil/anvil.hpp>
#include <anvil/anvil_game.h>

#include "test_support.hpp"

#include <cstddef>
#include <cstdio>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using Fn = int (*)(int);

int game_fn(int x) { return x + 1; }
int other_fn(int x) { return x + 2; }
int detour(int x) { return x; }

// What the fake host answers, and what it saw.
struct Fake {
    AnvilResult answer = ANVIL_OK;
    void* next_value = reinterpret_cast<void*>(&game_fn);
    void* previous_value = reinterpret_cast<void*>(&game_fn);
    int handles = 0;
    int removed = 0;
    AnvilResult commit = ANVIL_OK;
    AnvilPlugin* fail_commit_of = nullptr;  // when set: only this owner's commit fails, with `commit`
    int aborts = 0;
    bool old_core = true;          // Anvil 1.25.0 and older: a failed request writes NULL into next
    std::function<void()> during;  // runs inside the request
} g_fake;

AnvilChange* handle_of(int n) { return reinterpret_cast<AnvilChange*>(static_cast<uintptr_t>(0x1000 + n)); }

// As the core's add_link: `next` gets the stub before the enable; a failed
// enable puts back what the cell held (Anvil after 1.25.0, anvil#534) or
// writes NULL over it (1.25.0 and older).
AnvilResult fake_hook_at(AnvilPlugin*, void*, const void*, size_t, void*, void** next, AnvilChange** out) {
    void* const before = *next;
    *next = g_fake.next_value;
    if (g_fake.during) g_fake.during();
    if (g_fake.answer != ANVIL_OK) {
        *next = g_fake.old_core ? nullptr : before;
        if (out != nullptr) *out = nullptr;
        return g_fake.answer;
    }
    if (out != nullptr) *out = handle_of(++g_fake.handles);
    return ANVIL_OK;
}

// As the core after anvil#495: a failed swap leaves the cell as it was.
AnvilResult fake_swap(AnvilPlugin*, AnvilSymbol, void*, void** previous, AnvilChange** out) {
    void* const before = *previous;
    *previous = g_fake.previous_value;
    if (g_fake.during) g_fake.during();
    if (g_fake.answer != ANVIL_OK) {
        *previous = before;
        if (out != nullptr) *out = nullptr;
        return g_fake.answer;
    }
    if (out != nullptr) *out = handle_of(++g_fake.handles);
    return ANVIL_OK;
}

AnvilResult fake_remove(AnvilPlugin*, AnvilChange*) {
    ++g_fake.removed;
    return ANVIL_OK;
}

// The last line logged and the handle it was logged with.
AnvilPlugin* g_logged_by = nullptr;
std::string g_logged;
void fake_log(AnvilPlugin* self, AnvilLogLevel, const char* text) {
    g_logged_by = self;
    g_logged = text;
}

// Callbacks the SDK's adapters registered, with the handle of the call.
struct Registered {
    AnvilPlugin* by;
    AnvilEventCallback event;
    AnvilCpuCallback cpu;
    void* context;
};
std::vector<Registered> g_registered;
AnvilResult fake_mid_hook_at(AnvilPlugin* self, void*, const void*, size_t, AnvilCpuCallback callback, void* user,
                             AnvilChange** out) {
    g_registered.push_back({self, nullptr, callback, user});
    *out = handle_of(++g_fake.handles);
    return ANVIL_OK;
}
void run_registered(size_t i) {
    const Registered& r = g_registered.at(i);
    if (r.event != nullptr) {
        r.event("test.event", nullptr, r.context);
    } else {
        AnvilCpuContext cpu{};
        r.cpu(&cpu, r.context);
    }
}

AnvilResult fake_begin(AnvilPlugin*) { return ANVIL_OK; }
AnvilResult fake_commit(AnvilPlugin* owner) {
    if (g_fake.fail_commit_of != nullptr) return owner == g_fake.fail_commit_of ? g_fake.commit : ANVIL_OK;
    return g_fake.commit;
}

AnvilPlugin* const kModule = reinterpret_cast<AnvilPlugin*>(static_cast<uintptr_t>(0x40D));
AnvilPlugin* g_module_asked_by = nullptr;
AnvilResult fake_module(AnvilPlugin* self, const char*, AnvilPlugin** out) {
    g_module_asked_by = self;
    *out = kModule;
    return ANVIL_OK;
}

// A service table as a newer header declares it; an older provider's ends
// after `first`.
struct TestService {
    uint32_t size;
    int (*first)(int);
    int (*second)(int, int);
};
int service_first(int x) { return x * 2; }
int service_second(int x, int y) { return x + y; }
// A service with capabilities (ADR 0024): it has 1 and 3.
struct CapableService {
    uint32_t size;
    int (*first)(int);
    int (*supports)(uint32_t);
};
int service_supports(uint32_t capability) { return capability == 1 || capability == 3 ? 7 : 0; }
template <class T>
concept AsksSupports = requires(const anvil::Table<T>& t) {
    { t.supports(1u) } -> std::same_as<bool>;
};
void fake_abort(AnvilPlugin*) { ++g_fake.aborts; }

// The last subscription, and the one an unsubscribe named.
struct FakeSubscription {
    AnvilPlugin* self = nullptr;
    std::string event;
    AnvilEventCallback callback = nullptr;
    void* context = nullptr;
};
FakeSubscription g_subscribed, g_unsubscribed;
AnvilResult fake_subscribe(AnvilPlugin* self, const char* event, AnvilEventCallback callback, void* context) {
    g_subscribed = {self, event, callback, context};
    g_registered.push_back({self, callback, nullptr, context});
    return ANVIL_OK;
}
AnvilResult fake_unsubscribe(AnvilPlugin* self, const char* event, AnvilEventCallback callback, void* context) {
    g_unsubscribed = {self, event, callback, context};
    return ANVIL_OK;
}

AnvilGameInfo g_game{};

AnvilHost make_host() {
    AnvilHost h{};
    h.game = &g_game;
    h.size = sizeof(AnvilHost);
    h.api_version = ANVIL_API_VERSION;
    h.log = &fake_log;
    h.hook_function_at = &fake_hook_at;
    h.swap_pointer = &fake_swap;
    h.remove = &fake_remove;
    h.begin_group = &fake_begin;
    h.commit_group = &fake_commit;
    h.abort_group = &fake_abort;
    h.module = &fake_module;
    h.subscribe = &fake_subscribe;
    h.unsubscribe = &fake_unsubscribe;
    h.mid_hook_at = &fake_mid_hook_at;
    return h;
}

const anvil::Slot kSlot{0};

}  // namespace

AnvilHost make_new_host() {
    AnvilHost h = make_host();
    h.anvil_version = "1.26.0";
    return h;
}

anvil_test::Sequence main_sequence() {
    static const AnvilHost host = make_host();  // no version: treated as 1.25.0 or older
    static const AnvilHost new_host = make_new_host();
    anvil::detail::g_host.store(&host);
    anvil::detail::g_self.store(reinterpret_cast<AnvilPlugin*>(&g_fake));
    const anvil::Host h;
    int fakes[1] = {};
    void* const address = &fakes[0];

    co_yield "hook: a failed request on a reused hook leaves next as the removed change had it";
    anvil_test::guarded([&] {
        for (const bool old_core : {true, false}) {
            g_fake = {};
            g_fake.old_core = old_core;
            anvil::detail::g_host.store(old_core ? &host : &new_host);
            anvil::FunctionHook<int(int)> hook;
            h.hook_at(hook, address, &detour);
            CHECK((hook.active() && hook.next_pointer() == &game_fn && hook.next(1) == 2));
            hook.remove();
            CHECK((!hook.active() && g_fake.removed == 1));
            // A thread still inside the removed detour calls next(): it must stay the old chain.
            g_fake.answer = ANVIL_ERROR_INTERNAL;
            g_fake.next_value = reinterpret_cast<void*>(&other_fn);
            bool threw = false;
            try {
                h.hook_at(hook, address, &detour);
            } catch (const anvil::Error& e) {
                threw = e.result() == ANVIL_ERROR_INTERNAL;
            }
            CHECK(threw);
            CHECK((hook.next_pointer() == &game_fn && hook.next(1) == 2));
            CHECK(!hook.active());
            // Free again: a later request succeeds and takes its own next.
            g_fake.answer = ANVIL_OK;
            h.hook_at(hook, address, &detour);
            CHECK((hook.active() && hook.next_pointer() == &other_fn));
            hook.remove();
        }
        anvil::detail::g_host.store(&host);
    });

    co_yield "hook: a reused hook has its new next as soon as the change is enabled (Anvil after 1.25.0)";
    anvil_test::guarded([&] {
        g_fake = {};
        g_fake.old_core = false;
        anvil::detail::g_host.store(&new_host);
        anvil::FunctionHook<int(int)> hook;
        h.hook_at(hook, address, &detour);
        hook.remove();
        // A game thread enters the detour while the request on the reused hook
        // runs: it reads the new change's next, not the removed one's.
        g_fake.next_value = reinterpret_cast<void*>(&other_fn);
        Fn seen = nullptr;
        g_fake.during = [&] { seen = hook.next_pointer(); };
        h.hook_at(hook, address, &detour);
        CHECK((seen == &other_fn && hook.next_pointer() == &other_fn && hook.active()));
        hook.remove();
        anvil::detail::g_host.store(&host);
    });

    co_yield "restores_next: Anvil after 1.25.0";
    anvil_test::guarded([&] {
        AnvilHost v = make_host();
        for (const char* old : {"", "1", "1.25", "1.25.0", "1.24.9", "1.9.99", "0.99.0", "x.y.z", "1.25.x"}) {
            v.anvil_version = old;
            CHECK(!anvil::detail::restores_next(v));
        }
        for (const char* later : {"1.25.1", "1.26.0", "1.26.0-beta.1", "2.0.0", "1.100.0"}) {
            v.anvil_version = later;
            CHECK(anvil::detail::restores_next(v));
        }
        v.anvil_version = nullptr;
        CHECK(!anvil::detail::restores_next(v));
    });

    co_yield "hook: a detour the game enters as soon as a first change is enabled already has next";
    anvil_test::guarded([&] {
        g_fake = {};
        anvil::FunctionHook<int(int)> hook;
        // Inside the request, after Anvil wrote next: when the core enables the
        // change, a game thread may call the detour before the request returns.
        Fn seen = nullptr;
        g_fake.during = [&] { seen = hook.next_pointer(); };
        h.hook_at(hook, address, &detour);
        CHECK((seen == &game_fn && hook.next_pointer() == &game_fn && hook.next(1) == 2));
        hook.remove();
        // A first request that fails leaves the hook empty.
        anvil::FunctionHook<int(int)> fresh;
        g_fake.during = {};
        g_fake.answer = ANVIL_ERROR_INTERNAL;
        bool threw = false;
        try {
            h.hook_at(fresh, address, &detour);
        } catch (const anvil::Error& e) {
            threw = e.result() == ANVIL_ERROR_INTERNAL;
        }
        CHECK((threw && fresh.next_pointer() == nullptr && !fresh.active()));
    });

    co_yield "hook: a second request while one runs is refused and leaves the first alone";
    anvil_test::guarded([&] {
        g_fake = {};
        anvil::FunctionHook<int(int)> hook;
        std::string refused;
        g_fake.during = [&] {
            g_fake.during = nullptr;
            try {
                h.hook_at(hook, address, &detour);
            } catch (const anvil::Error& e) {
                refused = e.what();
            }
            CHECK(hook.active());  // held by the running request
        };
        h.hook_at(hook, address, &detour);
        CHECK(refused == "hook_function_at: the hook object is in use; remove() it first");
        CHECK((hook.active() && g_fake.handles == 1 && g_fake.removed == 0));
        // remove() while a request holds the object does nothing; afterwards it removes.
        g_fake.during = [&] {
            g_fake.during = nullptr;
            hook.remove();
        };
        hook.remove();
        CHECK((g_fake.removed == 1 && !hook.active()));
    });

    co_yield "hook: a request refused before it reaches Anvil frees the object";
    anvil_test::guarded([&] {
        g_fake = {};
        anvil::FunctionHook<int(int)> hook;
        anvil::detail::g_host.store(nullptr);
        bool threw = false;
        try {
            h.hook_at(hook, address, &detour);
        } catch (const anvil::Error& e) {
            threw = e.result() == ANVIL_ERROR_WRONG_PHASE;
        }
        anvil::detail::g_host.store(&host);
        CHECK((threw && !hook.active()));
        h.hook_at(hook, address, &detour);
        CHECK(hook.active());
    });

    co_yield "swap: one request at a time, and a failed one frees the object";
    anvil_test::guarded([&] {
        g_fake = {};
        anvil::PointerSwap<int(int)> swap;
        h.swap(swap, kSlot, &detour);
        CHECK((swap.active() && swap.previous() == &game_fn));
        swap.remove();
        CHECK((!swap.active() && g_fake.removed == 1));
        g_fake.answer = ANVIL_ERROR_INTERNAL;
        g_fake.previous_value = reinterpret_cast<void*>(&other_fn);
        bool threw = false;
        try {
            h.swap(swap, kSlot, &detour);
        } catch (const anvil::Error&) {
            threw = true;
        }
        CHECK((threw && !swap.active() && swap.previous() == &game_fn));
        g_fake.answer = ANVIL_OK;
        std::string refused;
        g_fake.during = [&] {
            g_fake.during = nullptr;
            try {
                h.swap(swap, kSlot, &detour);
            } catch (const anvil::Error& e) {
                refused = e.what();
            }
        };
        h.swap(swap, kSlot, &detour);
        CHECK(refused == "swap_pointer: the hook object is in use; remove() it first");
        CHECK((swap.active() && swap.previous() == &other_fn && g_fake.handles == 2));
    });

    co_yield "hook: destroying the object removes its change";
    anvil_test::guarded([&] {
        g_fake = {};
        {
            anvil::FunctionHook<int(int)> hook;
            h.hook_at(hook, address, &detour);
        }
        CHECK(g_fake.removed == 1);
    });

    co_yield "group: a group whose changes are dropped frees the hooks it filled";
    anvil_test::guarded([&] {
        g_fake = {};
        anvil::FunctionHook<int(int)> kept;  // filled before the group: not the group's
        h.hook_at(kept, address, &detour);
        anvil::FunctionHook<int(int)> hook;
        anvil::PointerSwap<int(int)> swap;
        // The body throws: Anvil drops what it requested.
        bool threw = false;
        try {
            h.group([&] {
                h.hook_at(hook, address, &detour);
                h.swap(swap, kSlot, &detour);
                throw anvil::Error(ANVIL_ERROR_INVALID_ARGUMENT, "the body failed");
            });
        } catch (const anvil::Error&) {
            threw = true;
        }
        CHECK((threw && g_fake.aborts == 1));
        CHECK((!hook.active() && !swap.active() && kept.active()));
        // Anvil refuses the commit (enabling failed: none enabled).
        g_fake.commit = ANVIL_ERROR_CONFLICT;
        threw = false;
        try {
            h.group([&] { h.hook_at(hook, address, &detour); });
        } catch (const anvil::Error& e) {
            threw = e.result() == ANVIL_ERROR_CONFLICT;
        }
        CHECK((threw && !hook.active()));
        // A hook destroyed in the body leaves nothing for the group to touch.
        g_fake.commit = ANVIL_ERROR_CONFLICT;
        try {
            h.group([&] {
                anvil::FunctionHook<int(int)> local;
                h.hook_at(local, address, &detour);
            });
        } catch (const anvil::Error&) {
        }
        // Committed: the hook keeps its change, and a later failed group leaves it.
        g_fake.commit = ANVIL_OK;
        h.group([&] { h.hook_at(hook, address, &detour); });
        CHECK(hook.active());
        try {
            h.group([] { throw anvil::Error(ANVIL_ERROR_INVALID_ARGUMENT, "nothing requested"); });
        } catch (const anvil::Error&) {
        }
        CHECK((hook.active() && kept.active()));
        const int removed = g_fake.removed;
        hook.remove();
        kept.remove();
        CHECK(g_fake.removed == removed + 2);
    });

    co_yield "game: the hash reads empty until the host sets it, and from an older host (S4, #545)";
    anvil_test::guarded([&] {
        g_game = {};
        g_game.size = sizeof(AnvilGameInfo);
        CHECK(h.game_sha256().empty());
        g_game.sha256 = "9AD3EFE1";
        CHECK(h.game_sha256() == "9AD3EFE1");
        g_game.size = offsetof(AnvilGameInfo, sha256);
        CHECK(h.game_sha256().empty());
    });

    co_yield "group: a hook filled on another thread in a dropped group is freed (anvil#533)";
    anvil_test::guarded([&] {
        g_fake = {};
        anvil::FunctionHook<int(int)> mine;
        anvil::FunctionHook<int(int)> theirs;
        bool threw = false;
        try {
            h.group([&] {
                h.hook_at(mine, address, &detour);
                // A thread the body started (or a panel click) requests on the same host.
                std::thread([&] { h.hook_at(theirs, address, &detour); }).join();
                throw anvil::Error(ANVIL_ERROR_INVALID_ARGUMENT, "the body failed");
            });
        } catch (const anvil::Error&) {
            threw = true;
        }
        CHECK((threw && g_fake.aborts == 1));
        CHECK((!mine.active() && !theirs.active()));
        // Both take a new request.
        h.hook_at(theirs, address, &detour);
        CHECK(theirs.active());
        theirs.remove();
    });

    co_yield "group: a module's hook is not part of the plugin's group (anvil#533)";
    anvil_test::guarded([&] {
        g_fake = {};
        const std::optional<anvil::Host> m = h.module("drill_all");
        CHECK((m.has_value() && m->self() == kModule));
        anvil::FunctionHook<int(int)> plugin_hook;
        anvil::FunctionHook<int(int)> module_hook;
        try {
            h.group([&] {
                h.hook_at(plugin_hook, address, &detour);
                m->hook_at(module_hook, address, &detour);  // the module's own change, enabled at once
                throw anvil::Error(ANVIL_ERROR_INVALID_ARGUMENT, "the body failed");
            });
        } catch (const anvil::Error&) {
        }
        CHECK((!plugin_hook.active() && module_hook.active()));
        module_hook.remove();
    });

    co_yield "group: a module's group inside the plugin's keeps the plugin's record (anvil#533)";
    anvil_test::guarded([&] {
        g_fake = {};
        const std::optional<anvil::Host> m = h.module("drill_all");
        anvil::FunctionHook<int(int)> before;  // the plugin's, before the module's group
        anvil::FunctionHook<int(int)> module_hook;
        anvil::FunctionHook<int(int)> after;  // the plugin's, after it
        // The module's group commits, the plugin's fails: only the plugin's hooks are freed.
        g_fake.commit = ANVIL_ERROR_CONFLICT;
        g_fake.fail_commit_of = h.self();
        bool threw = false;
        try {
            h.group([&] {
                h.hook_at(before, address, &detour);
                m->group([&] { m->hook_at(module_hook, address, &detour); });
                h.hook_at(after, address, &detour);
            });
        } catch (const anvil::Error& e) {
            threw = e.result() == ANVIL_ERROR_CONFLICT;
        }
        CHECK((threw && !before.active() && !after.active() && module_hook.active()));
        module_hook.remove();
        // The module's group fails inside the plugin's, which commits: only the module's hook is freed.
        g_fake.fail_commit_of = kModule;
        threw = false;
        h.group([&] {
            h.hook_at(before, address, &detour);
            try {
                m->group([&] { m->hook_at(module_hook, address, &detour); });
            } catch (const anvil::Error& e) {
                threw = e.result() == ANVIL_ERROR_CONFLICT;
            }
            h.hook_at(after, address, &detour);
        });
        CHECK((threw && before.active() && after.active() && !module_hook.active()));
        before.remove();
        after.remove();
    });

    co_yield "subscribe: the Subscription ends what it subscribed; an Anvil before 1.29.0 keeps it";
    anvil_test::guarded([&] {
        int calls = 0;
        const anvil::Subscription sub = h.module("m")->subscribe("x.e", [&] { ++calls; });
        CHECK((g_subscribed.self == kModule && g_subscribed.event == "x.e" && g_subscribed.callback != nullptr));
        g_subscribed.callback("x.e", nullptr, g_subscribed.context);
        CHECK(calls == 1);
        CHECK(sub.end() == ANVIL_OK);
        CHECK((g_unsubscribed.self == kModule && g_unsubscribed.event == "x.e" &&
              g_unsubscribed.callback == g_subscribed.callback && g_unsubscribed.context == g_subscribed.context));
        CHECK(anvil::Subscription{}.end() == ANVIL_ERROR_INVALID_ARGUMENT);
        h.subscribe("x.f", [](const void*) {});  // the value may be dropped: the subscription stays
        static AnvilHost old_host = make_host();
        old_host.size = static_cast<uint32_t>(offsetof(AnvilHost, unsubscribe));
        anvil::detail::g_host.store(&old_host);
        g_unsubscribed = {};
        const anvil::Subscription kept = h.subscribe("x.g", [] {});
        CHECK((kept.end() == ANVIL_ERROR_UNSUPPORTED && g_unsubscribed.callback == nullptr));
        anvil::detail::g_host.store(&host);
    });

    co_yield "Table: reads and calls only what the provider's table has";
    anvil_test::guarded([&] {
        const auto unsupported = [](auto&& body) {
            try {
                body();
            } catch (const anvil::Error& e) {
                return e.result() == ANVIL_ERROR_UNSUPPORTED && std::string(e.what()).starts_with("test.service");
            }
            return false;
        };
        // An older provider: its table ends after `first`.
        const TestService older{static_cast<uint32_t>(offsetof(TestService, second)), &service_first, nullptr};
        const anvil::Table<TestService> t(&older, "test.service");
        CHECK((t && t.size() == offsetof(TestService, second) && t.get() == nullptr && t.data() == &older));
        CHECK((t.has(&TestService::first) && !t.has(&TestService::second)));
        CHECK((t.read(&TestService::size) == older.size && !t.read(&TestService::second).has_value()));
        CHECK(t.call(&TestService::first, 21) == 42);
        CHECK(unsupported([&] { t.call(&TestService::second, 1, 2); }));
        // A table as long as the header's, with a hole.
        const TestService whole{sizeof(TestService), nullptr, &service_second};
        const anvil::Table<TestService> w(&whole, "test.service");
        CHECK((w.get() == &whole && !w.has(&TestService::first) && w.has(&TestService::second)));
        CHECK((w.call(&TestService::second, 40, 2) == 42 && unsupported([&] { w.call(&TestService::first, 1); })));
        // No table.
        const anvil::Table<TestService> none(nullptr, "test.service");
        CHECK((!none && none.size() == 0 && !none.has(&TestService::first)));
        CHECK(unsupported([&] { none.call(&TestService::first, 1); }));
    });

    co_yield "Table: supports asks the provider's supports, and says no for a provider without it";
    anvil_test::guarded([&] {
        // Only a table type with `supports` has the call.
        static_assert(!AsksSupports<TestService> && AsksSupports<CapableService>);
        const CapableService whole{sizeof(CapableService), &service_first, &service_supports};
        const anvil::Table<CapableService> w(&whole, "test.capable");
        CHECK((w.supports(1) && !w.supports(2) && w.supports(3) && !w.supports(0)));
        // A provider older than the rule: its table ends before `supports`.
        const CapableService older{static_cast<uint32_t>(offsetof(CapableService, supports)), &service_first,
                                   &service_supports};
        CHECK(!anvil::Table<CapableService>(&older).supports(1));
        // A hole where the function would be, and no table.
        const CapableService hole{sizeof(CapableService), &service_first, nullptr};
        CHECK((!anvil::Table<CapableService>(&hole).supports(1) && !anvil::Table<CapableService>().supports(1)));
    });

    co_yield "Table: supports answers for an anvil-game older than its `supports` (#821)";
    anvil_test::guarded([&] {
        // Any function: it is never called.
        const auto some = [](auto& field) {
            field = reinterpret_cast<std::remove_reference_t<decltype(field)>>(&service_first);
        };
        AnvilGameService game{};
        some(game.main_menu);
        some(game.out_of_sync);
        some(game.restart);
        const auto supports = [&](uint32_t size, uint32_t capability) {
            game.size = size;
            return anvil::Table<AnvilGameService>(&game).supports(capability);
        };
        const uint32_t first = offsetof(AnvilGameService, main_menu);
        CHECK((supports(first, ANVIL_GAME_CAN_EVENT_READY) && supports(first, ANVIL_GAME_CAN_EVENT_FRAME) &&
              supports(first, ANVIL_GAME_CAN_EVENT_SESSION) && !supports(first, ANVIL_GAME_CAN_EVENT_MAIN_MENU)));
        const uint32_t v1_28 = offsetof(AnvilGameService, supports);
        for (const uint32_t event : {ANVIL_GAME_CAN_EVENT_MAIN_MENU, ANVIL_GAME_CAN_EVENT_OOS, ANVIL_GAME_CAN_EVENT_DAY,
                                     ANVIL_GAME_CAN_EVENT_MONTH, ANVIL_GAME_CAN_EVENT_YEAR, ANVIL_GAME_CAN_EVENT_PLAYER,
                                     ANVIL_GAME_CAN_EVENT_WAR, ANVIL_GAME_CAN_EVENT_PENDING}) {
            CHECK((supports(v1_28, event) && !supports(first, event)));
        }
        CHECK((!supports(v1_28, 0) && !supports(v1_28, ANVIL_GAME_CAN_EVENT_PROVINCE_OWNER)));
        CHECK(!anvil::Table<AnvilGameService>().supports(ANVIL_GAME_CAN_EVENT_READY));  // no table
        // A table with `supports` answers for itself.
        game.supports = [](uint32_t capability) { return capability == ANVIL_GAME_CAN_EVENT_SAVE ? 1 : 0; };
        CHECK((supports(sizeof(game), ANVIL_GAME_CAN_EVENT_SAVE) && !supports(sizeof(game), ANVIL_GAME_CAN_EVENT_READY)));

        AnvilGameWorldService world{};
        some(world.province_key);
        world.size = static_cast<uint32_t>(offsetof(AnvilGameWorldService, supports));
        const anvil::Table<AnvilGameWorldService> w(&world);
        CHECK((w.supports(ANVIL_GAME_WORLD_CAN_PROVINCE_HRE) && w.supports(ANVIL_GAME_WORLD_CAN_PROVINCE_CITY) &&
              w.supports(ANVIL_GAME_WORLD_CAN_PROVINCE_COASTAL) && !w.supports(ANVIL_GAME_WORLD_CAN_PROVINCE_STATE)));
        world.size = static_cast<uint32_t>(offsetof(AnvilGameWorldService, province_key));
        CHECK(!anvil::Table<AnvilGameWorldService>(&world).supports(ANVIL_GAME_WORLD_CAN_PROVINCE_HRE));

        AnvilGameCommandsService commands{};
        commands.size = static_cast<uint32_t>(offsetof(AnvilGameCommandsService, supports));
        const auto posts = [&](uint32_t version, uint32_t capability) {
            return anvil::Table<AnvilGameCommandsService>(&commands, {}, version).supports(capability);
        };
        CHECK((posts(1, ANVIL_GAME_COMMANDS_CAN_SPLIT) && !posts(1, ANVIL_GAME_COMMANDS_CAN_EVENT_OPTION)));
        CHECK((posts(2, ANVIL_GAME_COMMANDS_CAN_EVENT_OPTION) && !posts(2, ANVIL_GAME_COMMANDS_CAN_SPEED)));
        CHECK((posts(3, ANVIL_GAME_COMMANDS_CAN_SUPPRESS_AREA) && !posts(3, ANVIL_GAME_COMMANDS_CAN_EXPLORE_SEA) && !posts(3, 0)));
    });

    co_yield "Host{}: inside a callback a module's host registered it acts for the module";
    anvil_test::guarded([&] {
        g_fake = {};
        g_registered.clear();
        AnvilPlugin* const plugin = anvil::detail::self();
        const std::optional<anvil::Host> m = h.module("drill_all");
        AnvilPlugin* in_module = nullptr;
        AnvilPlugin* in_plugin = nullptr;
        AnvilPlugin* after_nested = nullptr;
        AnvilPlugin* later = nullptr;
        AnvilPlugin* in_mid_hook = nullptr;
        m->subscribe("test.module", [&] {  // [0]
            in_module = anvil::Host{}.self();
            anvil::Host{}.subscribe("test.later", [&] { later = anvil::Host{}.self(); });  // [3], the module's
            (void)anvil::Host{}.module("drill_all");  // asked as the plugin: a module has no modules
            run_registered(1);  // the plugin's handler, run inside the module's
            after_nested = anvil::Host{}.self();
            throw std::runtime_error("the module's handler failed");
        });
        h.subscribe("test.plugin", [&] { in_plugin = anvil::Host{}.self(); });  // [1]
        const anvil::Change mid = m->mid_hook_at(address, [&] { in_mid_hook = anvil::Host{}.self(); });  // [2]
        g_logged_by = nullptr;
        run_registered(0);
        CHECK((in_module == kModule && in_plugin == plugin && after_nested == kModule));
        CHECK(g_module_asked_by == plugin);
        // The adapter logged the exception as the module's.
        CHECK((g_logged_by == kModule && g_logged.find("the module's handler failed") != std::string::npos));
        // Registered from the module's code: the module's call and the module's callback.
        CHECK((g_registered.size() == 4 && g_registered[2].by == kModule && g_registered[3].by == kModule));
        run_registered(2);
        run_registered(3);
        CHECK((in_mid_hook == kModule && later == kModule));
        // Outside any callback, and in the plugin's own: the plugin.
        CHECK(anvil::Host{}.self() == plugin);
        run_registered(1);
        CHECK(in_plugin == plugin);
    });
    co_return 0;
}

ANVIL_SEQUENCE(main_steps, main_sequence(),
    "hook: a failed request on a reused hook leaves next as the removed change had it",
    "hook: a reused hook has its new next as soon as the change is enabled (Anvil after 1.25.0)",
    "restores_next: Anvil after 1.25.0",
    "hook: a detour the game enters as soon as a first change is enabled already has next",
    "hook: a second request while one runs is refused and leaves the first alone",
    "hook: a request refused before it reaches Anvil frees the object",
    "swap: one request at a time, and a failed one frees the object",
    "hook: destroying the object removes its change",
    "group: a group whose changes are dropped frees the hooks it filled",
    "game: the hash reads empty until the host sets it, and from an older host (S4, #545)",
    "group: a hook filled on another thread in a dropped group is freed (anvil#533)",
    "group: a module's hook is not part of the plugin's group (anvil#533)",
    "group: a module's group inside the plugin's keeps the plugin's record (anvil#533)",
    "subscribe: the Subscription ends what it subscribed; an Anvil before 1.29.0 keeps it",
    "Table: reads and calls only what the provider's table has",
    "Table: supports asks the provider's supports, and says no for a provider without it",
    "Table: supports answers for an anvil-game older than its `supports` (#821)",
    "Host{}: inside a callback a module's host registered it acts for the module");
TEST_CASE("hook: a failed request on a reused hook leaves next as the removed change had it", "[cpp_sdk_tests]") { main_steps.step("hook: a failed request on a reused hook leaves next as the removed change had it"); }
TEST_CASE("hook: a reused hook has its new next as soon as the change is enabled (Anvil after 1.25.0)", "[cpp_sdk_tests]") { main_steps.step("hook: a reused hook has its new next as soon as the change is enabled (Anvil after 1.25.0)"); }
TEST_CASE("restores_next: Anvil after 1.25.0", "[cpp_sdk_tests]") { main_steps.step("restores_next: Anvil after 1.25.0"); }
TEST_CASE("hook: a detour the game enters as soon as a first change is enabled already has next", "[cpp_sdk_tests]") { main_steps.step("hook: a detour the game enters as soon as a first change is enabled already has next"); }
TEST_CASE("hook: a second request while one runs is refused and leaves the first alone", "[cpp_sdk_tests]") { main_steps.step("hook: a second request while one runs is refused and leaves the first alone"); }
TEST_CASE("hook: a request refused before it reaches Anvil frees the object", "[cpp_sdk_tests]") { main_steps.step("hook: a request refused before it reaches Anvil frees the object"); }
TEST_CASE("swap: one request at a time, and a failed one frees the object", "[cpp_sdk_tests]") { main_steps.step("swap: one request at a time, and a failed one frees the object"); }
TEST_CASE("hook: destroying the object removes its change", "[cpp_sdk_tests]") { main_steps.step("hook: destroying the object removes its change"); }
TEST_CASE("group: a group whose changes are dropped frees the hooks it filled", "[cpp_sdk_tests]") { main_steps.step("group: a group whose changes are dropped frees the hooks it filled"); }
TEST_CASE("game: the hash reads empty until the host sets it, and from an older host (S4, #545)", "[cpp_sdk_tests]") { main_steps.step("game: the hash reads empty until the host sets it, and from an older host (S4, #545)"); }
TEST_CASE("group: a hook filled on another thread in a dropped group is freed (anvil#533)", "[cpp_sdk_tests]") { main_steps.step("group: a hook filled on another thread in a dropped group is freed (anvil#533)"); }
TEST_CASE("group: a module's hook is not part of the plugin's group (anvil#533)", "[cpp_sdk_tests]") { main_steps.step("group: a module's hook is not part of the plugin's group (anvil#533)"); }
TEST_CASE("group: a module's group inside the plugin's keeps the plugin's record (anvil#533)", "[cpp_sdk_tests]") { main_steps.step("group: a module's group inside the plugin's keeps the plugin's record (anvil#533)"); }
TEST_CASE("subscribe: the Subscription ends what it subscribed; an Anvil before 1.29.0 keeps it", "[cpp_sdk_tests]") { main_steps.step("subscribe: the Subscription ends what it subscribed; an Anvil before 1.29.0 keeps it"); }
TEST_CASE("Table: reads and calls only what the provider's table has", "[cpp_sdk_tests]") { main_steps.step("Table: reads and calls only what the provider's table has"); }
TEST_CASE("Table: supports asks the provider's supports, and says no for a provider without it", "[cpp_sdk_tests]") { main_steps.step("Table: supports asks the provider's supports, and says no for a provider without it"); }
TEST_CASE("Table: supports answers for an anvil-game older than its `supports` (#821)", "[cpp_sdk_tests]") { main_steps.step("Table: supports answers for an anvil-game older than its `supports` (#821)"); }
TEST_CASE("Host{}: inside a callback a module's host registered it acts for the module", "[cpp_sdk_tests]") { main_steps.step("Host{}: inside a callback a module's host registered it acts for the module"); }

