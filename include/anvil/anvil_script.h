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
 * A mod's scripted effects (docs/adr/0018-scripted-effect-runs.md): a third
 * service, anvil-script.scripted_effects, is how a gameplay plugin changes the
 * world. Inside its own Day end callback or its own effect's execute it runs
 * a scripted effect of a mod (common/scripted_effects) on a province or on a
 * country, with the values it computed as the effect's arguments. The change
 * is made by the game's own effects, at a point every multiplayer client
 * reaches in the same order.
 *
 *   - Who: a plugin with affects_gameplay = true, which depends on
 *     anvil-script.
 *   - When: only inside the caller's own Day end callback or execute. Not in
 *     describe (a tooltip changes nothing), not after a frame, and not in
 *     another plugin's callback.
 *   - What: a scripted effect by its name, as its file has it. The mod with
 *     that file must be in the playset; the game's checksum covers it.
 *   - Suspension: a suspended plugin's callbacks are not called, so it runs
 *     nothing.
 *   - Multiplayer: every client runs the same scripted effect with the same
 *     arguments, so what a plugin passes must not depend on what differs
 *     between clients. Not tried in a multiplayer game.
 *
 * Game triggers (docs/adr/0020-game-triggers.md): a fourth service,
 * anvil-script.triggers, is how a plugin asks the game's script a question.
 * It compiles a trigger once, script text the game's own reader parses, and
 * evaluates it on a province or a country, with ROOT the scope or a country
 * it names.
 *
 *   - Who: any plugin, also one with affects_gameplay = false: a question
 *     changes nothing. A gameplay plugin that acts on an answer evaluates
 *     inside its Day end or execute, with a ROOT that is the same on every
 *     client.
 *   - When: compile on the main thread once the game is ready; evaluate where
 *     anvil-game.world answers.
 *   - It writes nothing of the game's state, runs no effect and draws no
 *     random number. Ironman and multiplayer change nothing for it.
 *
 * Each of the four services is there only when the game build has what it
 * needs: get_service answers NULL for one that is not, and the others still
 * work.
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
/* Version 2: the same table, and register_effect also takes
 * ANVIL_SCRIPT_EFFECT_BLOCK. Ask for it when an effect takes a block. */
#define ANVIL_SCRIPT_EFFECTS_SERVICE_VERSION_2 2

/* AnvilScriptEffect.flags, version 2 of the service. */
/* The effect also takes a block of members:
 *     chisel_set_terrain = { terrain = mountains province = 295 }
 * Each `name = value` of the block reaches the callbacks in AnvilScriptCall's
 * members, in the file's order, and `value` is "". Limits: 32 members, a name
 * of 1-63 bytes, a value of at most 255 bytes. A member past a limit is left
 * out, and so is one whose value is itself a block (`name = { ... }` is read
 * past); each is one line in anvil.log per key. The same key with a plain
 * value (`key = value`) still works and has no members. Without the flag a
 * block is left to the game, as in version 1. */
#define ANVIL_SCRIPT_EFFECT_BLOCK 0x1u

/* Where an effect runs: the scope the game gives it. */
typedef struct AnvilScriptScope {
    uint32_t size;    /* set by the service */
    int32_t province; /* the scope's province ID; 0 when the scope has none */
    char country[4];  /* the scope's country tag, "RUS"; "" when it has none */
} AnvilScriptScope;

/* One member of a block effect's block, `name = value`, as the file has it
 * (a quoted value without its quotes). */
typedef struct AnvilScriptMember {
    const char *name;
    const char *value;
} AnvilScriptMember;

/* One execution or description of one effect. Valid only during the call.
 * `size` is anvil-script's: a plugin built with a newer header reads only that
 * many bytes (a field past it is not there), as anvil-sdk does. The same holds
 * for AnvilScriptScope and AnvilScriptDay. */
typedef struct AnvilScriptCall {
    uint32_t size; /* set by the service */
    uint32_t reserved;
    const char *key;   /* the registered key */
    const char *value; /* the right-hand side as the file has it, without quotes; "" for a block */
    AnvilScriptScope scope;
    /* Since version 2 of the service (read them only when `size` covers
     * member_count): the members of a block; NULL and 0 for `key = value`. */
    const AnvilScriptMember *members;
    uint32_t member_count;
} AnvilScriptCall;

/* Runs where the game runs its own effects. */
typedef void (*AnvilScriptExecute)(void *context, const AnvilScriptCall *call);
/* One tooltip line, UTF-8, no line break: writes at most `capacity` bytes
 * including the terminating zero and returns the whole length; 0 for no line.
 * The scope is the one the tooltip is built for. */
typedef uint32_t (*AnvilScriptDescribe)(void *context, const AnvilScriptCall *call, char *utf8, uint32_t capacity);

typedef struct AnvilScriptEffect {
    uint32_t size;  /* sizeof(AnvilScriptEffect) as known by the caller */
    uint32_t flags; /* 0 in version 1; ANVIL_SCRIPT_EFFECT_* in version 2 */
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
     *   UNSUPPORTED       version 1: flags other than 0; version 2: a flag it
     *                     does not know, or ANVIL_SCRIPT_EFFECT_BLOCK on a build
     *                     of the game whose block reader anvil-script does not know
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

/* ---- a mod's scripted effects ---------------------------------------------- */

#define ANVIL_SCRIPT_SCRIPTED_EFFECTS_SERVICE "anvil-script.scripted_effects"
#define ANVIL_SCRIPT_SCRIPTED_EFFECTS_SERVICE_VERSION 1

/* One argument: `value` takes the place of $name$ in the scripted effect.
 *   name   [A-Za-z0-9_], 1-63 bytes, without the '$'
 *   value  [A-Za-z0-9_.:@-], 1-255 bytes: a number, a name or a tag */
typedef struct AnvilScriptArgument {
    const char *name;
    const char *value;
} AnvilScriptArgument;

/* One run of one scripted effect. The texts are read during the call only. */
typedef struct AnvilScriptRun {
    uint32_t size;           /* sizeof(AnvilScriptRun) as known by the caller */
    uint32_t argument_count; /* at most 16 */
    const char *effect;      /* the scripted effect's name: [A-Za-z0-9_.-], 1-63 bytes */
    const AnvilScriptArgument *arguments; /* argument_count of them; NULL with 0 */
    int32_t province;        /* the province to run on, or 0 */
    char country[4];         /* or the country to run on, "RUS"; "" with a province */
} AnvilScriptRun;

typedef struct AnvilScriptScriptedEffectsService {
    uint32_t size; /* sizeof(AnvilScriptScriptedEffectsService) as known by anvil-script */
    /* Runs the scripted effect on a scope of its own: the province or the
     * country is the scope and its ROOT, and there is no FROM. The effect has
     * run when the call returns ANVIL_OK; what the game's parser makes of the
     * arguments is the game's (a value an effect does not take is a line in
     * error.log and an effect left out).
     *
     * The service keeps each effect it has built, by name and arguments, and
     * runs it again from there: the first run of a new set of arguments costs
     * the game's parser. It keeps 256 sets; past that the one unused longest
     * goes. A plugin that passes computed numbers should round them to few
     * values.
     *
     * A random choice inside the effect (random_list, random) comes from a
     * seed the service derives from the date, or from the scope of the
     * caller's effect, and from the place of the run in the callback: the
     * same on every client.
     *
     * Results, in the order they are checked:
     *   INVALID_ARGUMENT  NULL arguments, a size that does not cover country,
     *                     or a caller the core does not know
     *   WRONG_KIND        the caller has affects_gameplay = false
     *   WRONG_PHASE       not inside the caller's own Day end callback or
     *                     execute
     *   LIMIT             more than 16 arguments, or a run from inside a run
     *                     more than 4 deep
     *   INVALID_ARGUMENT  a name or a value that is not as above, the same
     *                     argument twice, or not exactly one of province and
     *                     country
     *   UNSUPPORTED       a province, without anvil-game.world to check it:
     *                     no anvil-game 1.29, or a save that loads (an
     *                     on_startup effect), when the world is closed
     *   NOT_FOUND         no scripted effect of that name, no country with
     *                     that tag, or no province with that ID
     *   OUT_OF_MEMORY */
    AnvilResult (*run)(AnvilPlugin *self, const AnvilScriptRun *run);
} AnvilScriptScriptedEffectsService;

/* Game triggers on a scope (docs/adr/0020-game-triggers.md,
 * docs/spec/script-triggers-v1.md): a plugin asks the game's script a
 * question. It compiles a trigger once, script text the game's own reader
 * parses, and evaluates it on a province or a country, to true or false.
 * Any plugin may ask: a question changes nothing. */
#define ANVIL_SCRIPT_TRIGGERS_SERVICE "anvil-script.triggers"
#define ANVIL_SCRIPT_TRIGGERS_SERVICE_VERSION 1

/* A compiled trigger: the caller's until it releases it. */
typedef struct AnvilScriptTrigger AnvilScriptTrigger;

/* What a trigger is evaluated on: exactly one of province and country, and
 * its ROOT. */
typedef struct AnvilScriptTriggerScope {
    uint32_t size;    /* sizeof(AnvilScriptTriggerScope) as known by the caller */
    int32_t province; /* the province to evaluate on, or 0 */
    char country[4];  /* or the country, "RUS"; "" with a province */
    char root[4];     /* ROOT, a country, "SWE"; "" for the scope itself */
} AnvilScriptTriggerScope;

typedef struct AnvilScriptTriggersService {
    uint32_t size; /* sizeof(AnvilScriptTriggersService) as known by anvil-script */
    /* Parses `text`, what a mod writes inside a trigger block
     * (`potential = { ... }`), with the game's own reader, as the game reads
     * an event's trigger:
     *     owner = { is_core = ROOT } NOT = { owned_by = ROOT }
     * A mod's scripted trigger is named inside the text, with its arguments.
     * The text is ASCII (tab, line breaks and 0x20-0x7E), at most 16384 bytes,
     * with its braces balanced and its quotes closed outside comments.
     * `source` names the text in anvil.log's line when the game refuses it:
     * printable ASCII, 1-255 bytes; NULL for the caller's id. The game's own
     * lines in error.log name no file and count lines from the text's first,
     * so a text read out of a file names the file and line in `source`. On
     * ANVIL_OK *out holds the trigger.
     *
     * Only on the main thread, once the game is ready (anvil-game.game's
     * ready and main_thread_id), so a plugin compiles when it reads its own
     * files and a modder sees a fault at the start.
     *
     * Results, in the order they are checked:
     *   INVALID_ARGUMENT  NULL text or out, or a caller the core does not know
     *   UNSUPPORTED       no anvil-game.game
     *   WRONG_PHASE       before anvil-game.ready, or not on the main thread
     *   INVALID_ARGUMENT  a text or a source that is not as above
     *   LIMIT             the caller holds 1024 compiled triggers
     *   INVALID_ARGUMENT  the game's reader reported a fault in the text (its
     *                     lines are in error.log), or the game refused the
     *                     trigger it read
     *   OUT_OF_MEMORY */
    AnvilResult (*compile)(AnvilPlugin *self, const char *text, const char *source, AnvilScriptTrigger **out);
    /* Evaluates the caller's trigger on the scope; *out is 1 for true, 0 for
     * false. A province's scope has no country of its own (the tag "---"), as
     * when the game highlights a decision's provinces; `owner = { ... }`
     * reads its owner. It writes nothing of the game's state and draws no
     * random number.
     *
     * Where anvil-game.world answers: on the main thread after an outer frame,
     * and inside anvil-script's Day end, execute and describe (ADR 0017).
     *
     * Results, in the order they are checked:
     *   INVALID_ARGUMENT  NULL arguments, a size that does not cover root, a
     *                     caller the core does not know, or a trigger that is
     *                     not the caller's
     *   UNSUPPORTED       no anvil-game.world
     *   WRONG_PHASE       where anvil-game.world does not answer
     *   INVALID_ARGUMENT  not exactly one of province (above 0) and country,
     *                     or a country or a root that is not three of
     *                     [A-Z0-9]
     *   NOT_FOUND         no province with that ID, no country with that tag */
    AnvilResult (*evaluate)(AnvilPlugin *self, const AnvilScriptTrigger *trigger, const AnvilScriptTriggerScope *scope,
                            uint32_t *out);
    /* Destroys the caller's trigger; NULL, or a trigger that is not the
     * caller's, does nothing. Any thread: a trigger released while another
     * thread evaluates it goes when that evaluation ends. */
    void (*release)(AnvilPlugin *self, AnvilScriptTrigger *trigger);
} AnvilScriptTriggersService;

#ifdef __cplusplus
}
#endif

#endif /* ANVIL_SCRIPT_H */
