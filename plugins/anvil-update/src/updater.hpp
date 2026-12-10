#pragma once

// The updater behind anvil-update.updater (src/update/updater_service.h): a
// state machine over anvil_update's check(), run() and retry_rolled_back() on
// a worker thread of its own, so the game's threads never wait for the
// network or the disk. The plugin (plugin.cpp) makes one for the process and
// never destroys it; the tests drive one with a fake network.
#include "core/trusted_list.hpp"
#include "update/plugin_update.hpp"
#include "update/update.hpp"
#include "update/updater_service.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace anvil_update {

struct UpdaterConfig {
    std::filesystem::path game_dir;  // <EU4>
    std::string running;             // the Anvil of this process
    std::string build;               // the game's build id ("eu4-1.37.5-steam-win64"), "" when unknown
    anvil::update::Fetch fetch;      // https_fetch, the test source, or a test's
    // Tests: keys and signatures_required in place of the build's.
    std::optional<std::vector<anvil::trusted::PublicKey>> keys;
    bool signatures_required = false;
    std::function<uint32_t(const std::filesystem::path& version_dll)> loader_abi_of;  // tests
    bool benchmark = false;       // ANVIL_BENCHMARK: never check or stage
    bool auto_available = false;  // the build knows a catalog signing key
    // Before the first request: called once on the worker; false when the
    // network cannot be used (winhttp.dll cannot be loaded), with the reason.
    std::function<bool(std::string& why)> network_ready;
    // The team's list a plugin offer is checked against (a withdrawn pin is neither
    // offered nor staged); tests. Unset: this module's trusted::run_copies().freshest(),
    // the list built into this build.
    std::function<std::shared_ptr<const anvil::trusted::List>()> team_list;
    // The status changed: on the thread that changed it, outside the updater's lock.
    std::function<void()> changed;
    // A line for anvil.log, in English: `warning` or info.
    std::function<void(bool warning, const std::string& line)> log;
};

class Updater {
public:
    explicit Updater(UpdaterConfig config);
    ~Updater();  // cancels and joins the worker (the tests)
    Updater(const Updater&) = delete;
    Updater& operator=(const Updater&) = delete;

    void status(AnvilUpdateStatus* out) const;
    AnvilResult check(uint32_t mode, bool by_player);
    AnvilResult update_now();
    AnvilResult cancel();
    uint32_t notes(std::string_view language, AnvilUpdateNoteLine line, void* context) const;
    AnvilResult retry_rolled_back();
    // The catalog plugins' updates of the last check (ADR 0026 point 10).
    uint32_t plugins(AnvilUpdatePlugin* out, uint32_t capacity) const;
    AnvilResult stage_plugin(std::string_view id);

    // anvil-game.ready: a check asked for before it starts now. The plugin
    // calls it at load when anvil-game is not there or is ready already.
    void game_ready();

    // Tests: waits until the worker has nothing to do.
    void wait_idle();

private:
    enum class Job { None, Check, Update, Retry, StagePlugin };

    // Under the lock: hands `job` to the worker (started at the first job).
    void start_locked(Job job);
    void run_worker();
    void do_check(uint32_t mode, bool by_player);
    void do_update();
    void do_retry();
    // After the pin, in the same check: catalog/plugins.json and its updates.
    void check_plugins(const anvil::update::Options& o);
    void do_stage_plugin(const std::string& id);
    std::shared_ptr<const anvil::trusted::List> team_list() const;
    bool network_usable();
    anvil::update::Options options(bool by_player) const;
    // Changes the status under the lock and tells the subscribers after it.
    template <class F> void change(F&& mutate);
    void log(bool warning, const std::string& line) const;

    UpdaterConfig config_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;  // a job or the stop for the worker
    std::condition_variable idle_;  // the worker finished its job
    std::thread worker_;
    Job job_ = Job::None;
    uint32_t job_mode_ = 0;
    bool job_by_player_ = false;
    bool busy_ = false;  // a job is queued or runs
    bool stop_ = false;
    bool ready_ = false;          // anvil-game.ready seen (or no anvil-game)
    bool waiting_check_ = false;  // a check asked for before ready
    bool checked_ = false;        // the start's own check was asked for
    bool recheck_ = false;        // the mode changed while a check ran: act on mode_ when it ends
    bool network_checked_ = false;
    std::string network_error_;
    std::atomic<bool> cancel_{false};

    // What status() reports.
    AnvilUpdatePhase phase_ = ANVIL_UPDATE_IDLE;
    uint64_t generation_ = 0;
    uint32_t mode_ = ANVIL_UPDATE_MODE_OFF;
    bool by_player_ = false;
    anvil::update::Step step_ = anvil::update::Step::Download;
    uint64_t done_ = 0, total_ = 0;
    anvil::update::Outcome failure_;
    bool newer_ = false;  // the last check found a newer version
    bool pin_signed_ = false;
    bool automatic_job_ = false;  // the Update job was started by `auto`, not by update_now()
    int64_t sequence_ = 0;
    std::string latest_;
    std::string retried_;  // the version "Try again" switched back to
    std::map<std::string, std::vector<std::string>> notes_;
    // A catalog plugin's update, as plugins() reports it.
    struct PluginOffer {
        anvil::catalog::CatalogPlugin plugin;  // the catalog's entry, for stage_plugin
        std::string installed;
        AnvilUpdatePluginState state = ANVIL_UPDATE_PLUGIN_OFFERED;
        anvil::update::Outcome failure;
        uint64_t done = 0, total = 0;
    };
    std::vector<PluginOffer> plugins_;
    std::string job_plugin_;  // the id of a StagePlugin job
    anvil::update::InstallState install_;
    // install_.pending, and current.toml cannot be replaced here (anvil#865): read once at the start.
    bool rollback_off_ = false;
};

}  // namespace anvil_update
