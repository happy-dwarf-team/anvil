/*
 * anvil.control v1: the core's private service for anvil-overlay (design §15,
 * #58). Status and start-up warnings, the settings of every plugin, the
 * previous crash report, the log tail and "disable at the next start"; since
 * 1.3 the plugins in mods with their approval (#60); since 1.7 the reasons as
 * messages and the player's language (#158); since 1.16 a plugin's entry by
 * its handle, for anvil-script (ADR 0008); since 1.20 the plugins' own texts
 * in the player's language (ADR 0010); since 1.22 the plugins' modules (ADR
 * 0011); since 1.23 the settings of modules, the writes of switches and
 * opt-ins, the record of the last start, the multiplayer lock, and the
 * modules, settings and dependencies of plugins that are off (ADR 0013);
 * since 1.24 the next start's plan of each plugin (ADR 0014); since 1.25 the
 * plugins' notes in crash reports (anvil#426); since 1.29 the opt-in Approve
 * from the team's list and who approved a plugin from a mod (ADR 0016), a
 * plugin's description and authors, and the plugins' texts in a language
 * the caller names.
 *
 * anvil.control v2 (Anvil 1.29) keeps reads and writes apart: the table
 * below reads, and every call that changes the player's choices or files is
 * in AnvilControlWrites, which writes() gives only to the overlay Anvil
 * ships, each write taking the caller's handle (design §15, "Who writes").
 * v1 is no longer registered. Within v2, fields and functions are only
 * appended: a caller checks `size` before it reads a later one.
 *
 * A struct the caller passes for the core to fill starts with `size`: the
 * caller sets it to sizeof that struct as the header it was built with
 * declares it, and the core writes no further (AnvilControlResult has not
 * grown and is written whole). A call fills
 * nothing, and returns 0 where it returns a number, when `size` is smaller
 * than the field itself, 0 included. (v1's status and setting_info took 0 as
 * the size in the core's own header, for callers from before 1.23, and so
 * wrote past the struct of a caller built with an older header.)
 *
 * generation() moves whenever a read may answer otherwise, so a caller that
 * keeps the answers reads them again only when it moved (design §15).
 *
 * Not part of the SDK: it lives in the Anvil repository, only Anvil's own
 * plugins use it, and it may change in a minor release (a new version is
 * registered next to the old one only when a released overlay needs it).
 * Every function may be called from any thread. Strings are UTF-8.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ANVIL_CONTROL_H
#define ANVIL_CONTROL_H

#include <anvil/anvil_plugin.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ANVIL_CONTROL_SERVICE "anvil.control"
#define ANVIL_CONTROL_VERSION 2

/* Receives a text that is valid only during the call. */
typedef void (*AnvilControlSink)(void *context, const char *text, size_t size);

/* The crashed thread, for a plugin's note in a crash report (set_crash_note). */
typedef struct AnvilControlCrashScope {
    uint32_t size;
    const void *context;  /* its CONTEXT at the exception */
    uintptr_t stack_low;  /* its stack: [stack_low, stack_high) */
    uintptr_t stack_high;

    /* --- appended in 1.26 (anvil#426); check size before reading --- */
    const void *exception; /* its EXCEPTION_RECORD: the code and, for an access violation, the address */

    /* --- appended in 1.27 (anvil#603); check size before reading --- */
    /* The report's stack walk, innermost first: the crash address, then the
     * return addresses it unwound (with unwind data, through trampolines and
     * context stubs). Return addresses its scan found are left out: a scan
     * cannot tell a live one from one an earlier call left on the stack. An
     * Anvil stub without unwind data ends the list early. */
    const uintptr_t *frames;
    size_t frame_count;
} AnvilControlCrashScope;

/* Writes the note as lines of UTF-8 text, each ended by '\n', into `out`
 * (`capacity` bytes, no terminator needed) and returns the bytes written.
 * It runs on the crash helper thread while the crashed thread waits: it must
 * not allocate, take a lock, log or call into the game, and it reads game
 * memory only in ways that cannot fault (ReadProcessMemory). A fault in it
 * costs only its own note, which the report then names as failed. */
typedef size_t (*AnvilControlCrashNote)(void *context, const AnvilControlCrashScope *scope, char *out,
                                        size_t capacity);

typedef struct AnvilControlStatus {
    uint32_t size;
    const char *anvil_version;
    const char *game_build; /* NULL: unknown build */
    int loading_done;       /* every plugin was processed (anvil.plugins_loaded) */
    int safe_mode;          /* this start loads only the standard plugins */
    uint32_t unfinished_starts; /* starts before this one that ended before the game was ready */
    uint32_t plugins;           /* entries of plugin(): resolved, then skipped */
    uint32_t loaded, failed, skipped;
    uint32_t warnings;          /* entries of warning() */
    /* The current game session (anvil-game.session), design §13. */
    int session;
    int ironman, multiplayer;
    /* Loaded plugins with affects_gameplay = true that act now (not suspended). */
    uint32_t gameplay_active;
    /* The multiplayer code (design §13): a hash of the active gameplay plugin
     * set, for players to compare by hand in multiplayer; "" when there are
     * none. Since 1.23 each line also holds the values in effect of the
     * owner's settings that count (AnvilControlSetting.counts), names sorted.
     * Since 1.29 each line holds the folder hash of the bytes that loaded
     * ('?' when it could not be computed), and the hash covers a line
     * "anvil <version>":
     * "lodestone 1.2.0 <64 hex> cooldown_months=24 flip_ratio=1.5". */
    char gameplay_hash[20];
    /* Appended in 1.23 (ADR 0013, point 14). The code of a multiplayer game
     * started now: gameplay_hash as a multiplayer session would compute it,
     * from this start's allow_multiplayer and the values in effect; "" when
     * nothing would act. Shown outside a session ("Multiplayer code for a game
     * started now"); in a session gameplay_hash is the session's code. */
    char next_game_hash[20];
    /* A multiplayer session runs: the settings that count are locked
     * (AnvilControlSetting.locked; the setting calls refuse them). Ironman
     * alone locks nothing. */
    int settings_locked;
} AnvilControlStatus;

typedef struct AnvilControlPlugin {
    uint32_t size;
    /* Valid for the process. */
    const char *id;
    const char *name;    /* "" for a skipped plugin whose manifest did not parse */
    const char *version; /* "" likewise */
    const char *state;   /* "pending" | "loaded" | "failed" | "skipped" */
    const char *reason;  /* why it was skipped or failed; "" otherwise */
    const char *issues;  /* plugin.toml `issues`, may be "" */
    int early;
    int affects_gameplay;
    int suspended;           /* taken out of the current session (design §13) */
    int disabled;            /* listed in disabled_plugins at this start */
    int disabled_next_start; /* listed in disabled_plugins of anvil.toml now */
    uint32_t settings;       /* declared settings (setting_info) */
    /* Appended in 1.3 (design §14): a plugin from a mod. */
    const char *mod;         /* the mod's name; "" for a local plugin */
    int awaiting_approval;   /* skipped until the player approves it (mod_plugin) */
    /* Appended in 1.7 (#158): `reason` as a message, code and arguments, for
     * the player's language (src/i18n/message.hpp, i18n::parse). */
    const char *reason_message;
    /* Appended in 1.23 (ADR 0013): plugin.toml offers the opt-in for the
     * plugin's own handle (allow_ironman / allow_multiplayer = "opt-in").
     * Since 1.23 a skipped or disabled local plugin whose plugin.toml parses
     * has its name, version, issues, early, affects_gameplay, settings and
     * these from plugin.toml too; one from a mod has them through
     * mod_plugin. */
    int offers_ironman;
    int offers_multiplayer;
    /* Appended in 1.29 (ADR 0016): plugin.toml `repository` when plugin.toml
     * is known (the origin card's declared source); may be "". */
    const char *repository;
    /* Appended in 1.29 (design §15): plugin.toml `description`, in English
     * (plugin_text gives it in the player's language), and `authors`, ", "
     * between them, when plugin.toml is known; "" otherwise. A plugin from a
     * mod has them in mod_plugin too. */
    const char *description;
    const char *authors;
    /* Appended in 1.29 (design §15): the plugin's folder, UTF-8, where its
     * plugin.toml and whats-new.json are (its folder name need not be its
     * id); for a plugin from a mod, the folder it loads from. */
    const char *folder;
} AnvilControlPlugin;

/* A plugin in <mod>/anvil/<id>/ of an enabled mod, as the start found it
 * (design §14, #60). Strings are valid for the process. */
typedef struct AnvilControlModPlugin {
    uint32_t size;
    const char *id;
    const char *name;        /* plugin.toml; "" when it does not parse */
    const char *version;
    const char *authors;     /* ", " between them */
    const char *description;
    const char *repository;  /* may be "" */
    const char *issues;
    const char *mod;         /* the mod's name */
    const char *workshop_id; /* "" for a local mod */
    /* "approved" | "update-pending" | "pending" | "conflict" | "shadowed" | "invalid" */
    const char *state;
    const char *reason;
    const char *hash;        /* of the folder in the mod (64 hex digits); "" when it cannot be hashed */
    const char *others;      /* conflict, shadowed: the other mods with this id, ", " between them */
    /* trust.toml's approval of the id for this mod at this start; "" when none. */
    const char *approved_version;
    const char *approved_hash;
    const char *approved_date;
    int affects_gameplay;
    uint32_t symbols;        /* declared in its symbols.toml; 0 without one */
    int loaded;              /* loaded at this start (from its approved copy) */
    int can_approve;         /* approve_mod_plugin can approve it now */
    int can_revoke;          /* an approval binds the id to this mod now */
    /* Changed in this process; applies from the next start. */
    int approved_next_start;
    int revoked_next_start;
    /* Appended in 1.7 (#158): `reason` as a message (see AnvilControlPlugin). */
    const char *reason_message;
    /* Appended in 1.29 (ADR 0016, design §14.1). Who made trust.toml's
     * approval at this start: "list" (the team's list), "player", or "" when
     * there is none. */
    const char *approved_by;
    /* The team's list approved it in this process (approve_mod_plugin_by_list);
     * it loads from the next start, as approved_next_start says. */
    int list_approved_next_start;
    /* The team's list may approve its hash now, by trust.toml and
     * list-declined.toml as they are now: it is pending with no approval of
     * its id, or an update in the mod the id is bound to; it is not shadowed,
     * a conflict or invalid; and the player did not revoke it from this mod.
     * Whether its hash is listed and not withdrawn or blocked is the caller's
     * to check: the core does not read the list. */
    int list_may_approve;
    /* list-declined.toml holds its id and mod now. */
    int list_declined;
} AnvilControlModPlugin;

/* A module of a plugin (ADR 0011, appended in 1.22). Strings are valid for the
 * process. */
typedef struct AnvilControlModule {
    uint32_t size;
    const char *key;         /* "<plugin>.<module>", as anvil.toml and the log name it */
    const char *id;          /* the [[modules]] id */
    const char *name;
    const char *description; /* may be "" */
    int affects_gameplay;
    int offers_ironman;      /* allow_ironman = "opt-in" */
    int offers_multiplayer;  /* allow_multiplayer = "opt-in" */
    int on_by_default;       /* `default` */
    /* A resolved plugin's module at this start; for a plugin in a mod all 0/"". */
    /* "disabled" when it is off (by the player or `default`); when it is on,
     * its plugin's outcome: "pending" | "loaded" | "failed" (any way the
     * plugin failed, also before anvil_plugin_load ran). Since 1.23 a module
     * of a plugin that is off at this start is "skipped", `enabled` 0
     * (switch_state tells whether anvil.toml has it on). */
    const char *state;
    int enabled;             /* on at this start (anvil.toml, `default`) */
    int suspended;           /* taken out of the current session (design §13) */
    /* Appended in 1.23 (ADR 0013, point 3): [[modules]] `group`, a subheading
     * in the order of its first module; "" for none. Through plugin_text. */
    const char *group;
} AnvilControlModule;

enum {
    ANVIL_CONTROL_SETTING_BOOL = 0,
    ANVIL_CONTROL_SETTING_INT = 1,
    ANVIL_CONTROL_SETTING_FLOAT = 2,
    ANVIL_CONTROL_SETTING_ENUM = 3,
    ANVIL_CONTROL_SETTING_STRING = 4,
    ANVIL_CONTROL_SETTING_KEY = 5
};

typedef struct AnvilControlSetting {
    uint32_t size;
    /* Valid for the process. */
    const char *name;
    const char *label;
    const char *description;
    const char *group;
    uint32_t type;     /* ANVIL_CONTROL_SETTING_* */
    int restart;       /* a new value applies at the next start */
    int has_min, has_max, has_step;
    double min, max, step; /* int and float */
    uint32_t options;      /* enum: entries of setting_option */
    /* Appended in 1.23 (ADR 0013). */
    int32_t module;    /* the module() index it belongs to (settings.toml `module`); -1: the plugin's */
    int advanced;      /* folded behind "Advanced (n)" */
    int counts;        /* counts for the game: in the multiplayer code, locked in a multiplayer session */
    int locked;        /* counts and a multiplayer session runs now: the setting calls refuse it */
    /* Appended in 1.29 (ADR 0023). */
    uint32_t from;     /* ANVIL_CONTROL_FROM_*: where the next start's value comes from */
} AnvilControlSetting;

/* Where a value or a module's switch of the next start comes from (appended
 * in 1.29, ADR 0023), lowest first. */
enum {
    ANVIL_CONTROL_FROM_DEFAULT = 0, /* the plugin's default */
    ANVIL_CONTROL_FROM_PROFILE = 1, /* the settings profile underneath names it */
    ANVIL_CONTROL_FROM_OWN = 2,     /* the player's own choice, in the plugin's file of anvil/data */
    ANVIL_CONTROL_FROM_PIN = 3      /* a module: an entry of enabled_modules or disabled_modules in anvil.toml */
};

/* A dependency of a plugin (plugin.toml [[dependencies]]; appended in 1.23,
 * ADR 0013). Strings are valid for the process. */
typedef struct AnvilControlRequirement {
    uint32_t size;
    const char *id;
    const char *version; /* the range as plugin.toml writes it, e.g. "^1.2"; "*" for any */
    int optional;        /* the plugin loads without it */
    int implied;         /* not declared: a plugin that affects gameplay needs anvil-game */
} AnvilControlRequirement;

/* What the next start does with one plugin (appended in 1.24, ADR 0014):
 * the core plans it from this start's plugin inventory and the choices saved
 * now (anvil.toml, trust.toml, the players' settings files), as a normal
 * start, without reading the plugin folders again. A plugin installed while
 * the game runs is not in it until the next start. Strings are valid for the
 * process. */
typedef struct AnvilControlNextStart {
    uint32_t size;
    int loads;
    /* Why not, when loads is 0: "off" (the player's switch), "needs" (a
     * plugin it needs does not load), "not-installed" (a plugin it needs is
     * not there), "approval" (from a mod, not approved), "held" (a hold in
     * trust.toml names its hash, ADR 0016 A2; `reason` says so),
     * "cannot-load" (anything else; `reason` says what); "" when it loads. */
    const char *why;
    const char *reason;         /* the English words; "" when it loads */
    const char *reason_message; /* `reason` as a message, as AnvilControlPlugin's */
    const char *needs;          /* "needs", "not-installed": the plugin id; "" otherwise */
    const char *through;        /* the plugin ids between this one and `needs`, ", " between them */
    /* Appended in 1.29: the hold in trust.toml on the copy the next start
     * loads from (ADR 0016 A2, A4), whether or not a copy of the team's list
     * in hand still marks it; "" each without one. hold_why: "blocked" or
     * "withdrawn"; hold_since and hold_overruled: UTC, hold_overruled "" while
     * it holds (it does not load, why "held"). */
    const char *hold_why;
    const char *hold_since;
    const char *hold_overruled;
} AnvilControlNextStart;

/* Which value setting_value gives. */
enum {
    ANVIL_CONTROL_VALUE_CURRENT = 0, /* what the plugin reads now */
    ANVIL_CONTROL_VALUE_SAVED = 1,   /* what the next start reads: the player's own value, else the profile's, else the default */
    ANVIL_CONTROL_VALUE_DEFAULT = 2,
    /* Since 1.29 (ADR 0023): the next start's value without the player's own
     * entry (the profile's, else the default). setting_set to it removes the
     * own entry, as setting_reset does. The selector's is the profile under
     * the player's own choices ("auto" or a profile's id). */
    ANVIL_CONTROL_VALUE_UNDERNEATH = 3
};

/* A value for setting_set: `integer` for bool (0/1), int, enum (the option's
 * index) and key (the code), `real` for float, `text` for string. */
typedef struct AnvilControlValue {
    int64_t integer;
    double real;
    const char *text;
} AnvilControlValue;

typedef struct AnvilControlResult {
    uint32_t size;
    int applied;       /* settings: the plugin reads the new value now */
    int saved;         /* the file holds it */
    uint32_t notified; /* settings: callbacks run */
    char error[256];   /* why, when the call did not return ANVIL_OK or the file was not written */
} AnvilControlResult;

/* What a copy of the team's list says of one folder hash, for update_holds
 * (appended in 1.29, ADR 0016 A1 and A5). Every string is UTF-8 and not
 * null; "" where the mark has no such value. */
typedef struct AnvilControlHoldMark {
    uint32_t size;      /* sizeof(AnvilControlHoldMark) */
    const char *hash;   /* the folder hash, 64 lower-case hex digits */
    /* The mark in force that holds it: "blocked", or "withdrawn" (a
     * withdrawal marked harmful); "" for none. */
    const char *why;
    const char *id;      /* the block's or the listed plugin's id */
    const char *version; /* the listed version; "" for a block */
    const char *date;    /* the mark's date */
    const char *reason;  /* the team's words, English */
    /* The team took back a mark on this hash (A5): its date and reason;
     * "" when it did not. */
    const char *cleared_date;
    const char *cleared_reason;
} AnvilControlHoldMark;

/* Which switch switch_state and switch_set read or write (appended in 1.23,
 * ADR 0013 point 7). */
enum {
    ANVIL_CONTROL_SWITCH_ON = 0,          /* a plugin: disabled_plugins; a module: its switch in the plugin's file of anvil/data */
    ANVIL_CONTROL_SWITCH_IRONMAN = 1,     /* allow_ironman */
    ANVIL_CONTROL_SWITCH_MULTIPLAYER = 2  /* allow_multiplayer */
};

typedef struct AnvilControlSwitch {
    uint32_t size;
    int this_start; /* on at this start */
    int next_start; /* on at the next start, as the files hold the player's choices now */
    int can_set;    /* switch_set may change next_start now */
    /* Why not when can_set is 0, as a code: "needed" (anvil-overlay or a plugin
     * it needs, today anvil-game: "turn it off in Anvil Manager"),
     * "not-offered" (plugin.toml does not offer that opt-in); "" otherwise.
     * Valid for the process. */
    const char *refusal;
    /* Appended in 1.29 (ADR 0023). */
    uint32_t from; /* a module's ANVIL_CONTROL_SWITCH_ON: ANVIL_CONTROL_FROM_* of next_start; 0 otherwise */
    /* A module's ANVIL_CONTROL_SWITCH_ON: on at the next start without the
     * player's own switch or pin (the profile's, else plugin.toml's
     * `default`). switch_set to it removes the own switch. Any other switch:
     * the same as next_start. */
    int underneath;
} AnvilControlSwitch;

typedef struct AnvilControlCrash {
    uint32_t size;
    /* Valid for the process. */
    const char *name;    /* the report's file name without extension, e.g. "2026-10-20_18-05-11" */
    const char *level;   /* "in_plugin_code" | "in_plugin_change" | "plugin_on_stack" | "no_plugin" */
    const char *summary; /* "in plugin x's code", ... */
    const char *plugins; /* the plugins involved, most involved first, ", " between them */
    const char *issues;  /* the issues link of the first involved plugin that has one, or "" */
    const char *report;  /* the text report (.txt) */
    const wchar_t *path; /* of the text report */
    int before_game_ready;
    /* Written since the last start that showed it: notify. The first call of
     * previous_crash in a process marks the report as shown for later starts. */
    int is_new;

    /* --- appended in 1.29; check size before reading --- */
    /* Written by one of the failed starts this start counted (the start
     * journal, design §10): a safe start may name it as the crash before it.
     * 0 for an older report, as after starts that failed without a report
     * (ended before the main menu). */
    int of_failed_starts;
} AnvilControlCrash;

/* A plugin's settings profile (appended in 1.28, ADR 0015). Strings are
 * valid for the process. */
typedef struct AnvilControlProfile {
    uint32_t size;
    const char *setting;     /* the selector's name, for setting_value and setting_set */
    const char *resolved;    /* this start's profile id, or "custom" */
    const char *automatic;   /* the profile Automatic gives for this start's mod set */
    const char *mod_name;    /* the mod that chose `automatic`; "" when none did (the default) */
    const char *mod_version; /* its version; "" when it has none */
    /* The player has choices of their own for the next start, or choices
     * that wait for Custom (`own` is not 0, or `has_set_aside`). */
    int has_custom_set;
    /* Appended in 1.29 (ADR 0023): the next start, as the files hold the
     * player's choices now. "Custom" is `own` not being 0. */
    const char *base;       /* the profile under the player's own choices as saved: "auto" or a profile's id */
    const char *underneath; /* that profile's id (Automatic resolved for this start's mod set) */
    uint32_t own;           /* the player's own choices: own values, own module switches and pins */
    uint32_t differs;       /* those that differ from the profile underneath */
    int has_set_aside;      /* choices wait for Custom: the player chose a profile over them */
    const char *base_at_start; /* `base` as this start read it: what Undo goes back to */
} AnvilControlProfile;

/* What the player changes in the overlay (anvil.control v2, design §15,
 * "Who writes"): settings, switches and opt-ins, approvals, and the files
 * that hold them. writes() gives this table only to the overlay Anvil ships,
 * which the core knows by how this start loaded it, not by the id it claims:
 * the resolved plugin anvil-overlay from anvil/plugins/anvil-overlay/, not
 * from a mod. Every write takes the caller's handle (`self`) again and
 * refuses any other with UNSUPPORTED, and anvil.log names the caller of each
 * write it takes ("(by anvil-overlay)"). A plugin is native code in the
 * game's process and could change these files or the core itself: this is
 * no sandbox, but no plugin changes the player's choices through a
 * documented call, by mistake or by design, and the log does not credit the
 * player with a write a plugin made. */
typedef struct AnvilControlWrites {
    uint32_t size; /* sizeof(AnvilControlWrites) as known by the core */

    /* --- settings of resolved plugins (design §11) --- */
    /* Check, save in anvil/data/<id>/settings.toml, and for restart = false
     * apply and run the plugin's callbacks on this thread. NOT_FOUND for an
     * unknown plugin, NOT_DECLARED for an unknown setting, INVALID_ARGUMENT
     * for a value that does not fit; since 1.23 WRONG_PHASE, with "locked in
     * a multiplayer game" in `error`, for a setting that is locked. Since 1.23
     * a setting of a skipped or disabled local plugin only saves the player's
     * file (`applied` 0, no callbacks). */
    AnvilResult (*setting_set)(AnvilPlugin *self, const char *plugin_id, AnvilSetting setting,
                               const AnvilControlValue *value, AnvilControlResult *out);
    AnvilResult (*setting_set_text)(AnvilPlugin *self, const char *plugin_id, AnvilSetting setting, const char *text,
                                    AnvilControlResult *out);
    AnvilResult (*setting_reset)(AnvilPlugin *self, const char *plugin_id, AnvilSetting setting,
                                 AnvilControlResult *out);

    /* --- "disable at the next start" --- */
    /* Adds the id to disabled_plugins in anvil/anvil.toml, keeping the rest
     * of the file and its comments, written atomically. Only on the player's
     * request. ANVIL_OK when it is listed (also when it already was);
     * NOT_FOUND: no such plugin at this start; INTERNAL: anvil.toml could not
     * be written. Since 1.24 UNSUPPORTED, with "turn it off in Anvil Manager"
     * in `error`, for anvil-overlay and a plugin it needs, as switch_set
     * refuses them (switch_state's refusal "needed"). */
    AnvilResult (*disable_next_start)(AnvilPlugin *self, const char *plugin_id, AnvilControlResult *out);

    /* --- plugins in mods (design §14) --- */
    /* Approves the plugin at `index` with the hash the player was shown:
     * copies it to anvil/data/anvil/approved/<id>/<hash>/, checks the copy
     * and binds the id to its mod in anvil/trust.toml. It loads from the
     * next start; the copy this start loaded stays. Since 1.29 it also
     * removes the id and mod from list-declined.toml. Only on the player's
     * request. INVALID_ARGUMENT when the hash is not the plugin's, NOT_FOUND
     * for an unknown index, INTERNAL with `error` when it cannot be done. It
     * copies and hashes files, so it may take a moment. */
    AnvilResult (*approve_mod_plugin)(AnvilPlugin *self, uint32_t index, const char *hash, AnvilControlResult *out);
    /* Removes the approval of the plugin's id from anvil/trust.toml: it no
     * longer loads from the next start. Only on the player's request. */
    AnvilResult (*revoke_mod_plugin)(AnvilPlugin *self, uint32_t index, AnvilControlResult *out);

    /* --- switches and opt-ins (ADR 0013 point 7) --- */
    /* Sets the switch for the next start: writes anvil/anvil.toml atomically,
     * keeping the rest of the file and its comments, the same text the
     * Manager writes (a module on: out of disabled_modules, and into
     * enabled_modules when it is off by default; off: into disabled_modules
     * when on by default, else out of enabled_modules). The running game does
     * not change. Fills `state` (may be NULL) with the state after the call,
     * also when it fails. NOT_FOUND: an unknown key; INVALID_ARGUMENT: an
     * unknown `which`; NOT_DECLARED: an opt-in plugin.toml does not offer;
     * UNSUPPORTED: turning off anvil-overlay or a plugin it needs, with "turn
     * it off in Anvil Manager" in `error`; INTERNAL: anvil.toml could not be
     * written. ANVIL_OK also when it already was so. Only on the player's
     * request. */
    AnvilResult (*switch_set)(AnvilPlugin *self, const char *key, uint32_t which, int on, AnvilControlSwitch *state,
                              AnvilControlResult *out);

    /* --- settings profiles (ADR 0015, ADR 0023) --- */
    /* Does nothing since 1.29 and answers ANVIL_OK (NOT_FOUND for an unknown
     * plugin): Custom is no copy of a profile any more (ADR 0023). The
     * player's own choices lie over the profile, so setting_set,
     * setting_reset and switch_set of a module write only what the player
     * changed, a change back to the profile's value removes the entry, and
     * the plugin is Custom while such entries exist. setting_set of the
     * selector to "custom" brings back the choices that wait for it
     * (AnvilControlProfile::has_set_aside), and otherwise changes nothing. */
    AnvilResult (*profile_to_custom)(AnvilPlugin *self, const char *plugin_id, AnvilControlResult *out);

    /* --- the team's list (ADR 0016, design §14.2) --- */
    /* Adds a folder hash to anvil/data/anvil/withdrawn-kept.txt (Keep using
     * it): the overlay is its writer while the game runs. Only on the
     * player's request; never for a blocked hash, which the caller checks. */
    AnvilResult (*keep_withdrawn)(AnvilPlugin *self, const char *hash, AnvilControlResult *out);
    /* Turns the opt-in Approve from the team's list (ADR 0016 points 17-23,
     * design §14.1) on or off in anvil/anvil.toml, every other line kept.
     * The overlay is its writer while the game runs. It changes nothing that
     * loads: the overlay then fetches the list and approves through
     * approve_mod_plugin_by_list. Turning it off keeps the list's approvals
     * and list-declined.toml. Only on the player's request. */
    AnvilResult (*set_trusted_list)(AnvilPlugin *self, int on, AnvilControlResult *out);
    /* approve_mod_plugin for the team's list: the same checks and copy, and
     * trust.toml records `by = "list"`. Only for a plugin whose
     * list_may_approve is 1 now (INVALID_ARGUMENT otherwise) and a hash the
     * caller found listed, not withdrawn and not blocked in a list it fetched
     * in this run under the opt-in, which must be on (INVALID_ARGUMENT
     * otherwise). */
    AnvilResult (*approve_mod_plugin_by_list)(AnvilPlugin *self, uint32_t index, const char *hash,
                                              AnvilControlResult *out);
    /* revoke_mod_plugin by the player of a version that is not withdrawn: it
     * also records the id and mod in anvil/data/anvil/list-declined.toml, so
     * the team's list does not approve it from that mod again until the
     * player approves it by hand (approve_mod_plugin removes the record). A
     * revocation from a withdrawal warning uses revoke_mod_plugin, which
     * records nothing. Only on the player's request. */
    AnvilResult (*revoke_mod_plugin_declined)(AnvilPlugin *self, uint32_t index, AnvilControlResult *out);

    /* --- the signed catalog (ADR 0021) --- */
    /* Raises the sequence of `file` ("trusted.json", "plugins.json" or, since
     * 1.29, "anvil.json") in
     * anvil/data/anvil/catalog-seen.toml to `sequence`; a lower one changes
     * nothing. The overlay calls it for an envelope it accepted: the game is
     * the file's writer while it runs. INVALID_ARGUMENT for another file or
     * a sequence below 1. */
    AnvilResult (*record_catalog_seen)(AnvilPlugin *self, const char *file, int64_t sequence, AnvilControlResult *out);

    /* --- holds (ADR 0016 A2, A5; appended in 1.29) --- */
    /* Writes trust.toml's [[held]] tables from the marks of a copy of the
     * team's list that may hold (the built-in copy, or a fetched one whose
     * signature verified, ADR 0021), which the caller checked: a hold for
     * each hash a mark holds that an approval of an enabled mod or a plugin of
     * anvil/plugins has (a local plugin's folder is hashed only when a mark
     * or a hold names its id), the hold of a hash a mark clears lifted,
     * overruled or not, and a hold whose hash no approval and no local plugin
     * has any more dropped. It writes only when something changes, never into
     * a file that does not parse, and anvil.log gets a line for each change.
     * `marks` is an array of `count` entries of marks[0].size bytes, which
     * must be sizeof(AnvilControlHoldMark) (INVALID_ARGUMENT otherwise, and
     * for a hash that is not 64 lower-case hex digits, a `why` other than
     * "", "blocked" and "withdrawn", or a mark that neither holds nor
     * clears). `out->saved` is 1 when the file changed; the next start's
     * plan follows (AnvilControlNextStart's "held"). The overlay calls it
     * when the game is ready and for each copy that may hold it takes later. */
    AnvilResult (*update_holds)(AnvilPlugin *self, const AnvilControlHoldMark *marks, uint32_t count,
                                AnvilControlResult *out);
} AnvilControlWrites;

typedef struct AnvilControlService {
    uint32_t size; /* sizeof(AnvilControlService) as known by the core */

    void (*status)(AnvilControlStatus *out);
    /* 0 when index >= status.plugins. */
    int (*plugin)(uint32_t index, AnvilControlPlugin *out);
    /* A warning or error the log got (most of them at start-up), as
     * "[source] message"; 0 when index >= status.warnings. */
    int (*warning)(uint32_t index, AnvilControlSink sink, void *context);

    /* --- settings of resolved plugins (design §11) --- */
    /* Since 1.23 also of a skipped or disabled local plugin whose plugin.toml
     * and settings.toml parse (ADR 0013): CURRENT and SAVED are the player's
     * values, and a change only saves the player's file; it is never locked.
     * The changes are AnvilControlWrites'. */
    uint32_t (*setting_count)(const char *plugin_id); /* 0: unknown plugin or none declared */
    int (*setting_info)(const char *plugin_id, AnvilSetting setting, AnvilControlSetting *out);
    int (*setting_option)(const char *plugin_id, AnvilSetting setting, uint32_t index, const char **name,
                          const char **label);
    /* The value as text, as setting_set_text reads it: true/false, a decimal
     * int, a number, an option's name, the string, a key ("Ctrl+F12"). */
    int (*setting_value)(const char *plugin_id, AnvilSetting setting, uint32_t which, AnvilControlSink sink,
                         void *context);
    /* Warnings of the player's file and of ANVIL_<ID>_<NAME> overrides. */
    int (*setting_warning)(const char *plugin_id, uint32_t index, AnvilControlSink sink, void *context);

    /* --- crashes and the log --- */
    /* The newest crash report written before this start, as far as `size`
     * says; 0 when none. */
    int (*previous_crash)(AnvilControlCrash *out);
    /* The last lines of anvil.log (at most max_lines, at most 64 KB), one
     * call of the sink with the whole text. Returns the number of lines. */
    uint32_t (*log_tail)(uint32_t max_lines, AnvilControlSink sink, void *context);

    /* --- plugins in mods (since 1.3, design §14) --- */
    uint32_t (*mod_plugin_count)(void);
    /* 0 when index >= mod_plugin_count(). */
    int (*mod_plugin)(uint32_t index, AnvilControlModPlugin *out);

    /* --- the player's language (since 1.7, #158) --- */
    /* "en", "fr", "de", "es", since 1.9 "zh-Hans", "zh-Hant", "ja" or "ko", and
     * since 1.16 "pl": ANVIL_LANGUAGE, else EU4's settings.txt, else with Mei
     * loaded Steam's or Windows' Chinese, Japanese or Korean, else Steam's Polish,
     * else "en" (i18n::choose_language). */
    const char *(*language)(void);

    /* --- a plugin by its handle (since 1.16, ADR 0008) --- */
    /* The entry plugin() gives for the resolved plugin whose AnvilPlugin *self
     * this is; 0 for any other pointer. anvil-script asks it which plugin
     * registers an effect (affects_gameplay, early) and whether the owner of
     * an effect is suspended now. */
    int (*plugin_of)(const AnvilPlugin *plugin, AnvilControlPlugin *out);

    /* --- plugin translations (since 1.20, ADR 0010) --- */
    /* A text of the plugin (its description, a setting's label, description,
     * group or option label, as setting_info and setting_option give them) in
     * the player's language, from translations/<code>.toml of its folder;
     * `english` itself when there is none. The result is valid for the
     * process. plugin_text is for a resolved plugin by id,
     * mod_plugin_text for the plugin in a mod by its mod_plugin index. */
    const char *(*plugin_text)(const char *plugin_id, const char *english);
    const char *(*mod_plugin_text)(uint32_t index, const char *english);

    /* --- plugin modules (since 1.22, ADR 0011) --- */
    /* The [[modules]] of a resolved plugin by id, in plugin.toml order; 0 for
     * an unknown id or a plugin without modules. Their names and descriptions
     * go through plugin_text like the plugin's own. Since 1.23 also of a
     * skipped or disabled local plugin whose plugin.toml parses. */
    uint32_t (*module_count)(const char *plugin_id);
    int (*module)(const char *plugin_id, uint32_t index, AnvilControlModule *out);
    /* The same for the plugin in a mod by its mod_plugin index, as its
     * plugin.toml declares them (for the approval prompt); `state` is "". */
    uint32_t (*mod_plugin_module_count)(uint32_t index);
    int (*mod_plugin_module)(uint32_t index, uint32_t module, AnvilControlModule *out);

    /* --- switches and opt-ins (since 1.23, ADR 0013 point 7) --- */
    /* `key` is the id of a plugin of this start (resolved, disabled or
     * skipped) or "<plugin>.<module>" of a module that module() gives; an
     * opt-in needs a plugin or module whose plugin.toml offers it. 0 for an
     * unknown key or `which`. AnvilControlWrites' switch_set changes one. */
    int (*switch_state)(const char *key, uint32_t which, AnvilControlSwitch *out);

    /* --- the record of the last start (since 1.23, ADR 0013 point 8) --- */
    /* anvil/data/anvil/last-start.toml as this start wrote it, one call of the
     * sink; 0 when this start wrote none. */
    int (*last_start)(AnvilControlSink sink, void *context);

    /* --- dependencies (since 1.23, ADR 0013) --- */
    /* The [[dependencies]] of a plugin whose entry has its plugin.toml (a
     * resolved one, or a skipped or disabled local one), in plugin.toml
     * order, then the implied one; 0 when index is past the last or the id
     * is unknown. */
    int (*requirement)(const char *plugin_id, uint32_t index, AnvilControlRequirement *out);

    /* --- the next start's plan (since 1.24, ADR 0014) --- */
    /* A plugin of this start by id (a local plugin before one from a mod),
     * and a plugin in a mod by its mod_plugin index; 0 for an unknown one,
     * one the next start does not see (a plugin in a mod a local plugin
     * shadows), or without a plan (Anvil is off). */
    int (*next_start)(const char *plugin_id, AnvilControlNextStart *out);
    int (*mod_plugin_next_start)(uint32_t index, AnvilControlNextStart *out);

    /* --- notes in crash reports (since 1.25, anvil#426) --- */
    /* The plugin `self` adds a note to every crash report of this process;
     * NULL removes it. One note per plugin: the plugin's handle and its
     * modules' handles share it, and the last one set counts. Four plugins at
     * most, and a plugin that ever set a note keeps its place:
     * ALREADY_EXISTS when four other plugins did, INVALID_ARGUMENT for a
     * handle without a plugin. The core calls the note only while the
     * plugin is loaded or loading, after the report is first written. Any
     * plugin may call it: it changes only the caller's own note. */
    AnvilResult (*set_crash_note)(AnvilPlugin *self, AnvilControlCrashNote note, void *context);

    /* --- settings profiles (since 1.28, ADR 0015) --- */
    /* The profile selector of a plugin of this start; 0 for an unknown id or
     * a plugin without one. The selector is an enum setting whose options are
     * "auto", the profiles and "custom". setting_value and switch_state give
     * the values and module switches in effect: the player's own over the
     * profile's (this_start: this start's profile, next_start: the one the
     * player's file names). */
    int (*profile)(const char *plugin_id, AnvilControlProfile *out);

    /* --- the team's list (since 1.29, ADR 0016, design §14.2) --- */
    /* The folder hash (design §14.1, 64 hex digits) of a local plugin of this
     * start, by id, read now from anvil/plugins: the overlay hashes a local
     * plugin only when the list names its id. It reads every file of the
     * folder, so call it off the game's threads. 0 for an id that is not a
     * local plugin of this start or a folder that cannot be hashed. */
    int (*plugin_hash)(const char *plugin_id, AnvilControlSink sink, void *context);
    /* `trusted_list` in anvil/anvil.toml now: 1 on, 0 off (missing or not
     * `true`). The core reads it on the first call, not at the start, and the
     * loader never acts on it. */
    int (*trusted_list)(void);

    /* --- the writes (since 1.29) --- */
    /* The table of writes for the overlay Anvil ships when `self` is its
     * handle (AnvilControlWrites); NULL for any other caller, which anvil.log
     * notes once per handle. Valid for the process. */
    const AnvilControlWrites *(*writes)(AnvilPlugin *self);

    /* A number that moves whenever a read above may answer otherwise: after
     * a write of AnvilControlWrites, at the end of loading, at each warning
     * the log keeps, and when a session starts or ends (the policy has
     * acted by then, design §13). While it stays, every read answers as it
     * did, except log_tail and plugin_hash, which read files. Compare it only
     * for equality; it never moves back. */
    uint64_t (*generation)(void);

    /* --- plugin translations in a named language (since 1.29, design §15) --- */
    /* plugin_text and mod_plugin_text in the language `code` names (a code
     * language() may give) instead of the player's: for the overlay, whose
     * own `language` setting may name another, so that the plugins' texts
     * come in the language of its own words. The core reads that language's
     * translations/<code>.toml of every plugin on the first call that names
     * it, as it read the player's at start (a file that does not parse is
     * left out with a warning in anvil.log), and keeps them for the process.
     * NULL or the player's language: as plugin_text; "en" or a code without
     * translations: `english`. The result is valid for the process. */
    const char *(*plugin_text_in)(const char *plugin_id, const char *english, const char *code);
    const char *(*mod_plugin_text_in)(uint32_t index, const char *english, const char *code);
} AnvilControlService;

#ifdef __cplusplus
}
#endif

#endif /* ANVIL_CONTROL_H */
