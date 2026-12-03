// The event bus (design §9, §13): publish without allocating or copying,
// unsubscribe, no delivery to suspended handles, and the names nobody
// publishes. Usage: anvil_event_bus_tests
#include "core/services.hpp"
#include "core/suspension.hpp"
#include "test_support.hpp"

#include <anvil/anvil_benchmark.h>
#include <anvil/anvil_game.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <new>
#include <string>
#include <thread>
#include <vector>

// Every allocation of this process is counted, so a test can check that a
// publish makes none.
namespace {
std::atomic<long long> g_allocations{0};
}

void* operator new(std::size_t size) {
    g_allocations.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(size == 0 ? 1 : size)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {

using namespace anvil;

std::vector<std::string> g_heard;

void record(const char* event, const void*, void* who) {
    g_heard.push_back(std::string(static_cast<const char*>(who)) + ":" + event);
}

void* tag(const char* who) { return const_cast<char*>(who); }

}  // namespace

int main() {
    run("publish neither allocates nor copies, in subscription order", [] {
        ServiceBus bus;
        static int calls = 0;
        static const char* name = nullptr;
        const AnvilEventCallback count = [](const char* event, const void*, void*) {
            ++calls;
            name = event;
        };
        for (int i = 0; i < 16; ++i) CHECK(bus.subscribe("p" + std::to_string(i), "a.frame", count, nullptr) == ANVIL_OK);
        CHECK(bus.subscribe("q", "a.other", count, nullptr) == ANVIL_OK);
        const long long before = g_allocations.load();
        for (int i = 0; i < 1000; ++i) bus.publish("a.frame", nullptr);
        CHECK(bus.publish("a.none", nullptr) == 0);
        CHECK(bus.publish_to("p3", "a.frame", nullptr) == 1);
        CHECK(g_allocations.load() == before);
        CHECK(calls == 16 * 1000 + 1);
        // The callback gets the bus's own copy of the name, valid for the process.
        const std::string local = "a.frame";
        bus.publish(local, nullptr);
        CHECK(name != nullptr && name != local.c_str() && std::string(name) == "a.frame");

        g_heard.clear();
        CHECK(bus.subscribe("x", "a.order", record, tag("1")) == ANVIL_OK);
        CHECK(bus.subscribe("y", "a.order", record, tag("2")) == ANVIL_OK);
        CHECK(bus.subscribe("x", "a.order", record, tag("3")) == ANVIL_OK);
        CHECK(bus.publish("a.order", nullptr) == 3);
        CHECK((g_heard == std::vector<std::string>{"1:a.order", "2:a.order", "3:a.order"}));
    });

    run("unsubscribe: the earliest match, NOT_FOUND after, also from inside a callback", [] {
        ServiceBus bus;
        g_heard.clear();
        CHECK(bus.subscribe("x", "a.e", record, tag("1")) == ANVIL_OK);
        CHECK(bus.subscribe("x", "a.e", record, tag("1")) == ANVIL_OK);  // the same twice: two subscriptions
        CHECK(bus.subscribe("y", "a.e", record, tag("2")) == ANVIL_OK);
        CHECK(bus.unsubscribe("y", "a.e", record, tag("1")) == ANVIL_ERROR_NOT_FOUND);  // another owner's
        CHECK(bus.unsubscribe("x", "a.e", record, tag("2")) == ANVIL_ERROR_NOT_FOUND);  // another context
        CHECK(bus.unsubscribe("x", "a.f", record, tag("1")) == ANVIL_ERROR_NOT_FOUND);  // another event
        CHECK(bus.unsubscribe("x", "a.e", nullptr, tag("1")) == ANVIL_ERROR_INVALID_ARGUMENT);
        CHECK(bus.unsubscribe("x", "a.e", record, tag("1")) == ANVIL_OK);
        CHECK(bus.publish("a.e", nullptr) == 2);
        CHECK(bus.unsubscribe("x", "a.e", record, tag("1")) == ANVIL_OK);
        CHECK(bus.unsubscribe("x", "a.e", record, tag("1")) == ANVIL_ERROR_NOT_FOUND);
        CHECK(bus.publish("a.e", nullptr) == 1);
        CHECK((g_heard == std::vector<std::string>{"1:a.e", "2:a.e", "2:a.e"}));

        // A callback that ends its own subscription and a later one: neither
        // is called again, the later one not even in this publish. One that
        // subscribes during a publish is called from the next one.
        static ServiceBus* inner = nullptr;
        inner = &bus;
        static std::vector<std::string> order;
        order.clear();
        struct Cb {
            static void first(const char*, const void*, void*) {
                order.push_back("first");
                CHECK(inner->unsubscribe("x", "a.g", &Cb::first, nullptr) == ANVIL_OK);
                CHECK(inner->unsubscribe("x", "a.g", &Cb::third, nullptr) == ANVIL_OK);
                CHECK(inner->subscribe("x", "a.g", &Cb::late, nullptr) == ANVIL_OK);
            }
            static void second(const char*, const void*, void*) { order.push_back("second"); }
            static void third(const char*, const void*, void*) { order.push_back("third"); }
            static void late(const char*, const void*, void*) { order.push_back("late"); }
        };
        CHECK(bus.subscribe("x", "a.g", &Cb::first, nullptr) == ANVIL_OK);
        CHECK(bus.subscribe("x", "a.g", &Cb::second, nullptr) == ANVIL_OK);
        CHECK(bus.subscribe("x", "a.g", &Cb::third, nullptr) == ANVIL_OK);
        CHECK(bus.publish("a.g", nullptr) == 2);
        CHECK(bus.publish("a.g", nullptr) == 2);
        CHECK((order == std::vector<std::string>{"first", "second", "second", "late"}));
    });

    run("a suspended handle hears only anvil.suspended and anvil.resumed (design §13)", [] {
        ServiceBus bus;
        g_heard.clear();
        CHECK(bus.subscribe("game", ANVIL_GAME_EVENT_FRAME, record, tag("game")) == ANVIL_OK);
        CHECK(bus.subscribe("game.module", ANVIL_GAME_EVENT_FRAME, record, tag("module")) == ANVIL_OK);
        CHECK(bus.subscribe("game", ANVIL_EVENT_SUSPENDED, record, tag("game")) == ANVIL_OK);
        CHECK(bus.subscribe("game", ANVIL_EVENT_RESUMED, record, tag("game")) == ANVIL_OK);
        CHECK(bus.subscribe("view", ANVIL_GAME_EVENT_FRAME, record, tag("view")) == ANVIL_OK);
        bus.set_suspended("game", true);
        CHECK(bus.suspended("game") && !bus.suspended("game.module") && !bus.suspended("unknown"));
        CHECK(bus.publish(ANVIL_GAME_EVENT_FRAME, nullptr) == 2);
        CHECK(bus.publish(ANVIL_EVENT_SUSPENDED, nullptr) == 0);  // a broadcast skips it too
        CHECK(bus.publish_to("game", ANVIL_EVENT_SUSPENDED, nullptr) == 1);
        bus.set_suspended("game", false);
        CHECK(bus.publish_to("game", ANVIL_EVENT_RESUMED, nullptr) == 1);
        CHECK(bus.publish(ANVIL_GAME_EVENT_FRAME, nullptr) == 3);
        CHECK((g_heard == std::vector<std::string>{"module:anvil-game.frame", "view:anvil-game.frame",
                                                   "game:anvil.suspended", "game:anvil.resumed",
                                                   "game:anvil-game.frame", "module:anvil-game.frame",
                                                   "view:anvil-game.frame"}));

        // Checked at each call: the core's session handler, subscribed first,
        // suspends the plugin, whose own handler in the same publish is skipped;
        // at the end it resumes it and the plugin hears the end.
        static ServiceBus* inner = nullptr;
        inner = &bus;
        struct Session {
            static void core(const char*, const void* payload, void*) {
                inner->set_suspended("game", payload != nullptr);
            }
        };
        ServiceBus& b = bus;
        CHECK(b.subscribe("anvil", ANVIL_GAME_EVENT_SESSION, &Session::core, nullptr) == ANVIL_OK);
        CHECK(b.subscribe("game", ANVIL_GAME_EVENT_SESSION, record, tag("game")) == ANVIL_OK);
        g_heard.clear();
        const int started = 1;
        CHECK(b.publish(ANVIL_GAME_EVENT_SESSION, &started) == 1);
        CHECK(g_heard.empty() && b.suspended("game"));
        CHECK(b.publish(ANVIL_GAME_EVENT_SESSION, nullptr) == 2);
        CHECK((g_heard == std::vector<std::string>{"game:anvil-game.session"}));
    });

    run("suspend_plugin and resume_plugin mark the handle on the bus", [] {
        ServiceBus bus;
        std::vector<uint8_t> memory(0x1000, 0x90);
        ChangeRegistry changes(reinterpret_cast<uintptr_t>(memory.data()), static_cast<uint32_t>(memory.size()));
        const OwnerId p = changes.add_owner("p");
        g_heard.clear();
        CHECK(bus.subscribe("p", "q.tick", record, tag("p")) == ANVIL_OK);
        CHECK(suspend_plugin(changes, bus, p, "p") == ChangeStatus::Ok);
        CHECK(bus.suspended("p") && bus.publish("q.tick", nullptr) == 0);
        CHECK(resume_plugin(changes, bus, p, "p") == ChangeStatus::Ok);
        CHECK(!bus.suspended("p") && bus.publish("q.tick", nullptr) == 1);
    });

    run("publish from several threads while subscriptions change", [] {
        ServiceBus bus;
        static std::atomic<long long> heard{0};
        const AnvilEventCallback count = [](const char*, const void*, void*) { heard.fetch_add(1); };
        CHECK(bus.subscribe("x", "a.tick", count, nullptr) == ANVIL_OK);
        std::atomic<bool> stop{false};
        std::vector<std::thread> publishers;
        for (int t = 0; t < 4; ++t) {
            publishers.emplace_back([&] {
                while (!stop.load()) bus.publish("a.tick", nullptr);
            });
        }
        // At least 2000 changes, and on until the publishers called 10000 times
        // (a minute at most).
        const auto until = std::chrono::steady_clock::now() + std::chrono::minutes(1);
        bool ok = true;
        for (int i = 0; i < 2000 || (heard.load() < 10000 && std::chrono::steady_clock::now() < until); ++i) {
            void* context = reinterpret_cast<void*>(static_cast<uintptr_t>(i + 1));
            ok = ok && bus.subscribe("y", "a.tick", count, context) == ANVIL_OK;
            ok = ok && bus.unsubscribe("y", "a.tick", count, context) == ANVIL_OK;
        }
        stop.store(true);
        CHECK(ok);
        for (auto& t : publishers) t.join();
        CHECK(heard.load() >= 10000);
        CHECK(bus.publish("a.tick", nullptr) == 1);
    });

    run("remove_owner ends a failed plugin's subscriptions and services", [] {
        ServiceBus bus;
        struct Svc {
            uint32_t size;
        } svc{sizeof(Svc)};
        CHECK(bus.register_service("bad", "bad.api", 1, &svc) == ANVIL_OK);
        CHECK(bus.subscribe("bad", "a.e", record, tag("bad")) == ANVIL_OK);
        CHECK(bus.subscribe("good", "a.e", record, tag("good")) == ANVIL_OK);
        bus.remove_owner("bad");
        g_heard.clear();
        CHECK(bus.publish("a.e", nullptr) == 1 && bus.get_service("bad.api", 1) == nullptr);
        CHECK(bus.unsubscribe("bad", "a.e", record, tag("bad")) == ANVIL_ERROR_NOT_FOUND);
    });

    run("names nobody publishes: at subscribe, and after the plugins loaded (design §9)", [] {
        CHECK(unpublishable_event(ANVIL_EVENT_PLUGINS_LOADED).empty());
        CHECK(unpublishable_event(ANVIL_EVENT_SUSPENDED).empty() && unpublishable_event(ANVIL_EVENT_RESUMED).empty());
        CHECK(unpublishable_event(ANVIL_BENCHMARK_EVENT_QUIT).empty());
        CHECK(unpublishable_event(ANVIL_GAME_EVENT_FRAME).empty() && unpublishable_event("smithy.drill_all.ready").empty());
        CHECK(unpublishable_event("anvil.plugin_loaded").starts_with("Anvil publishes no event of this name"));
        CHECK(unpublishable_event("anvil-game").starts_with("a plugin publishes only names of the form"));
        CHECK(!unpublishable_event("Anvil-Game.frame").empty());
        CHECK(!unpublishable_event("anvil_game.frame").empty());  // '_' is no plugin id's
        CHECK(!unpublishable_event("anvil-game.Frame").empty());
        CHECK(!unpublishable_event(".frame").empty() && !unpublishable_event("anvil-game.").empty());

        ServiceBus bus;
        CHECK(bus.subscribe("overlay", ANVIL_GAME_EVENT_FRAME, record, nullptr) == ANVIL_OK);
        CHECK(bus.subscribe("overlay", "anvil-map.shown", record, nullptr) == ANVIL_OK);
        CHECK(bus.subscribe("overlay", "anvil-map.hidden", record, nullptr) == ANVIL_OK);
        CHECK(bus.subscribe("overlay", "anvil-map.hidden", record, tag("again")) == ANVIL_OK);
        CHECK(bus.subscribe("smithy.drill_all", "anvil-map.shown", record, nullptr) == ANVIL_OK);
        CHECK(bus.subscribe("overlay", ANVIL_EVENT_PLUGINS_LOADED, record, nullptr) == ANVIL_OK);
        CHECK(bus.subscribe("overlay", "tongs.gone", record, nullptr) == ANVIL_OK);
        CHECK(bus.unsubscribe("overlay", "tongs.gone", record, nullptr) == ANVIL_OK);
        const auto unheard = bus.unheard([](std::string_view id) { return id == "anvil-game"; });
        CHECK(unheard.size() == 3);
        if (unheard.size() == 3) {
            CHECK(unheard[0].owner == "overlay" && unheard[0].event == "anvil-map.hidden" &&
                  unheard[0].publisher == "anvil-map");
            CHECK(unheard[1].owner == "overlay" && unheard[1].event == "anvil-map.shown");
            CHECK(unheard[2].owner == "smithy.drill_all" && unheard[2].event == "anvil-map.shown");
        }
        CHECK(bus.unheard([](std::string_view) { return true; }).empty());
    });

    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
