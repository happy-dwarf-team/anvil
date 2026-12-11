// What the overlay tells the player without being asked (design §12, §13, §15):
// pure functions from what anvil.control reports to notices, so the rules are
// tested without a game or a device.
#pragma once

#include "control_client.hpp"
#include "ui/whats_new.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace overlay {

enum class NoticeKind { Info, Warning, Error };

struct NoticeAction {
    // OpenLink and CopyLink: `url`. Close: the notice's [Later].
    // Restart: [Restart game...], the panel's confirmation (ADR 0012).
    // Updates*: an answer to "How should Anvil update?"; UpdateNow, UpdateCancel:
    // the update of anvil-update's service; RollbackAsk, RollbackBack: "Try <new>
    // again" and its Cancel; RollbackRetry: "Try at the next start"; OpenManager:
    // Anvil Manager, which writes where Windows asks for an administrator
    // (updates.hpp). StagePlugin: "Update at the next start" of the catalog
    // plugin `plugin` (ADR 0026 point 10). SwitchLoader: the panel's confirmation
    // of the switch to EU4 Harmony (design §2).
    enum class Type {
        OpenPanel, DisablePlugin, OpenLink, CopyLink, Close, Restart,
        UpdatesAuto, UpdatesNotify, UpdatesOff, UpdateNow, UpdateCancel, RollbackAsk, RollbackBack, RollbackRetry,
        OpenManager, StagePlugin, SwitchLoader
    };
    Type type = Type::OpenPanel;
    std::string plugin;  // DisablePlugin, StagePlugin; OpenPanel: the plugin the Plugins tab selects, "" for none
    std::string label;
    std::string url;  // OpenLink, CopyLink
};

// A row of the grouped notice of the plugins that need a look (design §15,
// "The in-game notice"): its icon, the count or the names in bold, weak words
// and at most one button at the right.
struct NoticeRow {
    // None: no icon, the text in line with the notice's lines (a plugin's update).
    enum class Icon { Withdrawn, Harmful, Waits, Listed, None };
    Icon icon = Icon::Waits;
    bool bad = false;  // the bad colour: withdrawn for a security problem, or harmful
    std::string strong;
    std::string weak;
    std::optional<NoticeAction> action;
};

struct Notice {
    // Stable: "safe-mode", "safe-start", "crash", "unknown-build", "waiting-for-build", "not-loaded", "plugins-look",
    // "plugins-look-quiet", "release" (release.hpp), "update-question", "update", "rollback",
    // "plugin-update:<id>" (updates.hpp), "whats-new", "other-loader",
    // "ironman", "multiplayer".
    std::string id;
    NoticeKind kind = NoticeKind::Info;
    std::string title;
    std::vector<std::string> lines;
    std::vector<NoticeRow> rows;          // after the lines
    std::vector<std::string> weak_lines;  // after the rows, in the weak colour
    std::vector<NoticeAction> actions;
    // A bar under the lines, 0 to 1: the download of an update.
    std::optional<float> progress;
    // Session notices stay while their session lasts; the others close after
    // the notification time or on a click.
    bool lasting = false;
    // A lasting notice the player may close for the rest of its session (the
    // multiplayer hash, once compared). The ironman notice cannot be closed (§13).
    bool closable = false;
    // Stays until the player closes it, whatever the notification time: it comes
    // before the game's menu, when a timer would run out on the loading screen.
    bool until_closed = false;
    // Shown only while the player turned notifications off: what the team's list
    // says of security problems and harmful plugins, which that setting does not hide.
    bool without_notifications = false;
    // Shown whatever the notifications setting, until closed: a plugin a hold of
    // the team's list keeps out or stops (ADR 0016 A3).
    bool always = false;
};

// A plugin a hold names (ADR 0016 A2): one it kept out of this start, or one
// that runs now and that a hold written in this run stops at the next start.
struct HeldPlugin {
    std::string id, name, version;
    bool runs = false;
};
// One notice per plugin (A3): "Free Ducats 1.0.2 didn't load: the Anvil team's
// list marks this version as harmful." ("held"), or "... is known to be
// harmful. Anvil stops loading it at the next start." with [Restart game...]
// when `can_restart` ("held-next"); each with [Details] on its entry.
std::vector<Notice> held_notices(const std::vector<HeldPlugin>& held, bool can_restart);
// The start skipped it for a hold: its reason is "held", or "from_mod" with it.
bool held_reason(const anvil::i18n::Message& why);

// A plugin the team's list warns about at this start (anvil::ui::warned_origin):
// the copy that loads at the next start or runs now, or a first approval that waits.
struct ListWarning {
    enum class Kind { Security, Crash, Gameplay, Other, Harmful };
    std::string id, name, version, hash;
    Kind kind = Kind::Other;
    std::string date, reason;  // the list's, English
    bool kept = false;         // Keep using it (withdrawn-kept.txt): no reminder at start
};
// The line anvil.log gets for it at each start, English.
std::string list_warning_log_line(const ListWarning& warning);

// Once per start, when the game is ready and every plugin was processed.
struct StartFacts {
    bool safe_mode = false;
    uint32_t unfinished_starts = 0;
    std::vector<PluginRow> plugins;
    std::optional<CrashInfo> crash;  // the previous crash, if any
    std::vector<ModRow> mod_plugins;  // plugins in mods (design §14)
    std::vector<ListWarning> list_warnings;  // in the strip's order: harmful, security, the rest
    // Approve from the team's list (ADR 0016 points 17-23), after its request ended:
    // "Bellows 2.4.0" for each version it approved in this game, the waiting
    // updates whose files it does not list (ids), and whether it brought no list.
    std::vector<std::string> list_approved;
    std::vector<std::string> unlisted_updates;
    bool list_failed = false;
    bool can_restart = false;  // anvil-game has restart(): [Restart game...]
    // current.toml's `previous` (ADR 0026 point 8): the version the Manager's
    // "Go back to {0}" returns to; "" without one. Safe mode names it, since the
    // updater does not load in safe mode and the game offers no way back.
    std::string kept_version;
};
// The plugins this start left out because a crash of the failed starts before
// it was in them (a safe start with plugins off, design §10), in list order.
std::vector<std::string> left_out_after_crash(const std::vector<PluginRow>& plugins);

// The notices the start knows at once, shown when the game is ready: safe
// mode or a safe start with plugins off, a new crash, an unknown game build, the plugins that wait for this
// build and those that were not loaded. They need only `safe_mode`,
// `unfinished_starts`, `plugins` and `crash`.
std::vector<Notice> known_notices(const StartFacts& facts);
// The plugins that need a look, from the rest of the facts: with the opt-in
// Approve from the team's list on, they wait for its request (ADR 0016 point
// 26), so a plugin the list approves never shows as waiting.
std::vector<Notice> look_notices(const StartFacts& facts);
// Both, in that order.
std::vector<Notice> start_notices(const StartFacts& facts);

// A notice that closes by itself counts its notification time only while the
// player can see it: `seen_ms` of each frame that draws it, which is the
// frame's time with the game window in the foreground, at most
// kMaxSeenFrameMs, so a stall (a save loading between two frames) or a game
// left in the background does not use it up.
constexpr uint64_t kMaxSeenFrameMs = 250;
uint64_t seen_ms(uint64_t frame_ms, bool foreground);

// At most this many notices stand at the right of the screen (docs/ui-design-system.md,
// "Notices"); the others wait behind one line, "2 more in the Anvil panel", and
// come up as those above them close. Their time counts only once they show.
inline constexpr size_t kMaxStackedNotices = 3;
// The share of a notice's time that is left after `seen` of `seconds` (0 and below:
// it stays until closed, and the share is 1).
float time_left(uint64_t seen, int64_t seconds);
// How far in from its side a window's rounded corner of `radius` is, `above` pixels
// over the window's bottom edge: the time-left bar keeps that far in at its lowest
// row, so no part of it pokes past the corner.
float corner_inset(float radius, float above);
// "Closes in 9 s. It stays in Notices.": the whole seconds left, rounded up.
std::string closes_in_text(uint64_t seen, int64_t seconds);
// "2 more in the Anvil panel": the notices the stack holds back.
std::string more_notices_text(size_t more);

// The crash in one sentence, in the player's language, for each level of the
// report: "The crash was in plugin x's code.", "Plugin x was on the stack when
// the game crashed.", "No plugin was involved."; another Anvil's words as they are.
std::string crash_sentence(const CrashInfo& crash);

// How many plugins wait for an update that supports this game build: those
// whose symbols.toml does not declare it and those that need one of them. The
// badge turns amber for them; a plugin that failed still turns it red.
size_t plugins_waiting_for_build(const std::vector<PluginRow>& plugins);
// "2 plugins wait for this game version", in the player's language.
std::string waiting_for_build_text(size_t plugins);

// While a game session runs (anvil-game.session), design §13.
struct SessionFacts {
    bool session = false;
    bool ironman = false;
    bool multiplayer = false;
    uint32_t gameplay_active = 0;
    std::string gameplay_hash;
    // The gameplay plugins and modules ("<plugin>.<module>") that act now, for
    // the ironman notice to name them.
    std::vector<std::string> acting;
};
std::vector<Notice> session_notices(const SessionFacts& facts);

// "What's new" after an update (design §15): one notice, "What's new in Anvil
// 1.29.0" with the first kWhatsNewLines lines of the releases since the player
// was last told, then a row per plugin that changed ("Bellows", "2.2.0 →
// 3.0.0"), at most kWhatsNewPlugins, how many more lines and plugins the panel
// has, and [All changes], which opens its What's new tab. Without lines for
// the new Anvil it says so and links the release page. It closes by itself
// like any notice, with its "x", or with Esc.
inline constexpr size_t kWhatsNewLines = 4;
inline constexpr size_t kWhatsNewPlugins = 3;
Notice whats_new_notice(const anvil::ui::WhatsNew& change);
// Once, in the first main menu that finds EU4 Harmony's version.dll parked in
// the game folder (design §2): only one of the two runs, with [Switch to
// Harmony...] and [Stay with Anvil].
Notice other_loader_notice();
// The release page of Anvil `version`, for a version without lines.
std::string release_page(std::string_view version);

// The badge in the game's main menu (design §15): where it goes, in the
// window's client pixels, and what its tooltip says.
struct BadgeRect {
    float x = 0, y = 0, w = 0, h = 0;
};
// The menu the badge stands in: the game's main menu, or its in-game menu
// (Esc in a campaign).
enum class MenuKind { None, Main, InGame };
// On the left edge, halfway down, in both menus: in the main menu between the
// game's logo at the top and the menu's bottom bar, in the in-game menu clear
// of the menu's panel in the middle and the game's interface around it, at
// any resolution and at any interface scale the game allows (game_ui_scale),
// however wide the badge is at any overlay scale.
BadgeRect menu_badge_rect(MenuKind menu, float screen_width, float screen_height, float badge_width,
                          float badge_height);
// The tooltip's lines: the plugin counts, how many wait for this game version
// when any do, and what a click does. `panel_key` is the key as the settings
// show it, "" when there is none.
std::vector<std::string> menu_badge_tooltip(const AnvilControlStatus& status, size_t waiting_for_build, bool panel_open,
                                            const std::string& panel_key);

// The panel key: a key code of settings.toml (virtual key in bits 0-7,
// 0x100 Shift, 0x200 Ctrl, 0x400 Alt) against a key press with the
// modifiers held. Exact: Ctrl+F12 does not match Ctrl+Shift+F12.
bool key_matches(int64_t code, unsigned vk, bool shift, bool ctrl, bool alt);
// A key press as a key code; 0 for a modifier key on its own.
int64_t key_code(unsigned vk, bool shift, bool ctrl, bool alt);

}  // namespace overlay
