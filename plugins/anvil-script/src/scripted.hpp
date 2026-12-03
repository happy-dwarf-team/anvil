// anvil-script: a mod's scripted effects, run by a gameplay plugin
// (docs/adr/0018-scripted-effect-runs.md). No game knowledge: the checks of a
// run in the header's order, which callback of which plugin this thread is
// in, the seed of a run, and the table of the effects already built. The
// plugin asks the core for the caller's manifest and passes the answers in.
#pragma once

#include <anvil/anvil_script.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace anvil_script {

constexpr std::size_t kMaxArguments = 16;
constexpr std::size_t kMaxName = 63;
constexpr std::size_t kMaxArgumentValue = 255;
constexpr int kMaxRunDepth = 4;
constexpr std::size_t kMaxBuilt = 256;

// A scripted effect's name: [A-Za-z0-9_.-], 1-63 bytes.
bool valid_effect_name(std::string_view name);
// An argument's name: [A-Za-z0-9_], 1-63 bytes.
bool valid_argument_name(std::string_view name);
// An argument's value: [A-Za-z0-9_.:@-], 1-255 bytes. Nothing that could
// close the block it is put into, start a comment or name another argument.
bool valid_argument_value(std::string_view value);
// A country's tag: three of [A-Z0-9].
bool valid_tag(std::string_view tag);

// The callback of a plugin that anvil-script is inside on this thread.
enum class Callback { DayEnd, Execute, Describe };

struct Frame {
    const AnvilPlugin* owner = nullptr;
    Callback callback = Callback::Describe;
    std::uint32_t seed = 0;   // what the runs of this callback derive theirs from
    std::uint32_t runs = 0;   // the runs started in this callback
    int depth = 0;            // the runs open on this thread around this callback
    Frame* outer = nullptr;
};

// The innermost callback on this thread; nullptr outside every callback.
Frame* current_frame() noexcept;

// While one lives, this thread is inside `owner`'s callback.
class InCallback {
public:
    InCallback(const AnvilPlugin* owner, Callback callback, std::uint32_t seed) noexcept;
    ~InCallback();
    InCallback(const InCallback&) = delete;
    InCallback& operator=(const InCallback&) = delete;

private:
    Frame frame_;
};

// While one lives, a run is open on this thread: a callback the game makes
// from inside it is one level deeper.
class InRun {
public:
    InRun() noexcept;
    ~InRun();
    InRun(const InRun&) = delete;
    InRun& operator=(const InRun&) = delete;
};

// The runs open on this thread.
int open_runs() noexcept;

// What a run asks for, once checked.
struct RunRequest {
    std::string effect;
    std::vector<std::pair<std::string, std::string>> arguments;
    int province = 0;       // above 0: the scope is this province
    char country[4] = {};   // else this country
    std::string key;        // the built effect's key: the name and the arguments
    std::uint32_t seed = 0;
};

// The checks of run that need no game, in the header's order; `why` names the
// reason of a refusal for the log. `known` and `affects_gameplay` come from
// anvil.control. On ANVIL_OK the frame has counted the run and `out` holds it.
AnvilResult check_run(bool known, bool affects_gameplay, const AnvilPlugin* self, const AnvilScriptRun* run,
                      Frame* frame, RunRequest& out, std::string& why);

// The seed of a Day end's runs, from the date as the game keeps it.
std::uint32_t day_seed(std::int32_t hours) noexcept;
// The seed of one run: the callback's seed, the run's place in the callback
// and its target. Never negative as an int.
std::uint32_t run_seed(std::uint32_t callback_seed, std::uint32_t sequence, int province,
                       std::string_view country) noexcept;

// The effects already built, by key. An effect in use is never given up.
// Not thread-safe: the plugin locks around it.
class BuiltTable {
public:
    explicit BuiltTable(std::size_t capacity = kMaxBuilt) : capacity_(capacity) {}

    // The effect for a key, marked in use; nullptr when there is none.
    void* acquire(const std::string& key);
    // No longer in use.
    void release(const std::string& key) noexcept;
    // Keeps a new effect, in use. `evicted` gets the effect that had to go to
    // make room (the one unused longest), or nullptr. False when the table is
    // full of effects in use: the caller keeps the effect to itself.
    bool add(const std::string& key, void* effect, void*& evicted);
    std::size_t size() const noexcept { return entries_.size(); }

private:
    struct Built {
        void* effect = nullptr;
        std::uint64_t used = 0;
        int in_use = 0;
    };
    std::size_t capacity_;
    std::uint64_t clock_ = 0;
    std::unordered_map<std::string, Built> entries_;
};

}  // namespace anvil_script
