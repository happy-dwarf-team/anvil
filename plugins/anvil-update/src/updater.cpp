#include "updater.hpp"

#include "core/versions.hpp"
#include "update/files.hpp"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>

namespace anvil_update {
namespace {

namespace fs = std::filesystem;
using anvil::update::Error;
using anvil::update::Step;

void copy_text(char (&to)[ANVIL_UPDATE_VERSION_CHARS], const std::string& from) {
    const size_t n = std::min(from.size(), sizeof(to) - 1);
    std::memcpy(to, from.data(), n);
    to[n] = '\0';
}

void copy_message(char (&to)[ANVIL_UPDATE_MESSAGE_CHARS], const std::string& from) {
    size_t n = std::min(from.size(), sizeof(to) - 1);
    // Not in the middle of a UTF-8 sequence.
    while (n > 0 && n < from.size() && (static_cast<unsigned char>(from[n]) & 0xC0) == 0x80) --n;
    std::memcpy(to, from.data(), n);
    to[n] = '\0';
}

const char* mode_name(uint32_t mode) {
    return mode == ANVIL_UPDATE_MODE_AUTO ? "auto" : mode == ANVIL_UPDATE_MODE_NOTIFY ? "notify" : "off";
}

}  // namespace

std::string url_file_name(std::string_view url) {
    const size_t query = url.find_first_of("?#");
    if (query != std::string_view::npos) url = url.substr(0, query);
    const size_t slash = url.find_last_of('/');
    const std::string_view name = slash == std::string_view::npos ? url : url.substr(slash + 1);
    if (name.empty() || name == "." || name == ".." || name.find_first_of("\\:") != std::string_view::npos) return {};
    return std::string(name);
}

anvil::update::Fetch folder_fetch(fs::path folder) {
    return [folder = std::move(folder)](const std::string& url, uint64_t limit, anvil::update::FetchKind,
                                        const anvil::update::Sink& sink) {
        anvil::update::FetchResult out;
        const std::string name = url_file_name(url);
        std::error_code ec;
        const fs::path file = name.empty() ? fs::path() : folder / anvil::update::detail::widen(name);
        if (name.empty() || !fs::is_regular_file(file, ec)) {
            out.http_status = 404;
            out.error = "the test source has no file for " + url;
            return out;
        }
        if (fs::file_size(file, ec) > limit || ec) {
            out.error = "the test source's " + name + " is larger than expected";
            return out;
        }
        std::ifstream in(file, std::ios::binary);
        std::string piece(64 * 1024, '\0');
        while (in) {
            in.read(piece.data(), static_cast<std::streamsize>(piece.size()));
            const std::streamsize got = in.gcount();
            if (got <= 0) break;
            if (!sink(std::string_view(piece.data(), static_cast<size_t>(got)))) {
                out.cancelled = true;
                return out;
            }
        }
        if (in.bad()) {
            out.error = "the test source's " + name + " cannot be read";
            return out;
        }
        out.ok = true;
        return out;
    };
}

Updater::Updater(UpdaterConfig config) : config_(std::move(config)) {
    if (!config_.game_dir.empty()) install_ = anvil::update::read_state(config_.game_dir);
}

Updater::~Updater() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
        cancel_.store(true);
    }
    wake_.notify_all();
    if (worker_.joinable()) worker_.join();
}

void Updater::log(bool warning, const std::string& line) const {
    if (config_.log) config_.log(warning, line);
}

template <class F> void Updater::change(F&& mutate) {
    {
        std::lock_guard lock(mutex_);
        mutate();
        ++generation_;
    }
    if (config_.changed) config_.changed();
}

void Updater::status(AnvilUpdateStatus* out) const {
    if (out == nullptr) return;
    AnvilUpdateStatus s{};
    {
        std::lock_guard lock(mutex_);
        s.phase = phase_;
        s.generation = generation_;
        s.mode = mode_;
        s.step = static_cast<uint32_t>(step_);
        s.done = done_;
        s.total = total_;
        s.error = static_cast<uint32_t>(failure_.error);
        s.win32 = failure_.win32;
        s.http_status = failure_.http_status;
        s.by_player = by_player_ ? 1 : 0;
        s.auto_available = config_.auto_available ? 1 : 0;
        s.pin_signed = pin_signed_ ? 1 : 0;
        s.pending = install_.pending ? 1 : 0;
        s.sequence = sequence_;
        copy_text(s.running, config_.running);
        copy_text(s.installed, install_.current);
        copy_text(s.previous, install_.previous);
        copy_text(s.rolled_back_from, install_.rolled_back_from);
        copy_text(s.latest, latest_);
        copy_text(s.staged, !retried_.empty() ? retried_ : install_.update.staged);
        copy_text(s.loader_waiting, install_.update.loader_waiting);
        copy_text(s.declined, install_.update.declined);
        copy_message(s.message, failure_.message);
    }
    const uint32_t size = std::min<uint32_t>(out->size, sizeof(s));
    s.size = size;
    std::memcpy(out, &s, size);
}

AnvilResult Updater::check(uint32_t mode, bool by_player) {
    if (mode > ANVIL_UPDATE_MODE_AUTO) return ANVIL_ERROR_INVALID_ARGUMENT;
    std::string line;
    bool told = false;
    {
        std::unique_lock lock(mutex_);
        if (busy_) {
            // A check under way answers this one too; an update or a retry is not a check.
            return job_ == Job::Check || phase_ == ANVIL_UPDATE_CHECKING ? ANVIL_OK : ANVIL_ERROR_WRONG_PHASE;
        }
        if (!by_player && checked_) return ANVIL_OK;  // once per start
        checked_ = true;
        mode_ = mode;
        by_player_ = by_player;
        if (mode == ANVIL_UPDATE_MODE_OFF || config_.benchmark) {
            phase_ = ANVIL_UPDATE_OFF;
            waiting_check_ = false;  // a check asked for before ready is off now too
            ++generation_;
            told = true;
            line = config_.benchmark ? "update check: none in a benchmark start (ANVIL_BENCHMARK)"
                                     : "update check: updates are off, nothing is sent";
        } else if (!ready_) {
            waiting_check_ = true;  // game_ready() starts it
        } else {
            start_locked(Job::Check);
            told = true;
        }
    }
    if (!line.empty()) log(false, line);
    if (told && config_.changed) config_.changed();
    return ANVIL_OK;
}

AnvilResult Updater::update_now() {
    {
        std::lock_guard lock(mutex_);
        if (busy_ || !newer_ || (phase_ != ANVIL_UPDATE_NEWER && phase_ != ANVIL_UPDATE_FAILED)) {
            return ANVIL_ERROR_WRONG_PHASE;
        }
        start_locked(Job::Update);
    }
    if (config_.changed) config_.changed();
    return ANVIL_OK;
}

AnvilResult Updater::cancel() {
    std::lock_guard lock(mutex_);
    if (!busy_) return ANVIL_ERROR_NOT_FOUND;
    cancel_.store(true);
    return ANVIL_OK;
}

AnvilResult Updater::retry_rolled_back() {
    {
        std::lock_guard lock(mutex_);
        if (busy_) return ANVIL_ERROR_WRONG_PHASE;
        if (install_.rolled_back_from.empty()) return ANVIL_ERROR_NOT_FOUND;
        start_locked(Job::Retry);
    }
    if (config_.changed) config_.changed();
    return ANVIL_OK;
}

uint32_t Updater::notes(std::string_view language, AnvilUpdateNoteLine line, void* context) const {
    std::vector<std::string> lines;
    {
        std::lock_guard lock(mutex_);
        auto found = notes_.find(std::string(language));
        if (found == notes_.end() || found->second.empty()) found = notes_.find("en");
        if (found != notes_.end()) lines = found->second;
    }
    if (line != nullptr) {
        for (const std::string& l : lines) line(l.c_str(), context);
    }
    return static_cast<uint32_t>(lines.size());
}

void Updater::game_ready() {
    bool started = false;
    {
        std::lock_guard lock(mutex_);
        ready_ = true;
        if (waiting_check_ && !busy_) {
            waiting_check_ = false;
            start_locked(Job::Check);
            started = true;
        }
    }
    if (started && config_.changed) config_.changed();
}

void Updater::wait_idle() {
    std::unique_lock lock(mutex_);
    idle_.wait(lock, [this] { return !busy_ && !waiting_check_; });
}

void Updater::start_locked(Job job) {
    job_ = job;
    job_mode_ = mode_;
    job_by_player_ = by_player_;
    busy_ = true;
    cancel_.store(false);
    ++generation_;
    if (job == Job::Check) {
        phase_ = ANVIL_UPDATE_CHECKING;
    } else if (job == Job::Update) {
        phase_ = ANVIL_UPDATE_RUNNING;
        step_ = Step::Download;
        done_ = 0;
        total_ = 0;
        failure_ = {};
    }
    if (!worker_.joinable()) {
        worker_ = std::thread([this] { run_worker(); });
    } else {
        wake_.notify_all();
    }
}

void Updater::run_worker() {
    for (;;) {
        Job job;
        uint32_t mode;
        bool by_player;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stop_ || job_ != Job::None; });
            if (stop_) return;
            job = job_;
            mode = job_mode_;
            by_player = job_by_player_;
            job_ = Job::None;
        }
        // A thread of its own: an exception that left it would end the game.
        try {
            switch (job) {
            case Job::Check: do_check(mode, by_player); break;
            case Job::Update: do_update(); break;
            case Job::Retry: do_retry(); break;
            case Job::None: break;
            }
        } catch (const std::exception& e) {
            try {
                log(true, std::string("update: stopped by an error: ") + e.what());
                change([&] {
                    phase_ = ANVIL_UPDATE_FAILED;
                    anvil::update::set_failure(failure_, Error::FileError, e.what());
                });
            } catch (...) {
            }
        } catch (...) {
        }
        {
            std::lock_guard lock(mutex_);
            busy_ = job_ != Job::None;
        }
        idle_.notify_all();
    }
}

bool Updater::network_usable() {
    if (!network_checked_) {
        network_checked_ = true;
        if (config_.network_ready && !config_.network_ready(network_error_) && network_error_.empty()) {
            network_error_ = "the network cannot be used";
        }
    }
    return network_error_.empty();
}

anvil::update::Options Updater::options(bool by_player) const {
    anvil::update::Options o;
    o.game_dir = config_.game_dir;
    // Every request honours cancel(): the sink stops the transfer.
    o.fetch = [fetch = config_.fetch, this](const std::string& url, uint64_t limit, anvil::update::FetchKind kind,
                                           const anvil::update::Sink& sink) {
        return fetch(url, limit, kind, [&](std::string_view piece) { return !cancel_.load() && sink(piece); });
    };
    // Automatic updates are step U5 of ADR 0026: until then every mode reads
    // the pin as "Update now" does, from main.
    o.trust = anvil::update::PinTrust::FromMain;
    o.running = config_.running;
    {
        // The installed version, or this process's in a folder without current.toml.
        o.installed = install_.current.empty() ? config_.running : install_.current;
    }
    o.keys = config_.keys;
    o.signatures_required = config_.signatures_required;
    o.loader_abi_of = config_.loader_abi_of;
    o.by_player = by_player;
    return o;
}

void Updater::do_check(uint32_t mode, bool by_player) {
    if (!network_usable()) {
        log(true, "update check: " + network_error_);
        change([&] {
            phase_ = ANVIL_UPDATE_FAILED;
            anvil::update::set_failure(failure_, Error::Offline, network_error_);
        });
        return;
    }
    anvil::update::Options o;
    {
        std::lock_guard lock(mutex_);
        o = options(by_player);
    }
    log(false, std::string("update check (") + mode_name(mode) + (by_player ? ", asked by the player" : "") +
                   "): reading the Anvil pin");
    const anvil::update::CheckResult r = anvil::update::check(o);
    const anvil::update::InstallState install = anvil::update::read_state(config_.game_dir);
    if (!r.log.empty()) log(false, "update check: " + r.log);
    if (!r.ok()) {
        log(true, std::string("update check: ") + anvil::update::error_name(r.error) + ": " + r.message);
    } else if (r.latest.empty()) {
        log(false, "update check: anvil.json pins no release");
    } else {
        log(false, "update check: the pin is Anvil " + r.latest + ", installed " + r.current +
                       (r.newer ? ": newer, offered" : ": not offered"));
    }
    change([&] {
        install_ = install;
        retried_.clear();
        failure_ = static_cast<const anvil::update::Outcome&>(r);
        newer_ = r.ok() && r.newer;
        if (r.ok()) {
            latest_ = r.latest;
            notes_ = r.notes;
            pin_signed_ = r.pin_signed;
            sequence_ = r.sequence;
        }
        phase_ = !r.ok() ? (r.error == Error::Cancelled ? ANVIL_UPDATE_IDLE : ANVIL_UPDATE_FAILED)
                 : newer_ ? ANVIL_UPDATE_NEWER
                          : ANVIL_UPDATE_UP_TO_DATE;
        if (r.error == Error::Cancelled) failure_ = {};
    });
}

void Updater::do_update() {
    if (!network_usable()) {
        change([&] {
            phase_ = ANVIL_UPDATE_FAILED;
            anvil::update::set_failure(failure_, Error::Offline, network_error_);
        });
        return;
    }
    anvil::update::Options o;
    std::string version;
    {
        std::lock_guard lock(mutex_);
        // "Update now" is the player's click (a declined version included).
        o = options(true);
        version = latest_;
    }
    log(false, "update: downloading and staging Anvil " + version);
    using Clock = std::chrono::steady_clock;
    Clock::time_point told{};
    Step told_step = Step::Download;
    const anvil::update::ProgressFn progress = [&](Step step, uint64_t done, uint64_t total) {
        // At most about five changes a second, and each new step and its end.
        const Clock::time_point now = Clock::now();
        const bool tell = step != told_step || done == total || now - told >= std::chrono::milliseconds(200);
        if (!tell) {
            std::lock_guard lock(mutex_);
            step_ = step;
            done_ = done;
            total_ = total;
            return;
        }
        told = now;
        told_step = step;
        change([&] {
            step_ = step;
            done_ = done;
            total_ = total;
        });
    };
    const anvil::update::RunResult r = anvil::update::run(o, progress, cancel_);
    for (const std::string& line : r.log) log(false, "update: " + line);
    const anvil::update::InstallState install = anvil::update::read_state(config_.game_dir);
    if (!r.ok()) {
        log(r.error != Error::Cancelled, std::string("update: ") + anvil::update::error_name(r.error) + ": " + r.message);
    } else if (!r.staged_version.empty()) {
        log(false, "update: Anvil " + r.staged_version + " is staged and starts at the next start");
    }
    change([&] {
        install_ = install;
        retried_.clear();
        failure_ = static_cast<const anvil::update::Outcome&>(r);
        if (r.sequence > 0) sequence_ = r.sequence;
        if (r.error == Error::Cancelled) {
            // The player stopped it: the version is still offered.
            failure_ = {};
            phase_ = newer_ ? ANVIL_UPDATE_NEWER : ANVIL_UPDATE_IDLE;
        } else if (r.ok() && !r.staged_version.empty()) {
            phase_ = ANVIL_UPDATE_STAGED;
            newer_ = false;
        } else if (r.ok() && r.up_to_date) {
            // The pin moved since the check: nothing newer to stage.
            phase_ = ANVIL_UPDATE_UP_TO_DATE;
            newer_ = false;
        } else if (r.ok()) {
            phase_ = ANVIL_UPDATE_UP_TO_DATE;  // already in place (a waiting loader went in)
            newer_ = false;
        } else {
            phase_ = ANVIL_UPDATE_FAILED;
        }
    });
}

void Updater::do_retry() {
    std::string version;
    {
        std::lock_guard lock(mutex_);
        version = install_.rolled_back_from;
    }
    const std::string why = anvil::update::retry_rolled_back(config_.game_dir, version);
    const anvil::update::InstallState install = anvil::update::read_state(config_.game_dir);
    if (why.empty()) {
        log(false, "update: Anvil " + version + " is tried again from the next start");
    } else {
        log(true, "update: cannot try Anvil " + version + " again: " + why);
    }
    change([&] {
        install_ = install;
        if (why.empty()) {
            retried_ = version;
            failure_ = {};
            phase_ = ANVIL_UPDATE_STAGED;
        } else {
            anvil::update::set_failure(failure_, Error::FileError, why);
            phase_ = ANVIL_UPDATE_FAILED;
        }
    });
}

}  // namespace anvil_update
