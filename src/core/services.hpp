#pragma once

#include <anvil/anvil_plugin.h>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace anvil {

// Named, versioned services and synchronous events shared by plugins (design §9).
class ServiceBus {
public:
    AnvilResult register_service(const std::string& owner, const std::string& name, uint32_t version,
                                 const void* service);
    const void* get_service(const std::string& name, uint32_t version) const;
    std::vector<std::string> describe() const;

    // A subscription of `owner`, the name of a plugin's or a module's handle.
    AnvilResult subscribe(std::string_view owner, std::string_view event, AnvilEventCallback callback,
                          void* context);
    // Ends the earliest subscription of `owner` with this event, callback and
    // context; NOT_FOUND when there is none. No call of it starts on this
    // thread once it returns, also in a publish under way (a callback may end
    // its own or a later subscription); a publish under way on another thread
    // may still call it once.
    AnvilResult unsubscribe(std::string_view owner, std::string_view event, AnvilEventCallback callback,
                            void* context);

    // Calls the subscribers in subscription order on the calling thread and
    // returns how many it called. It skips a subscription whose owner is
    // suspended or that ended, checked just before each call, so a callback
    // that suspends or resumes a plugin acts on the calls after it. It neither
    // allocates nor copies the list: it holds the list as it was when the
    // publish began, so a subscription made meanwhile is not called.
    size_t publish(std::string_view event, const void* payload);
    // Only `owner`'s subscriptions, also while it is suspended: Anvil's events
    // about that one handle (anvil.suspended, anvil.resumed).
    size_t publish_to(std::string_view owner, std::string_view event, const void* payload);

    // The gameplay policy's state of a handle (design §13): while it is
    // suspended, publish skips its subscriptions.
    void set_suspended(std::string_view owner, bool suspended);
    bool suspended(std::string_view owner) const;

    // Drops services and subscriptions of a plugin that failed to load.
    void remove_owner(const std::string& owner);

    // A subscription to an event of a plugin that `loaded` does not name: no
    // plugin publishes it at this start. One per owner and event, in the
    // order of the events' names; Anvil's own events are not listed.
    struct Unheard {
        std::string owner;
        std::string event;
        std::string publisher;  // the plugin id the name starts with
    };
    std::vector<Unheard> unheard(const std::function<bool(std::string_view publisher)>& loaded) const;

private:
    struct Service {
        std::string owner;
        const void* pointer;
    };
    // One per handle name, kept for the process, so a subscription can point at it.
    struct Owner {
        explicit Owner(std::string_view n) : name(n) {}
        std::string name;
        std::atomic<bool> suspended{false};
    };
    struct Subscription {
        Owner* owner;
        AnvilEventCallback callback;
        void* context;
        std::atomic<bool> active{true};
    };
    // An event's subscriptions: replaced, never changed, so a publish holds
    // one without a lock. Names are kept for the process (their c_str() is
    // what callbacks get).
    using List = std::vector<std::shared_ptr<Subscription>>;

    Owner& owner_locked(std::string_view name);
    std::shared_ptr<const List> list_of(std::string_view event, const char** name) const;

    mutable std::shared_mutex mutex_;
    std::map<std::pair<std::string, uint32_t>, Service> services_;
    std::map<std::string, std::unique_ptr<Owner>, std::less<>> owners_;
    std::map<std::string, std::shared_ptr<const List>, std::less<>> events_;
};

// "<owner>.<name>" with lower-case letters, digits, '-', '_' and '.' after the
// dot: the services and events a plugin may publish (design §9).
bool is_valid_service_name(std::string_view owner, std::string_view name);

// Anvil's own events (anvil_plugin.h, anvil_benchmark.h).
bool is_anvil_event(std::string_view event);

// Why neither Anvil nor any plugin can publish `event`: an "anvil." name Anvil
// does not have, or a name not of the form "<plugin-id>.<name>". Empty when
// one can.
std::string unpublishable_event(std::string_view event);

}  // namespace anvil
