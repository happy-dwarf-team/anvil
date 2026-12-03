#include "triggers.hpp"

#include "scripted.hpp"

#include <cstring>

namespace anvil_script {

bool valid_trigger_text(std::string_view text, std::string& why) {
    if (text.size() > kMaxTriggerText) {
        why = "the text is longer than 16384 bytes";
        return false;
    }
    long depth = 0;
    bool quoted = false, comment = false;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte != '\t' && byte != '\n' && byte != '\r' && (byte < 0x20 || byte > 0x7E)) {
            why = "the text holds a byte that is not printable ASCII, a tab or a line break";
            return false;
        }
        if (comment) {
            if (c == '\n' || c == '\r') comment = false;
            continue;
        }
        if (quoted) {
            if (c == '"') quoted = false;
            continue;
        }
        if (c == '#') {
            comment = true;
        } else if (c == '"') {
            quoted = true;
        } else if (c == '{') {
            ++depth;
        } else if (c == '}') {
            if (--depth < 0) {
                why = "a closing brace without its opening one";
                return false;
            }
        }
    }
    if (quoted) {
        why = "a quote that is not closed";
        return false;
    }
    if (depth != 0) {
        why = "an opening brace without its closing one";
        return false;
    }
    return true;
}

bool valid_trigger_source(std::string_view source) {
    if (source.empty() || source.size() > kMaxTriggerSource) return false;
    for (const char c : source) {
        if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E) return false;
    }
    return true;
}

namespace {

std::string_view tag_of(const char (&tag)[4]) {
    return std::string_view(tag, strnlen(tag, sizeof tag));
}

}  // namespace

AnvilResult check_trigger_scope(const AnvilScriptTriggerScope& scope, TriggerScope& out, std::string& why) {
    const std::string_view country = tag_of(scope.country);
    const std::string_view root = tag_of(scope.root);
    if (scope.province < 0 || (scope.province > 0) == !country.empty()) {
        why = "not exactly one of a province and a country";
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    if (!country.empty() && !valid_tag(country)) {
        why = "a country that is not three of [A-Z0-9]";
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    if (!root.empty() && !valid_tag(root)) {
        why = "a root that is not three of [A-Z0-9]";
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    out = TriggerScope{};
    out.province = scope.province;
    std::memcpy(out.country, country.data(), country.size());
    std::memcpy(out.root, root.data(), root.size());
    return ANVIL_OK;
}

bool TriggerTable::room_for(const void* owner) const {
    std::lock_guard lock(mutex_);
    const auto it = owned_.find(owner);
    return it == owned_.end() || it->second < per_owner_;
}

bool TriggerTable::add(const void* owner, void* trigger) {
    std::lock_guard lock(mutex_);
    const auto it = owned_.find(owner);
    if ((it != owned_.end() && it->second >= per_owner_) || entries_.count(trigger) != 0) return false;
    entries_.emplace(trigger, Compiled{owner, 0, false});
    ++owned_[owner];
    return true;
}

void* TriggerTable::acquire(const void* owner, const void* trigger) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(trigger);
    if (it == entries_.end() || it->second.owner != owner || it->second.released) return nullptr;
    ++it->second.in_use;
    return const_cast<void*>(trigger);
}

void* TriggerTable::finish(const void* trigger) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(trigger);
    if (it == entries_.end()) return nullptr;
    if (--it->second.in_use > 0 || !it->second.released) return nullptr;
    entries_.erase(it);
    return const_cast<void*>(trigger);
}

void* TriggerTable::release(const void* owner, const void* trigger) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(trigger);
    if (it == entries_.end() || it->second.owner != owner || it->second.released) return nullptr;
    auto owned = owned_.find(owner);
    if (owned != owned_.end() && --owned->second == 0) owned_.erase(owned);
    if (it->second.in_use > 0) {
        it->second.released = true;
        return nullptr;
    }
    entries_.erase(it);
    return const_cast<void*>(trigger);
}

std::size_t TriggerTable::size() const {
    std::lock_guard lock(mutex_);
    std::size_t live = 0;
    for (const auto& entry : entries_) live += entry.second.released ? 0 : 1;
    return live;
}

std::size_t TriggerTable::count(const void* owner) const {
    std::lock_guard lock(mutex_);
    const auto it = owned_.find(owner);
    return it == owned_.end() ? 0 : it->second;
}

}  // namespace anvil_script
