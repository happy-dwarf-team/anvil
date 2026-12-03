#include "scripted.hpp"

#include <cstring>

namespace anvil_script {
namespace {

bool letter_or_digit(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

template <class Allowed> bool all_of(std::string_view text, std::size_t max, Allowed allowed) {
    if (text.empty() || text.size() > max) return false;
    for (char c : text) {
        if (!allowed(c)) return false;
    }
    return true;
}

// A text of at most `max` bytes; one byte more when it is longer, so the
// check sees it is too long without reading on.
std::string_view bounded(const char* text, std::size_t max) {
    return text == nullptr ? std::string_view() : std::string_view(text, strnlen(text, max + 1));
}

thread_local Frame* t_frame = nullptr;
thread_local int t_runs = 0;

// splitmix64's finalizer.
std::uint64_t mix(std::uint64_t x) noexcept {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

}  // namespace

bool valid_effect_name(std::string_view name) {
    return all_of(name, kMaxName, [](char c) { return letter_or_digit(c) || c == '_' || c == '.' || c == '-'; });
}

bool valid_argument_name(std::string_view name) {
    return all_of(name, kMaxName, [](char c) { return letter_or_digit(c) || c == '_'; });
}

bool valid_argument_value(std::string_view value) {
    return all_of(value, kMaxArgumentValue, [](char c) {
        return letter_or_digit(c) || c == '_' || c == '.' || c == ':' || c == '@' || c == '-';
    });
}

bool valid_tag(std::string_view tag) {
    if (tag.size() != 3) return false;
    for (char c : tag) {
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
    }
    return true;
}

Frame* current_frame() noexcept {
    return t_frame;
}

InCallback::InCallback(const AnvilPlugin* owner, Callback callback, std::uint32_t seed) noexcept {
    frame_.owner = owner;
    frame_.callback = callback;
    frame_.seed = seed;
    frame_.depth = t_runs;
    frame_.outer = t_frame;
    t_frame = &frame_;
}

InCallback::~InCallback() {
    t_frame = frame_.outer;
}

InRun::InRun() noexcept {
    ++t_runs;
}

InRun::~InRun() {
    --t_runs;
}

int open_runs() noexcept {
    return t_runs;
}

AnvilResult check_run(bool known, bool affects_gameplay, const AnvilPlugin* self, const AnvilScriptRun* run,
                      Frame* frame, RunRequest& out, std::string& why) {
    if (self == nullptr || run == nullptr || !known ||
        run->size < offsetof(AnvilScriptRun, country) + sizeof(run->country) || run->effect == nullptr ||
        (run->argument_count != 0 && run->arguments == nullptr)) {
        why = "a NULL argument, an unknown caller or a size that does not cover country";
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    if (!affects_gameplay) {
        why = "the plugin has affects_gameplay = false; only gameplay plugins change the world";
        return ANVIL_ERROR_WRONG_KIND;
    }
    if (frame == nullptr || frame->owner != self || frame->callback == Callback::Describe) {
        why = "a run is allowed only inside the plugin's own Day end callback or its own effect's execute";
        return ANVIL_ERROR_WRONG_PHASE;
    }
    if (run->argument_count > kMaxArguments) {
        why = "more than 16 arguments";
        return ANVIL_ERROR_LIMIT;
    }
    if (frame->depth >= kMaxRunDepth) {
        why = "a run from inside a run, more than 4 deep";
        return ANVIL_ERROR_LIMIT;
    }
    const std::string_view effect = bounded(run->effect, kMaxName);
    if (!valid_effect_name(effect)) {
        why = "a scripted effect's name is [A-Za-z0-9_.-], 1 to 63 bytes";
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    RunRequest request;
    request.effect = effect;
    request.key = request.effect;
    for (std::uint32_t i = 0; i < run->argument_count; ++i) {
        const std::string_view name = bounded(run->arguments[i].name, kMaxName);
        const std::string_view value = bounded(run->arguments[i].value, kMaxArgumentValue);
        if (!valid_argument_name(name) || !valid_argument_value(value)) {
            why = "an argument's name is [A-Za-z0-9_], 1 to 63 bytes, and its value [A-Za-z0-9_.:@-], 1 to 255 bytes";
            return ANVIL_ERROR_INVALID_ARGUMENT;
        }
        for (const auto& earlier : request.arguments) {
            if (earlier.first == name) {
                why = "the same argument twice";
                return ANVIL_ERROR_INVALID_ARGUMENT;
            }
        }
        request.arguments.emplace_back(name, value);
        // The unit separator is in no name and no value.
        request.key += '\x1f';
        request.key += name;
        request.key += '=';
        request.key += value;
    }
    const std::string_view country(run->country, strnlen(run->country, sizeof(run->country)));
    if (run->province < 0 || (run->province > 0) == !country.empty() || (!country.empty() && !valid_tag(country))) {
        why = "a run takes exactly one of a province (its ID, above 0) and a country (its tag, three of [A-Z0-9])";
        return ANVIL_ERROR_INVALID_ARGUMENT;
    }
    request.province = run->province;
    std::memcpy(request.country, country.data(), country.size());
    request.seed = run_seed(frame->seed, frame->runs, request.province, country);
    ++frame->runs;
    out = std::move(request);
    return ANVIL_OK;
}

std::uint32_t day_seed(std::int32_t hours) noexcept {
    return static_cast<std::uint32_t>(mix(static_cast<std::uint32_t>(hours)));
}

std::uint32_t run_seed(std::uint32_t callback_seed, std::uint32_t sequence, int province,
                       std::string_view country) noexcept {
    std::uint64_t x = mix((static_cast<std::uint64_t>(callback_seed) << 32) | sequence);
    x = mix(x ^ static_cast<std::uint32_t>(province));
    for (char c : country) x = mix(x ^ static_cast<unsigned char>(c));
    return static_cast<std::uint32_t>(x) & 0x7FFFFFFFu;
}

void* BuiltTable::acquire(const std::string& key) {
    const auto it = entries_.find(key);
    if (it == entries_.end()) return nullptr;
    it->second.used = ++clock_;
    ++it->second.in_use;
    return it->second.effect;
}

void BuiltTable::release(const std::string& key) noexcept {
    const auto it = entries_.find(key);
    if (it != entries_.end() && it->second.in_use > 0) --it->second.in_use;
}

bool BuiltTable::add(const std::string& key, void* effect, void*& evicted) {
    evicted = nullptr;
    if (entries_.find(key) != entries_.end()) return false;
    if (entries_.size() >= capacity_) {
        auto oldest = entries_.end();
        for (auto it = entries_.begin(); it != entries_.end(); ++it) {
            if (it->second.in_use == 0 && (oldest == entries_.end() || it->second.used < oldest->second.used)) {
                oldest = it;
            }
        }
        if (oldest == entries_.end()) return false;
        evicted = oldest->second.effect;
        entries_.erase(oldest);
    }
    entries_[key] = Built{effect, ++clock_, 1};
    return true;
}

}  // namespace anvil_script
