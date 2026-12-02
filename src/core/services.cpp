#include "services.hpp"

#include "plugin_id.hpp"

#include <anvil/anvil_benchmark.h>

#include <algorithm>
#include <array>

namespace anvil {

bool is_valid_service_name(std::string_view owner, std::string_view name) {
    // "<owner-id>.<service>" — a plugin can only publish under its own id.
    if (name.size() <= owner.size() + 1 || !name.starts_with(owner) || name[owner.size()] != '.') return false;
    for (size_t i = owner.size() + 1; i < name.size(); ++i) {
        const char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) return false;
    }
    return true;
}

bool is_anvil_event(std::string_view event) {
    static constexpr std::array<std::string_view, 4> kEvents = {
        ANVIL_EVENT_PLUGINS_LOADED, ANVIL_EVENT_SUSPENDED, ANVIL_EVENT_RESUMED, ANVIL_BENCHMARK_EVENT_QUIT};
    return std::find(kEvents.begin(), kEvents.end(), event) != kEvents.end();
}

std::string unpublishable_event(std::string_view event) {
    if (event.starts_with("anvil.")) {
        if (is_anvil_event(event)) return {};
        return "Anvil publishes no event of this name, and \"anvil.\" names are Anvil's";
    }
    const size_t dot = event.find('.');
    if (dot == std::string_view::npos || !is_valid_plugin_id(event.substr(0, dot)) ||
        !is_valid_service_name(event.substr(0, dot), event)) {
        return "a plugin publishes only names of the form <plugin-id>.<name> (lower-case letters, digits, '-', '_' "
               "and '.')";
    }
    return {};
}

AnvilResult ServiceBus::register_service(const std::string& owner, const std::string& name, uint32_t version,
                                         const void* service) {
    if (service == nullptr || version == 0 || !is_valid_service_name(owner, name)) return ANVIL_ERROR_INVALID_ARGUMENT;
    if (*static_cast<const uint32_t*>(service) < sizeof(uint32_t)) return ANVIL_ERROR_INVALID_ARGUMENT;  // size field
    std::unique_lock lock(mutex_);
    const auto key = std::make_pair(name, version);
    if (services_.contains(key)) return ANVIL_ERROR_ALREADY_EXISTS;
    services_.emplace(key, Service{owner, service});
    return ANVIL_OK;
}

const void* ServiceBus::get_service(const std::string& name, uint32_t version) const {
    std::shared_lock lock(mutex_);
    const auto it = services_.find(std::make_pair(name, version));
    return it == services_.end() ? nullptr : it->second.pointer;
}

std::vector<std::string> ServiceBus::describe() const {
    std::shared_lock lock(mutex_);
    std::vector<std::string> out;
    for (const auto& [key, s] : services_) {
        out.push_back(key.first + " v" + std::to_string(key.second) + " (" + s.owner + ")");
    }
    return out;
}

ServiceBus::Owner& ServiceBus::owner_locked(std::string_view name) {
    auto it = owners_.find(name);
    if (it == owners_.end()) it = owners_.emplace(std::string(name), std::make_unique<Owner>(name)).first;
    return *it->second;
}

AnvilResult ServiceBus::subscribe(std::string_view owner, std::string_view event, AnvilEventCallback callback,
                                  void* context) {
    if (event.empty() || callback == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
    std::unique_lock lock(mutex_);
    auto subscription = std::make_shared<Subscription>();
    subscription->owner = &owner_locked(owner);
    subscription->callback = callback;
    subscription->context = context;
    auto it = events_.find(event);
    if (it == events_.end()) it = events_.emplace(std::string(event), nullptr).first;
    auto list = it->second ? std::make_shared<List>(*it->second) : std::make_shared<List>();
    list->push_back(std::move(subscription));
    it->second = std::move(list);
    return ANVIL_OK;
}

AnvilResult ServiceBus::unsubscribe(std::string_view owner, std::string_view event, AnvilEventCallback callback,
                                    void* context) {
    if (event.empty() || callback == nullptr) return ANVIL_ERROR_INVALID_ARGUMENT;
    std::unique_lock lock(mutex_);
    const auto it = events_.find(event);
    if (it == events_.end() || !it->second) return ANVIL_ERROR_NOT_FOUND;
    const List& old = *it->second;
    const auto match = std::find_if(old.begin(), old.end(), [&](const std::shared_ptr<Subscription>& s) {
        return s->owner->name == owner && s->callback == callback && s->context == context;
    });
    if (match == old.end()) return ANVIL_ERROR_NOT_FOUND;
    // A publish that holds the old list checks the flag before the call.
    (*match)->active.store(false, std::memory_order_release);
    auto list = std::make_shared<List>();
    list->reserve(old.size() - 1);
    for (auto s = old.begin(); s != old.end(); ++s) {
        if (s != match) list->push_back(*s);
    }
    it->second = std::move(list);
    return ANVIL_OK;
}

std::shared_ptr<const ServiceBus::List> ServiceBus::list_of(std::string_view event, const char** name) const {
    std::shared_lock lock(mutex_);
    const auto it = events_.find(event);
    if (it == events_.end()) return nullptr;
    *name = it->first.c_str();
    return it->second;  // a reference count, not a copy of the list
}

size_t ServiceBus::publish(std::string_view event, const void* payload) {
    const char* name = nullptr;
    const auto list = list_of(event, &name);
    if (!list) return 0;
    size_t called = 0;
    for (const auto& s : *list) {
        if (!s->active.load(std::memory_order_acquire) || s->owner->suspended.load(std::memory_order_acquire)) {
            continue;
        }
        s->callback(name, payload, s->context);
        ++called;
    }
    return called;
}

size_t ServiceBus::publish_to(std::string_view owner, std::string_view event, const void* payload) {
    const char* name = nullptr;
    const auto list = list_of(event, &name);
    if (!list) return 0;
    size_t called = 0;
    for (const auto& s : *list) {
        if (s->owner->name != owner || !s->active.load(std::memory_order_acquire)) continue;
        s->callback(name, payload, s->context);
        ++called;
    }
    return called;
}

void ServiceBus::set_suspended(std::string_view owner, bool suspended) {
    std::unique_lock lock(mutex_);
    owner_locked(owner).suspended.store(suspended, std::memory_order_release);
}

bool ServiceBus::suspended(std::string_view owner) const {
    std::shared_lock lock(mutex_);
    const auto it = owners_.find(owner);
    return it != owners_.end() && it->second->suspended.load(std::memory_order_acquire);
}

void ServiceBus::remove_owner(const std::string& owner) {
    std::unique_lock lock(mutex_);
    std::erase_if(services_, [&](const auto& item) { return item.second.owner == owner; });
    for (auto& [event, list] : events_) {
        if (!list) continue;
        auto kept = std::make_shared<List>();
        for (const auto& s : *list) {
            if (s->owner->name == owner) {
                s->active.store(false, std::memory_order_release);
            } else {
                kept->push_back(s);
            }
        }
        if (kept->size() != list->size()) list = std::move(kept);
    }
}

std::vector<ServiceBus::Unheard> ServiceBus::unheard(
    const std::function<bool(std::string_view publisher)>& loaded) const {
    std::shared_lock lock(mutex_);
    std::vector<Unheard> out;
    for (const auto& [event, list] : events_) {
        if (!list || list->empty() || event.starts_with("anvil.")) continue;
        const size_t dot = event.find('.');
        if (dot == std::string::npos) continue;  // no plugin can publish it: subscribe warned
        const std::string publisher = event.substr(0, dot);
        if (loaded(publisher)) continue;
        std::vector<const std::string*> owners;
        for (const auto& s : *list) {
            if (std::find(owners.begin(), owners.end(), &s->owner->name) != owners.end()) continue;
            owners.push_back(&s->owner->name);
            out.push_back({s->owner->name, event, publisher});
        }
    }
    return out;
}

}  // namespace anvil
