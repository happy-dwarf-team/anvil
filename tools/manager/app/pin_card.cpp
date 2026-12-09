// The update card's pinned release (ADR 0026, U3; the update prototype,
// iteration 2): the release catalog/anvil.json pins, while it is newer than
// both the installed Anvil and the one this Manager carries. anvil_update
// downloads it, checks it and stages it beside the installed version (the five
// steps the overlay's notice counts too); then the pinned Manager is
// downloaded and started in this one's place (point 14) and says Done. A
// folder Windows protects gets the new Manager too, which installs its package
// as administrator (Retry as administrator, design §15).
#include "core/log.hpp"
#include "core/semver.hpp"
#include "files.hpp"
#include "i18n/translate.hpp"
#include "manager_app.hpp"
#include "net/release_check.hpp"
#include "platform.hpp"
#include "ui.hpp"
#include "update_card_parts.hpp"

#include <imgui.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <mutex>

namespace anvil::manager {

namespace fs = std::filesystem;
namespace mui = anvil::ui;
using namespace ui;
using namespace card;
using i18n::tr;
using i18n::trf;
using ::anvil::ui::kTextWeak;

struct ManagerApp::PinProgress {
    std::mutex mutex;
    update::Step step = update::Step::Download;
    uint64_t done = 0, total = 0;  // bytes of Download and Unpack
    bool manager = false;          // the Manager's download runs now
    uint64_t manager_done = 0, manager_total = 0;
    std::atomic<bool> cancel{false};
    // The worker's, read once it ended.
    update::RunResult run;
    bool manager_tried = false;
    ManagerDownload download;
    fs::path manager_dir;
};

namespace {

// The player's five steps, as the overlay's notice counts them: staging, the
// loader and the switch are one.
constexpr int kSteps = 5;
int step_index(update::Step step) { return step >= update::Step::Stage ? 4 : static_cast<int>(step); }
// The loader and the switch run to their end once started (update::run).
bool can_cancel(update::Step step) { return step < update::Step::Loader; }

std::string step_name(int index, const std::string& version) {
    switch (index) {
    case 0: return tr("Download");
    case 1: return tr("Check the download");
    case 2: return tr("Unpack");
    case 3: return tr("Check every file");
    default: return trf("Switch to {0} for the next start", {version});
    }
}

// "9.8" below 10 MB, else whole megabytes.
std::string megabytes(uint64_t bytes) {
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    char text[32];
    std::snprintf(text, sizeof text, mb < 10.0 ? "%.1f" : "%.0f", mb);
    return text;
}

// A folder of its own under %TEMP% for the pinned Manager.
fs::path manager_download_dir() {
    wchar_t temp[MAX_PATH + 1] = {};
    if (GetTempPathW(MAX_PATH + 1, temp) == 0) return {};
    const fs::path dir = fs::path(temp) / (L"AnvilManager-update-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                           std::to_wstring(GetTickCount64()));
    return CreateDirectoryW(dir.c_str(), nullptr) ? dir : fs::path();
}

// The words of a failure, as the overlay's notice has them.
struct FailureWords {
    std::string title, line;
    bool nothing_changed = true;  // the "Nothing changed" row
    bool retry = true;            // Try again helps
};
FailureWords failure_words(const update::Outcome& failure, const std::string& to) {
    switch (failure.error) {
    case update::Error::Offline:
    case update::Error::DownloadFailed: return {tr("Can't reach the download"), tr("Check your connection, then try again.")};
    case update::Error::HashMismatch:
    case update::Error::ZipRefused:
    case update::Error::ManifestMismatch:
        return {tr("The download didn't match"), tr("It differs from the file the Anvil team checked, so Anvil deleted it.")};
    case update::Error::PinInvalid:
    case update::Error::PinUnsigned:
        return {tr("The Anvil team's release list can't be read"), tr("It failed its checks, so nothing was downloaded."), true, false};
    case update::Error::WriteDenied:
        return {tr("Windows didn't let Anvil write to the game folder"), tr("The game is in a protected folder, such as Program Files."),
                true, false};
    case update::Error::DiskFull: return {trf("Anvil {0} couldn't be installed", {to}), tr("The disk of the game folder is full.")};
    default: return {trf("Anvil {0} couldn't be installed", {to}), tr("Nothing changed."), false};
    }
}

}  // namespace

std::optional<update::Pin> ManagerApp::shown_pin() const {
    if (screenshot_ && screenshot_->update.starts_with("pin-")) {
        // A made-up pin a minor version above the newest notes the package carries.
        if (!package_) return std::nullopt;
        const std::vector<mui::ReleaseNotes>& releases = package_releases(*package_);
        std::optional<Version> version = Version::parse(releases.empty() ? package_->version : releases.front().version);
        if (!version) return std::nullopt;
        ++version->minor;
        version->patch = 0;
        version->prerelease.clear();
        update::Pin pin;
        pin.version = version->to_string();
        pin.tag = "v" + pin.version;
        pin.package.size = 10276045;  // 9.8 MB
        pin.manager.size = 14680064;
        pin.notes["en"] = {"An entry for Anvil in the game's Esc menu.", "Anvil can update itself, if you choose so.",
                           "A clearer message when the game version doesn't match."};
        return pin;
    }
    if (const update::Pin* pin = pin_offer()) return *pin;
    return std::nullopt;
}

void ManagerApp::start_pin_update(bool stage, bool retry_elevated) {
    if (screenshot_ || pin_run_ || update_run_) return;
    const update::Pin* pin = pin_offer();
    if (pin == nullptr) return;
    // The Manager's own copy is not the game folder's; only staging writes there.
    if (stage && !may_write_now(tr("Nothing changed"))) return;
    PinRun run;
    run.from = snapshot_ && snapshot_->installation ? snapshot_->installation->dll_version : std::string();
    run.to = pin->version;
    run.game = game_;
    run.stage = stage;
    run.retry_elevated = retry_elevated;
    run.manager = update::pin_is_newer(*pin, ANVIL_VERSION);
    run.manager_sha256 = pin->manager.sha256;
    if (!stage && !run.manager) return;
    run.progress = std::make_shared<PinProgress>();
    log_to_folder(ANVIL_LOG_INFO, stage ? "Manager: updating Anvil " + run.from + " to " + run.to + " from the pin"
                                        : "Manager: updating Anvil Manager " + std::string(ANVIL_VERSION) + " to " + run.to + " from the pin");
    run.worker = std::async(std::launch::async, [progress = run.progress, pin = *pin, game = game_, stage, manager = run.manager,
                                                 fetch = update_fetch()] {
        if (stage) {
            update::Options options;
            options.game_dir = game;
            options.fetch = fetch;
            options.trust = update::PinTrust::FromMain;  // a click: the pin from main over HTTPS (point 13)
            options.by_player = true;
            update::RunResult result = update::run(
                options,
                [progress](update::Step step, uint64_t done, uint64_t total) {
                    std::lock_guard lock(progress->mutex);
                    progress->step = step;
                    progress->done = done;
                    progress->total = total;
                },
                progress->cancel);
            const bool go_on = result.ok() && result.version == pin.version;
            std::lock_guard lock(progress->mutex);
            progress->run = std::move(result);
            if (!go_on) return;
        }
        if (!manager) return;
        const fs::path dir = manager_download_dir();
        ManagerDownload got;
        if (dir.empty()) {
            update::set_failure(got, update::Error::FileError, "cannot make a folder for the Manager's download in %TEMP%");
        } else {
            {
                std::lock_guard lock(progress->mutex);
                progress->manager = true;
                progress->manager_total = pin.manager.size;
            }
            got = download_manager(fetch, pin, dir, [progress](uint64_t received, uint64_t total) {
                std::lock_guard lock(progress->mutex);
                progress->manager_done = received;
                progress->manager_total = total;
            });
        }
        std::lock_guard lock(progress->mutex);
        progress->manager_tried = true;
        progress->download = std::move(got);
        progress->manager_dir = dir;
    });
    pin_run_ = std::move(run);
    pin_end_ = {};
    update_notes_open_ = false;
}

double ManagerApp::pin_progress_fraction() const {
    if (!pin_run_) return 0.0;
    PinProgress& p = *pin_run_->progress;
    std::lock_guard lock(p.mutex);
    const int steps = (pin_run_->stage ? kSteps : 0) + (pin_run_->manager ? 1 : 0);
    if (steps == 0) return 0.0;
    if (p.manager) {
        const double within = p.manager_total == 0 ? 0.0 : static_cast<double>(std::min(p.manager_done, p.manager_total)) / p.manager_total;
        return (steps - 1 + within) / steps;
    }
    double within = 0.0;
    if ((p.step == update::Step::Download || p.step == update::Step::Unpack) && p.total > 0) {
        within = static_cast<double>(std::min(p.done, p.total)) / static_cast<double>(p.total);
    }
    return (step_index(p.step) + within) / steps;
}

void ManagerApp::poll_pin() {
    using namespace std::chrono_literals;
    if (!pin_run_ || pin_run_->worker.wait_for(0s) != std::future_status::ready) return;
    pin_run_->worker.get();
    PinRun run = std::move(*pin_run_);
    pin_run_.reset();
    refresh();
    const PinProgress& p = *run.progress;
    for (const std::string& line : p.run.log) log_to_folder(ANVIL_LOG_INFO, "Manager: " + line);
    if (run.stage && !p.run.ok()) {
        log_to_folder(ANVIL_LOG_WARNING, "Manager: the update of Anvil " + run.from + " to " + run.to + " stopped (" +
                                             update::error_name(p.run.error) + "): " + p.run.message);
        pin_end_.state = p.run.error == update::Error::Cancelled ? UpdateState::Cancelled : UpdateState::Failed;
        pin_end_.from = run.from;
        pin_end_.to = run.to;
        pin_end_.failure = p.run;
        return;
    }
    if (run.stage) log_to_folder(ANVIL_LOG_INFO, "Manager: Anvil " + run.to + " is staged; the game uses it from its next start");
    std::string manager_error;
    if (p.manager_tried) {
        for (const std::string& line : p.download.log) log_to_folder(ANVIL_LOG_INFO, "Manager: " + line);
        if (p.download.ok()) {
            const Relaunch r = replace_and_relaunch(exe_, p.download.file, run.manager_sha256, ANVIL_VERSION, run.game,
                                                    launch_process(), run.retry_elevated,
                                                    run.stage ? std::string_view(run.to) : std::string_view());
            for (const std::string& line : r.log) log_to_folder(ANVIL_LOG_INFO, "Manager: " + line);
            if (r.ok) {
                log_to_folder(ANVIL_LOG_INFO, "Manager: started Anvil Manager " + run.to + " from " + u8(r.started));
                if (r.in_place) remove_tree(p.manager_dir);
                folder_log_.flush(game_, running_);
                close_ = true;
                return;
            }
            manager_error = r.error;
        } else {
            manager_error = p.download.message;
        }
        if (!p.manager_dir.empty()) remove_tree(p.manager_dir);
        log_to_folder(ANVIL_LOG_WARNING, "Manager: Anvil Manager " + std::string(ANVIL_VERSION) + " stays: " + manager_error);
    }
    if (!run.stage) {
        if (!manager_error.empty()) failed(trf("Anvil Manager {0} was not installed", {run.to}), manager_error);
        return;
    }
    pin_end_.state = UpdateState::Done;
    pin_end_.from = run.from;
    pin_end_.to = run.to;
    pin_end_.manager_error = manager_error;
}

bool ManagerApp::install_carried_as_administrator() {
    if (!snapshot_ || !snapshot_->installation || !package_) return false;
    const std::string from = snapshot_->installation->dll_version;
    const std::optional<Version> installed = Version::parse(from);
    const std::optional<Version> carried = Version::parse(ANVIL_VERSION);
    if (!installed || !carried || !(*installed < *carried)) return false;
    Elevation e;
    e.step.kind = ElevatedStep::Kind::Plan;
    e.step.game = game_;
    e.what = tr("Anvil was not fully installed");
    e.done = [this, from, game = game_](const ElevatedResult&) {
        if (game_ == game) update_done_from_ = from;
    };
    run_as_administrator(std::move(e));
    return true;
}

void ManagerApp::draw_pin_card(const UpdateView& view, const UpdateFacts& facts) {
    const std::optional<update::Pin> pin = shown_pin();
    const std::string tag_text = view.from + " \xE2\x86\x92 " + view.to;  // →
    const std::string shot = screenshot_ ? screenshot_->update : std::string();
    switch (view.state) {
    case UpdateState::None:
    case UpdateState::Later:
    case UpdateState::Newer:
        return;
    case UpdateState::Ready:
    case UpdateState::Blocked: {
        begin_edge_card("update", mui::with_alpha(mui::kEmber, 0.65f));
        title_with_tag(trf("Anvil {0} is out", {view.to}), tag_text, false);
        const bool signed_pin = pin_ && pin_->sequence > 0;
        weak_wrapped(signed_pin ? trf("You have {0}. The Anvil team checked and signed this release.", {view.from})
                                : trf("You have {0}.", {view.from}));
        ImGui::Dummy(ImVec2(0, std::round(mui::px(6))));
        const bool two = ImGui::GetContentRegionAvail().x > ImGui::GetFontSize() * 34.0f;
        const auto new_in = [&] {
            ::anvil::ui::strong(trf("New in {0}", {view.to}).c_str());
            if (facts.notes.empty()) weak_wrapped(tr("This release has no notes for players."));
            for (size_t i = 0; i < facts.notes.size() && i < 3; ++i) bullet(facts.notes[i]);
            if (text_button(tr("All changes"))) open_url(std::string(net::kReleasesUrl) + "/tag/v" + view.to);
        };
        const auto what = [&] {
            ::anvil::ui::strong(tr("What the update does"));
            if (pin) bullet(trf("Downloads {0} MB and checks it.", {megabytes(pin->package.size)}));
            bullet(trf("Installs {0} beside {1}. Your plugins, settings and approvals stay.", {view.to, view.from}));
            bullet(trf("The game uses {0} from its next start.", {view.to}) + " " +
                   trf("If {0} fails to start twice, Anvil goes back to {1}.", {view.to, view.from}));
            if (pin && update::pin_is_newer(*pin, ANVIL_VERSION)) bullet(tr("Anvil Manager updates too and restarts."));
            if (!facts.misfits.empty()) {
                state_row(mui::Glyph::Attention,
                          i18n::trn("{0} of your plugins doesn't say it works with Anvil {1}: {2}. It may not load after the update.|"
                                    "{0} of your plugins don't say they work with Anvil {1}: {2}. They may not load after the update.",
                                    static_cast<long long>(facts.misfits.size()), {view.to, join(facts.misfits)}),
                          kWarn);
            }
        };
        if (two && ImGui::BeginTable("pin-columns", 2, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_PadOuterX)) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            new_in();
            ImGui::TableNextColumn();
            what();
            ImGui::EndTable();
        } else {
            new_in();
            ImGui::Spacing();
            what();
        }
        ImGui::Dummy(ImVec2(0, std::round(mui::px(6))));
        const bool blocked = view.state == UpdateState::Blocked;
        if (blocked) state_row(mui::Glyph::Attention, tr("EU4 is running from this folder. Close the game, then update."), kWarn);
        ImGui::BeginDisabled(blocked || read_only());
        if (primary_button((trf("Update to {0}", {view.to}) + "###pin-update").c_str())) start_pin_update(true);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (::anvil::ui::ghost_button(tr("Not now"))) update_not_now(view.to);
        weak_wrapped(tr("Nothing changes until you click."));
        // Offering `auto` (ADR 0026 point 15), as the game's notice does: only while it can work.
        if (signed_pin && auto_available() && updates_now() == update::Updates::Notify &&
            text_button(tr("Update automatically from now on"))) {
            choose_updates(update::Updates::Auto);
        }
        end_card();
        break;
    }
    case UpdateState::Running: {
        // The worker's counts, or the screenshot's: the download halfway.
        update::Step step = update::Step::Download;
        uint64_t done = 6400000, total = pin ? pin->package.size : 0;
        bool stage = true, manager_now = false, with_manager = pin && update::pin_is_newer(*pin, ANVIL_VERSION);
        uint64_t manager_done = 0, manager_total = 0;
        if (pin_run_) {
            PinProgress& p = *pin_run_->progress;
            std::lock_guard lock(p.mutex);
            step = p.step;
            done = p.done;
            total = p.total;
            stage = pin_run_->stage;
            with_manager = pin_run_->manager;
            manager_now = p.manager;
            manager_done = p.manager_done;
            manager_total = p.manager_total;
        }
        begin_card("update");
        title_with_tag(stage ? trf("Updating Anvil to {0}", {view.to}) : trf("Updating Anvil Manager to {0}", {view.to}), tag_text, false);
        const int index = manager_now ? kSteps : step_index(step);
        const int steps = (stage ? kSteps : 0) + (with_manager ? 1 : 0);
        const double fraction = pin_run_ ? pin_progress_fraction() : (static_cast<double>(done) / std::max<uint64_t>(total, 1)) / kSteps;
        const std::string now_text = manager_now ? trf("Anvil Manager {0}", {view.to}) : step_name(index, view.to);
        {
            char pct[16];
            std::snprintf(pct, sizeof pct, "%d %%", static_cast<int>(std::lround(fraction * 100)));
            const int number = manager_now ? steps : index + 1;
            const std::string label = trf("Step {0} of {1}", {std::to_string(number), std::to_string(steps)}) + " \xC2\xB7 " + now_text;
            ::anvil::ui::strong(label.c_str());
            const float w = ImGui::CalcTextSize(pct).x;
            ImGui::SameLine(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - w);
            ImGui::TextColored(kTextWeak, "%s", pct);
        }
        ImGui::ProgressBar(static_cast<float>(fraction), ImVec2(-FLT_MIN, std::round(mui::px(6))), "");
        ImGui::Dummy(ImVec2(0, std::round(mui::px(4))));
        if (stage) {
            for (int i = 0; i < kSteps; ++i) {
                std::string text = step_name(i, view.to);
                if (i == 0 && total > 0) {
                    text += " \xC2\xB7 " + trf("{0} of {1} MB", {megabytes(index > 0 || manager_now ? total : done), megabytes(total)});
                }
                const bool is_done = manager_now || i < index;
                step_row(text, is_done, !is_done && i == index);
            }
        }
        if (with_manager) {
            std::string text = trf("Anvil Manager {0}", {view.to});
            if (manager_now && manager_total > 0) text += " \xC2\xB7 " + trf("{0} of {1} MB", {megabytes(manager_done), megabytes(manager_total)});
            step_row(text, false, manager_now);
        }
        ImGui::Spacing();
        const bool cancellable = stage && !manager_now && can_cancel(step);
        ImGui::BeginDisabled(!cancellable || !pin_run_ || pin_run_->progress->cancel.load());
        if (ImGui::Button(tr("Cancel")) && pin_run_) pin_run_->progress->cancel = true;
        ImGui::EndDisabled();
        weak_wrapped(cancellable ? tr("You can cancel until the switch. Nothing changes before it.")
                                 : tr("Finishing. It can't be cancelled now."));
        ::anvil::ui::begin_meta();
        weak_wrapped(u8(game_ / "anvil" / "versions" / fs::path(widen(view.to))));
        ::anvil::ui::end_meta();
        end_card();
        break;
    }
    case UpdateState::Cancelled: {
        begin_card("update");
        title_with_tag(tr("Update cancelled"), view.from, false);
        weak_wrapped(trf("Nothing changed. The game starts with Anvil {0}.", {view.from}));
        ImGui::Spacing();
        ImGui::BeginDisabled(read_only() || pin_offer() == nullptr);
        if (::anvil::ui::tonal_button((trf("Update to {0}", {view.to}) + "###pin-again").c_str())) start_pin_update(true);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (::anvil::ui::ghost_button(tr("Close"))) pin_end_ = {};
        end_card();
        break;
    }
    case UpdateState::Failed: {
        update::Outcome failure = pin_end_.failure;
        if (shot.starts_with("pin-failed-")) {
            const std::string kind = shot.substr(11);
            failure.error = kind == "damaged" ? update::Error::HashMismatch
                            : kind == "denied" ? update::Error::WriteDenied
                            : kind == "disk"   ? update::Error::DiskFull
                            : kind == "list"   ? update::Error::PinInvalid
                                               : update::Error::Offline;
            failure.message = std::string("(the screenshot mode's sample: ") + update::error_name(failure.error) + ")";
        }
        const FailureWords words = failure_words(failure, view.to);
        begin_edge_card("update", mui::with_alpha(mui::kBad, 0.55f));
        title_with_tag(words.title, tag_text, true);
        weak_wrapped(words.line);
        if (words.nothing_changed) state_row(mui::Glyph::On, trf("Nothing changed. The game starts with Anvil {0}.", {view.from}));
        ImGui::Spacing();
        const bool denied = failure.error == update::Error::WriteDenied;
        ImGui::BeginDisabled(read_only() || !shown_pin());
        if (denied) {
            if (primary_button(tr("Retry as administrator"))) {
                // A Manager that carries the pin installs it itself; an older one fetches
                // the pinned Manager, which does (--retry-elevated).
                const update::Pin* offer = pin_offer();
                if (offer != nullptr && update::pin_is_newer(*offer, ANVIL_VERSION)) start_pin_update(false, true);
                else if (install_carried_as_administrator()) pin_end_ = {};
            }
        } else if (words.retry) {
            if (::anvil::ui::tonal_button(tr("Try again"))) start_pin_update(true);
        }
        ImGui::EndDisabled();
        if (denied || words.retry) ImGui::SameLine();
        if (ImGui::Button(tr("Copy a problem report"))) {
            copy_to_clipboard(window_, "Anvil Manager " + std::string(ANVIL_VERSION) + ": the update of Anvil " + view.from + " to " +
                                           view.to + " failed (" + update::error_name(failure.error) + "): " + failure.message);
        }
        ImGui::SameLine();
        const char* later = tr("Not now");
        const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - mui::button_width(later);
        if (right > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(right);
        if (::anvil::ui::ghost_button(later)) {
            pin_end_ = {};
            update_not_now(view.to);
        }
        if (denied) {
            weak_wrapped(trf("Anvil Manager {0} installs it as administrator, and restarts.", {view.to}) + " " +
                         tr("Windows asks you to confirm."));
        }
        end_card();
        break;
    }
    case UpdateState::Done: {
        begin_banner("update", Tone::Good);
        title_with_tag(trf("Anvil {0} is ready", {view.to}), tag_text, false);
        wrapped(running_ ? trf("It starts with the next game start. This game keeps {0}.", {view.from})
                         : std::string(tr("The game starts with it from now on.")));
        state_row(mui::Glyph::On, tr("Your plugins, settings and approvals are as they were."));
        weak_wrapped(trf("{0} stays on disk, to go back to.", {view.from}) + " " +
                     trf("If {0} fails to start twice, Anvil goes back to {1}.", {view.to, view.from}));
        weak_wrapped(tr("In multiplayer, every player needs the same Anvil and plugins."));
        if (pin_end_.manager_restarted || shot == "pin-done") {
            weak_wrapped(trf("Anvil Manager restarted in {0}.", {view.to}));
        } else if (!pin_end_.manager_error.empty()) {
            state_row(mui::Glyph::Attention, trf("Anvil Manager stays {0}: {1}", {ANVIL_VERSION, pin_end_.manager_error}), kWarn);
        }
        if (update_notes_open_) {
            ImGui::Spacing();
            if (facts.notes.empty()) weak_wrapped(tr("This release has no notes for players."));
            for (const std::string& note : facts.notes) bullet(note);
        }
        ImGui::Spacing();
        if (::anvil::ui::tonal_button((trf("What's new in {0}", {view.to}) + "###notes").c_str())) update_notes_open_ = !update_notes_open_;
        ImGui::SameLine();
        if (ImGui::Button(tr("Close"))) {
            pin_end_ = {};
            relaunched_.updated_from.clear();
            update_notes_open_ = false;
        }
        end_banner(Tone::Good);
        break;
    }
    }
}

}  // namespace anvil::manager
