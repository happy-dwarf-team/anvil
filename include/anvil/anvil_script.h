/*
 * anvil_script.h - the C interface of anvil-script, the standard plugin that
 * lets a gameplay plugin add effects of its own to EU4's script language
 * (docs/adr/0008-plugin-script-effects.md, docs/spec/script-effects-v1.md).
 *
 * A modder writes `chisel_set_terrain = mountain` in an event option, a
 * decision or a scripted effect; the game parses it as one of its own effects
 * and, when it runs the effect, calls the plugin's `execute` with the value
 * and the scope.
 *
 *   - Who: a plugin with affects_gameplay = true and phase = "early", which
 *     depends on anvil-script. Anything else is refused.
 *   - When: register_effect before the game parses its first effect, which
 *     means in anvil_plugin_load.
 *   - Keys: "<owner>_<name>", the owner's id with '-' as '_', lower case
 *     [a-z0-9_], 2-63 bytes. A mod's use is case-insensitive, as the game's
 *     own keys are.
 *   - Values: `key = value` only; a block (`key = { ... }`) is left to the
 *     game, which reports it as an unknown effect.
 *   - Threads: execute and describe run where the game runs its own effects
 *     and tooltips (the main thread, inside a command or the day). A callback
 *     must not throw.
 *   - The world: since Anvil 1.29 anvil-game.world (its version 2,
 *     anvil_game.h) answers inside execute and describe: execute reads what
 *     the game's effect in the same place would, after the effects before it
 *     in the block. Until 1.28 it answered ANVIL_ERROR_WRONG_PHASE there.
 *     describe only reads: a tooltip is built on one client and changes
 *     nothing. An effect the game runs while a save loads (the on_startup
 *     on-action) still gets ANVIL_ERROR_WRONG_PHASE: its session has not
 *     started.
 *   - Suspension: while Anvil suspends the owner (ironman, multiplayer
 *     without the player's opt-in), its effects do nothing. Anvil suspends
 *     and resumes when a session starts or ends, and the service takes its
 *     answer there.
 *   - Multiplayer: every client runs its own copy of the effect, so every
 *     client needs the same plugin, and execute must be deterministic.
 *   - Nothing of an effect is saved: what it leaves must be the game's state
 *     (a flag, a modifier) or the plugin's own.
 *
 * The Day end (docs/adr/0009-day-end.md, docs/spec/day-end-v1.md): a second
 * service, anvil-script.day_end, calls a gameplay plugin back once a day after
 * the game has finished the day (with its month and year), on the main
 * thread, when no worker thread of the day runs, before the game compares
 * checksums.
 *
 *   - Who: a plugin with affects_gameplay = true (any phase), which depends on
 *     anvil-script.
 *   - When: subscribe before the first Day end of the process, which means in
 *     anvil_plugin_load. Callbacks run in the order of subscription.
 *   - Threads: the main thread, inside the game's day command. A callback
 *     must not throw. In multiplayer every client runs the same Day ends in
 *     the same order, so a callback must be deterministic.
 *   - The world: since Anvil 1.29 anvil-game.world (its version 2) answers
 *     inside a callback and reads the finished day; until 1.28 it answered
 *     ANVIL_ERROR_WRONG_PHASE there.
 *   - Suspension: while Anvil suspends the owner, its callback is not called.
 *   - None in the menu, on a pause, while a save loads, or in a session before
 *     its first day has passed.
 *
 * Each of the two services is there only when the game build has what it
 * needs: get_service answers NULL for one that is not, and the other still
 * works.
 *
 * For modders, not a service (docs/spec/has-dlc-v1.md): the game's own trigger
 * `has_dlc = "anvil:<plugin id>"` is true while that plugin is loaded and not
 * suspended in a single-player session. It is false in multiplayer for every
 * plugin, also one the player allowed there, so that a machine with Anvil and
 * one without it take the same branch; and false from the moment a save or a
 * new game starts to load until its session has started, so a script the game
 * runs while it loads takes the branch without the plugin. A mod that must
 * know whether a plugin's effect ran tests what the effect leaves (a flag or
 * a modifier) with the game's own triggers.
 *
 * Within API 2 (ADR 0001): fields are only appended behind `size`.
 */
#ifndef ANVIL_SCRIPT_H
#define ANVIL_SCRIPT_H

#include <anvil/anvil_plugin.h>

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ANVIL_SCRIPT_EFFECTS_SERVICE "anvil-script.effects"
#define ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION 1

/* Where an effect runs: the scope the game gives it. */
typedef struct AnvilScriptScope {
    uint32_t size;    /* set by the service */
    int32_t province; /* the scope's province ID; 0 when the scope has none */
    char country[4];  /* the scope's country tag, "RUS"; "" when it has none */
} AnvilScriptScope;

/* One execution or description of one effect. Valid only during the call.
 * `size` is anvil-script's: a plugin built with a newer header reads only that
 * many bytes (a field past it is not there), as anvil-sdk does. The same holds
 * for AnvilScriptScope and AnvilScriptDay. */
typedef struct AnvilScriptCall {
    uint32_t size; /* set by the service */
    uint32_t reserved;
    const char *key;   /* the registered key */
    const char *value; /* the right-hand side as the file has it, without quotes */
    AnvilScriptScope scope;
} AnvilScriptCall;

/* Runs where the game runs its own effects. */
typedef void (*AnvilScriptExecute)(void *context, const AnvilScriptCall *call);
/* One tooltip line, UTF-8, no line break: writes at most `capacity` bytes
 * including the terminating zero and returns the whole length; 0 for no line.
 * The scope is the one the tooltip is built for. */
typedef uint32_t (*AnvilScriptDescribe)(void *context, const AnvilScriptCall *call, char *utf8, uint32_t capacity);

typedef struct AnvilScriptEffect {
    uint32_t size;  /* sizeof(AnvilScriptEffect) as known by the caller */
    uint32_t flags; /* 0 in version 1 */
    const char *key;
    AnvilScriptExecute execute;   /* required */
    AnvilScriptDescribe describe; /* NULL: no tooltip line */
    void *context;                /* given back as is; must live for the process */
} AnvilScriptEffect;

typedef struct AnvilScriptEffectsService {
    uint32_t size; /* sizeof(AnvilScriptEffectsService) as known by anvil-script */
    /* The key is copied; the callbacks and the context must live for the
     * process. Results, in the order they are checked:
     *   INVALID_ARGUMENT  NULL arguments, or a size that does not cover execute
     *   WRONG_KIND        the caller has affects_gameplay = false
     *   WRONG_PHASE       the caller is not early, or the game already parsed an effect
     *   INVALID_ARGUMENT  the key is not "<owner>_<name>"
     *   ALREADY_EXISTS    another registration has the key
     *   UNSUPPORTED       flags other than 0
     *   OUT_OF_MEMORY     256 keys are registered already */
    AnvilResult (*register_effect)(AnvilPlugin *self, const AnvilScriptEffect *effect);
} AnvilScriptEffectsService;

/* ---- the Day end ---------------------------------------------------------- */

#define ANVIL_SCRIPT_DAY_END_SERVICE "anvil-script.day_end"
#define ANVIL_SCRIPT_DAY_END_SERVICE_VERSION 1

/* AnvilScriptDay.flags */
#define ANVIL_SCRIPT_DAY_NEW_MONTH 0x1u /* the day is the 1st: the game ran its monthly update in it */
#define ANVIL_SCRIPT_DAY_NEW_YEAR 0x2u  /* the day is 1 January: also its yearly update */

/* The day that just ended. Valid only during the call. */
typedef struct AnvilScriptDay {
    uint32_t size;  /* set by the service */
    uint32_t flags; /* ANVIL_SCRIPT_DAY_* */
    int32_t year;   /* the date the game computed this day for: the date anvil-game.day reports after the frame */
    int32_t month;  /* 1-12 */
    int32_t day;    /* 1-31 */
} AnvilScriptDay;

/* Runs on the main thread at the Day end. Must not throw. */
typedef void (*AnvilScriptDayEnd)(void *context, const AnvilScriptDay *day);

typedef struct AnvilScriptDayEndService {
    uint32_t size; /* sizeof(AnvilScriptDayEndService) as known by anvil-script */
    /* The callback and the context must live for the process. Results, in the
     * order they are checked:
     *   INVALID_ARGUMENT  NULL arguments, or a caller the core does not know
     *   WRONG_KIND        the caller has affects_gameplay = false
     *   WRONG_PHASE       the game has already ended a day in this process
     *   OUT_OF_MEMORY     64 subscriptions are there already */
    AnvilResult (*subscribe)(AnvilPlugin *self, AnvilScriptDayEnd callback, void *context);
} AnvilScriptDayEndService;

#ifdef __cplusplus
}
#endif

#endif /* ANVIL_SCRIPT_H */
