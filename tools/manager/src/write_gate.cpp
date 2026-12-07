#include "write_gate.hpp"

#include "i18n/translate.hpp"

namespace anvil::manager {

WriteBlock write_block(const FolderActivity& a) {
    // A series first: its game runs and quits by itself, so "close it" would be wrong.
    if (a.series) return WriteBlock::Series;
    if (a.game_running) return WriteBlock::GameRunning;
    if (a.elevating) return WriteBlock::Elevating;
    if (a.updating) return WriteBlock::Updating;
    if (a.reading) return WriteBlock::Reading;
    if (!a.anvil_read) return WriteBlock::NoAnvil;
    return WriteBlock::None;
}

WriteCheck check_write_now(const FolderActivity& activity, const std::function<bool()>& game_runs_now) {
    WriteCheck check;
    FolderActivity now = activity;
    if (!now.series && !now.game_running && game_runs_now && game_runs_now()) {
        now.game_running = true;
        check.game_seen_now = true;
    }
    check.block = write_block(now);
    return check;
}

std::string write_block_reason(WriteBlock block) {
    switch (block) {
        case WriteBlock::None: return {};
        case WriteBlock::Series:
            return i18n::tr("A start-up benchmark series is running: EU4 starts and quits by itself. The other "
                            "pages are locked until the series ends.");
        case WriteBlock::GameRunning: return i18n::tr("EU4 is running from this folder. Close it first.");
        case WriteBlock::Elevating:
            return i18n::tr("A step is still running as administrator. Try again when it has finished.");
        case WriteBlock::Updating: return i18n::tr("Anvil is being updated in this folder. Try again when it is done.");
        case WriteBlock::Reading:
            return i18n::tr("Anvil Manager is still reading the game folder. Try again in a moment.");
        case WriteBlock::NoAnvil: return i18n::tr("Install Anvil first, then its plugins.");
    }
    return {};
}

}  // namespace anvil::manager
