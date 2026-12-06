/*
 * anvil-game: the standard plugin that knows the game's main loop
 * (docs/design.md §4, §13). It is a plugin like any other: depend on it in
 * plugin.toml ([[dependencies]] id = "anvil-game", version = "^1") and look up
 * its service, or subscribe to its events. Every event below is published on
 * the game's main thread, from anvil-game's hook of the frame function.
 *
 * Plain C11, like anvil_plugin.h. Within service version 1 fields are only
 * appended to the end of a struct; check `size` before using a later one
 * (ANVIL_GAME_HAS for the service). Since anvil-game 1.29.0 a value that came
 * later than its function (an event, a command type, a province flag) is a
 * capability, asked of its service's `supports` (ANVIL_GAME_SUPPORTS and the
 * other *_SUPPORTS; Anvil's ADR 0024).
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ANVIL_GAME_H
#define ANVIL_GAME_H

#include <anvil/anvil_plugin.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ANVIL_GAME_ID "anvil-game"

/* Once, when the game has finished initializing (the main menu is up).
 * Payload NULL. A plugin that subscribes later asks the service (ready). */
#define ANVIL_GAME_EVENT_READY "anvil-game.ready"

/* After every frame of the main loop while the game is not quitting.
 * Payload const AnvilGameFrame*. Frames drawn from inside a game update or a
 * save load are not reported. Keep the handler short: it runs every frame. */
#define ANVIL_GAME_EVENT_FRAME "anvil-game.frame"

/* A game session started or ended: a save or a new game is loaded and
 * running, or the player left it (to the menu, or by loading another save,
 * which ends the old session and starts the new one). Payload
 * const AnvilGameSession*. Anvil itself listens to it to suspend the changes
 * of plugins with affects_gameplay = true in ironman and multiplayer (§13);
 * it does so before any plugin is told. Quitting the game from a session
 * publishes no ENDED: frames stop first. */
#define ANVIL_GAME_EVENT_SESSION "anvil-game.session"

/* Since anvil-game 1.8.0: the game's main menu came up or went away (the
 * player opened the nation selection or another front-end screen, or loaded
 * a game). Payload NULL; ask the service (main_menu). Published after the
 * frame that saw the change. */
#define ANVIL_GAME_EVENT_MAIN_MENU "anvil-game.main_menu"

/* Since anvil-game 1.29.0 (ANVIL_GAME_CAN_EVENT_IN_GAME_MENU): the game's
 * in-game menu (the one Esc opens in a campaign) came up or went away. Payload
 * NULL; ask the service (in_game_menu). Published after the frame that saw the
 * change. */
#define ANVIL_GAME_EVENT_IN_GAME_MENU "anvil-game.in_game_menu"

typedef struct AnvilGameFrame {
    uint32_t size;   /* sizeof(AnvilGameFrame) as known by anvil-game */
    uint32_t reserved;
    uint64_t number; /* the game's own frame counter after this frame */
} AnvilGameFrame;

typedef enum AnvilGameSessionChange {
    ANVIL_GAME_SESSION_STARTED = 1,
    ANVIL_GAME_SESSION_ENDED = 2
} AnvilGameSessionChange;

/* session() and date() below write their struct whole, whatever its `size`
 * holds (a caller need not set it): AnvilGameSession and AnvilGameDate do not
 * grow within version 1 of the service, and a new field comes in a new struct
 * with a function of its own. A reader of the events' payloads reads only
 * `size` bytes, as for every payload. */
typedef struct AnvilGameSession {
    uint32_t size;        /* sizeof(AnvilGameSession) as known by anvil-game */
    uint32_t change;      /* AnvilGameSessionChange; ENDED carries the flags the session had */
    uint32_t ironman;     /* nonzero: an ironman game */
    uint32_t multiplayer; /* nonzero: a multiplayer game */
    uint64_t number;      /* 1 for the first session since the game started, then 2, ... */
} AnvilGameSession;

/* The in-game date of a running session, as the game's top bar shows it.
 * Years have 365 days: the game has no leap days. */
typedef struct AnvilGameDate {
    uint32_t size;    /* sizeof(AnvilGameDate) as known by anvil-game */
    int32_t year;     /* e.g. 1444 */
    uint32_t month;   /* 1..12 */
    uint32_t day;     /* 1..31 */
    uint64_t session; /* AnvilGameSession.number of the session it belongs to */
} AnvilGameDate;

/* Work for the main thread; `context` is the caller's. */
typedef void (*AnvilGameWork)(void *context);

#define ANVIL_GAME_SERVICE "anvil-game.game"
#define ANVIL_GAME_SERVICE_VERSION 1

typedef struct AnvilGameService {
    uint32_t size; /* sizeof(AnvilGameService) as known by anvil-game */

    /* Nonzero once ANVIL_GAME_EVENT_READY was published. */
    int (*ready)(void);
    /* The game's main thread (the thread of the main loop); 0 before its
     * first frame. */
    uint32_t (*main_thread_id)(void);
    /* The frame number of the last ANVIL_GAME_EVENT_FRAME; 0 before it. */
    uint64_t (*frame_number)(void);
    /* Queues `work` to run on the main thread after the next frame of the
     * main loop, in the order queued, before that frame's
     * ANVIL_GAME_EVENT_FRAME. Callable from any thread, also from the main
     * thread (it then runs a frame later). Work still queued when the game
     * quits never runs, and frames stop while a save loads, so never wait for
     * it without a limit. ANVIL_ERROR_INVALID_ARGUMENT for a NULL `work`. */
    AnvilResult (*run_on_main_thread)(AnvilGameWork work, void *context);
    /* The current session: nonzero and *out filled (change =
     * ANVIL_GAME_SESSION_STARTED) while one runs, 0 otherwise. `out` may be
     * NULL. Its view is as of the last frame of the main loop. */
    int (*session)(AnvilGameSession *out);

    /* Since anvil-game 1.6.0; check with ANVIL_GAME_HAS(service, date). */

    /* The current date: nonzero and *out filled while a session runs, 0 when
     * no game is loaded (the main menu, a save loading from it). Callable
     * from any thread; `out` may be NULL. Like session(), its view is as of
     * the last frame of the main loop, and out->session is the number
     * session() reports: while a save loads from a running game no frame
     * runs, so the old session and its last date stay until the load ends. */
    int (*date)(AnvilGameDate *out);

    /* Since anvil-game 1.8.0; check with ANVIL_GAME_HAS(service, main_menu). */

    /* Nonzero while the game shows its main menu: the game is ready, no
     * session runs and the front end is in its main-menu state, as of the
     * last frame of the main loop; 0 on the nation selection and the other
     * front-end screens, in a game, and while a frame is drawn inside a game
     * update or a save load (the loading screen). Callable from any thread. */
    int (*main_menu)(void);

    /* Since anvil-game 1.14.0; check with ANVIL_GAME_HAS(service, out_of_sync). */

    /* The session's ANVIL_GAME_OOS_* flags as of the last frame of the main
     * loop; 0 in sync, with no session, or on a game build without these
     * symbols. Callable from any thread. */
    uint32_t (*out_of_sync)(void);

    /* Since anvil-game 1.18.0; check with ANVIL_GAME_HAS(service, keyboard). */

    /* Whether the game's GUI takes the keyboard for itself: nonzero and *flags
     * set to ANVIL_GAME_KEYBOARD_* (0 when it does not), or 0 when this build
     * declares the symbols absent. Read-only and live, not as of a frame: the
     * GUI belongs to the main thread, where the game window's procedure also
     * runs, so ask there; another thread may see a state a moment old.
     * `flags` may be NULL. anvil-overlay.input uses it to hold plugin keys
     * back while the player types. */
    int (*keyboard)(uint32_t *flags);

    /* Since anvil-game 1.23.0; check with ANVIL_GAME_HAS(service, restart). */

    /* Asks the game for its own restart (Anvil's ADR 0012): the game quits as
     * from its menu and starts eu4.exe again with the same launch options and
     * playset; the new process opens the main menu. Call it only on the
     * player's request, never on a timer or a game event. Callable from any
     * thread; it only queues the request, and anvil-game acts on it after the
     * next frame of the main loop, on the main thread, checking it again with
     * that frame's state:
     *   - no session (the main menu, the nation selection, the other front-end
     *     screens): the game restarts at the end of that frame;
     *   - a single-player session: only with ANVIL_GAME_RESTART_CLOSE_CAMPAIGN,
     *     the caller's word that the player accepted closing the campaign. The
     *     game runs its own Exit to Menu (an ironman campaign is saved, any
     *     other loses its progress since the last save) and restarts; with a
     *     plugin that turns Exit to Menu into a return to the main menu
     *     (Hamweard), the restart comes at the main menu that follows.
     * `self` is the caller's handle, for the log.
     * ANVIL_ERROR_WRONG_PHASE: the game is not ready or quits, a multiplayer
     * session runs, or a single-player session runs and `flags` lacks
     * ANVIL_GAME_RESTART_CLOSE_CAMPAIGN (as of the last frame);
     * ANVIL_ERROR_INVALID_ARGUMENT: an unknown flag; ANVIL_ERROR_UNSUPPORTED:
     * this build declares the symbols absent. ANVIL_OK again while a request
     * waits changes nothing but its flags. */
    AnvilResult (*restart)(AnvilPlugin *self, uint32_t flags);

    /* Since anvil-game 1.24.0; check with ANVIL_GAME_HAS(service, speed) or
     * ANVIL_GAME_HAS(service, user_dir). */

    /* The game speed as the speed bar shows it, 1 to 5: nonzero and *out set
     * while a session runs, 0 otherwise (*out untouched). It keeps its value
     * while the game is paused. As of the last frame of the main loop, like
     * date(); callable from any thread; `out` may be NULL. anvil-game.commands
     * sets it (ANVIL_GAME_COMMAND_SPEED). */
    int (*speed)(int32_t *out);
    /* Whether the game is paused, by the game speed's own check: nonzero while a
     * session runs and is paused, with *flags set to one reason
     * (ANVIL_GAME_PAUSE_*): PLAYER while the player's pause is on, whether or
     * not the game holds a pause of its own as well, else GAME; 0 while it runs
     * on or no session runs (*flags 0). After the player resumes, the game may
     * stay paused, and paused() says GAME from the next frame.
     * As of the last frame of the main loop; callable from any thread; `flags`
     * may be NULL. Whether a pause came from going out of sync is
     * out_of_sync()'s ANVIL_GAME_OOS_PAUSED. */
    int (*paused)(uint32_t *flags);
    /* The game's own write folder, where it keeps "save games", "logs" and
     * settings.txt: PhysFS' write directory (by default
     * Documents\Paradox Interactive\Europa Universalis IV, or what -userdir
     * and userdir.txt choose), with backslashes and no trailing one. NULL until the
     * game set it at start-up (it has by anvil-game.ready) and on a build that
     * declares the symbol absent. The string belongs to anvil-game, does not
     * change once given and stays valid until the process exits; callable
     * from any thread. */
    const wchar_t *(*user_dir)(void);

    /* Since anvil-game 1.29.0; ask with ANVIL_GAME_SUPPORTS. */

    /* Nonzero when this anvil-game, on this game build, publishes the event
     * `capability` (ANVIL_GAME_CAN_EVENT_*); 0 for one it does not or a number
     * it does not know. The answer does not change while the process runs;
     * callable from any thread. */
    int (*supports)(uint32_t capability);

    /* Since anvil-game 1.29.0; check with ANVIL_GAME_HAS(service, in_game_menu). */

    /* Nonzero while the game shows its in-game menu, the one Esc opens in a
     * campaign (Resume, Save, Settings, Exit to Menu): a session runs and the
     * menu's window is shown, as of the last frame of the main loop; 0 in the
     * front end, while its Save, Load or Settings window replaces it, while a
     * frame is drawn inside a game update or a save load, and on a game build
     * without its symbol (ANVIL_GAME_SUPPORTS(service,
     * ANVIL_GAME_CAN_EVENT_IN_GAME_MENU) says 0 there). Callable from any
     * thread. */
    int (*in_game_menu)(void);
} AnvilGameService;

/* restart(): the player accepted closing a running single-player campaign. */
#define ANVIL_GAME_RESTART_CLOSE_CAMPAIGN 0x1u

/* paused(): the player's pause, the one the space bar and the pause button
 * toggle. */
#define ANVIL_GAME_PAUSE_PLAYER 0x1u
/* paused(): in single player, the game's own list of pauses is not empty
 * (paused for a reason other than the player's), and the player's pause is
 * off; never together with ANVIL_GAME_PAUSE_PLAYER. */
#define ANVIL_GAME_PAUSE_GAME 0x2u

/* Nonzero when `service` provides `field`. */
#define ANVIL_GAME_HAS(service, field) \
    ((service)->size >= offsetof(AnvilGameService, field) + sizeof((service)->field))

/* --- Since anvil-game 1.29.0: capabilities ----------------------------------
 *
 * Anvil's ADR 0024. A function is found by `size` (ANVIL_GAME_HAS and the other
 * *_HAS macros). A value that came later than its function, or that a game
 * build may lack, is a capability: a number of its service's, from 1, appended
 * and never reused, that the service's `supports` answers for this anvil-game
 * on this game build. A value that came with its function and that every
 * build has has no number: its function's *_HAS says it. A service version
 * never announces a function or a capability.
 *
 * The events of anvil-game.game. PLAYER, WAR, PENDING and PROVINCE_OWNER come
 * only where anvil-game.world is, WAR and PENDING only where a port declared
 * their symbols, OOS only where it declared the out-of-sync symbols, SAVE
 * and LOAD only where it declared the game's save and load functions, and
 * PEACE only where anvil-game.world is and it declared the game's peace, and
 * IN_GAME_MENU only where it declared the in-game menu's window. */
#define ANVIL_GAME_CAN_EVENT_READY 1u
#define ANVIL_GAME_CAN_EVENT_FRAME 2u
#define ANVIL_GAME_CAN_EVENT_SESSION 3u
#define ANVIL_GAME_CAN_EVENT_MAIN_MENU 4u
#define ANVIL_GAME_CAN_EVENT_OOS 5u
#define ANVIL_GAME_CAN_EVENT_DAY 6u
#define ANVIL_GAME_CAN_EVENT_MONTH 7u
#define ANVIL_GAME_CAN_EVENT_YEAR 8u
#define ANVIL_GAME_CAN_EVENT_PLAYER 9u
#define ANVIL_GAME_CAN_EVENT_WAR 10u
#define ANVIL_GAME_CAN_EVENT_PENDING 11u
#define ANVIL_GAME_CAN_EVENT_PROVINCE_OWNER 12u /* since anvil-game 1.29.0 */
#define ANVIL_GAME_CAN_EVENT_SAVE 13u           /* since anvil-game 1.29.0 */
#define ANVIL_GAME_CAN_EVENT_LOAD 14u           /* since anvil-game 1.29.0 */
#define ANVIL_GAME_CAN_EVENT_PEACE 15u          /* since anvil-game 1.29.0 */
#define ANVIL_GAME_CAN_EVENT_IN_GAME_MENU 16u   /* since anvil-game 1.29.0 */

/* Nonzero when `service` has `supports` and it answers yes for `capability`.
 * An anvil-game without `supports` (1.28.0 and older) is older than the rule.
 * It publishes READY, FRAME and SESSION; MAIN_MENU when
 * ANVIL_GAME_HAS(service, main_menu); OOS, DAY, MONTH, YEAR, PLAYER and WAR when
 * ANVIL_GAME_HAS(service, out_of_sync) (1.14.0: they came in 1.11.0, which its
 * table does not tell apart); PENDING when ANVIL_GAME_HAS(service, restart)
 * (1.23.0: it came in 1.21.0). It cannot say whether this game build has an
 * event's symbols. The SDKs' typed wrappers answer that way for such a
 * provider; this macro answers 0. */
#define ANVIL_GAME_SUPPORTS(service, capability)                                   \
    (ANVIL_GAME_HAS(service, supports) && (service)->supports != NULL &&           \
     (service)->supports(capability) != 0)

/* --- Since anvil-game 1.18.0: the GUI's keyboard ----------------------------
 *
 * TEXT: a text field of the game has focus (chat, a save's name, the console,
 * the province finder) and gets the keys.
 * SHORTCUT: the game's shortcut editor waits for the key of a shortcut and gets
 * every key. */
#define ANVIL_GAME_KEYBOARD_TEXT 0x1u
#define ANVIL_GAME_KEYBOARD_SHORTCUT 0x2u

/* --- Since anvil-game 1.14.0: out of sync ----------------------------------
 *
 * A multiplayer game whose machines no longer agree. Read-only.
 *
 * DETECTED: this game's checksums differed from the host's. Only a client
 * compares them, so the host never has this flag.
 * PAUSED: the game is paused because a machine went out of sync.
 *
 * ANVIL_GAME_EVENT_OOS comes after the outer frame in which the flags changed,
 * while a session runs. A session starts from 0, and its end publishes nothing:
 * ANVIL_GAME_EVENT_SESSION says that. Payload AnvilGameOosChange. */
#define ANVIL_GAME_OOS_DETECTED 0x1u
#define ANVIL_GAME_OOS_PAUSED 0x2u

#define ANVIL_GAME_EVENT_OOS "anvil-game.oos"

typedef struct AnvilGameOosChange {
    uint32_t size;     /* sizeof(AnvilGameOosChange) as known by anvil-game */
    uint32_t flags;    /* ANVIL_GAME_OOS_* now */
    uint32_t previous; /* ANVIL_GAME_OOS_* before */
    uint32_t reserved;
    uint64_t session;  /* AnvilGameSession.number */
} AnvilGameOosChange;

/* --- Since anvil-game 1.11.0: the campaign ---------------------------------
 *
 * Reads and events for a plugin with no game addresses. All of it only reads:
 * it calls no game code and changes nothing, so it needs no
 * affects_gameplay = true. What a plugin then does with the answers is its own
 * affair: frames differ between the machines of a multiplayer game, so these
 * events are local observations, not a clock for anything that must match
 * there. Anvil's ADR 0004 has the reasons. */

/* A country's tag: three characters and a NUL, "" for no country. */
typedef struct AnvilGameTag {
    char text[4];
} AnvilGameTag;

/* After the outer frame in which the date moved, while a session runs. Each is
 * published at most once per frame: `days` says how many days it covers, 1 in
 * a single-player game, perhaps more on a multiplayer client. So .month and
 * .year come after .day of the same frame, and by then the game has run its
 * monthly and yearly updates. Nothing is published for the first date of a
 * session, across a load, or for a date that goes back. Payload
 * const AnvilGameDateChange*, valid for the handler. */
#define ANVIL_GAME_EVENT_DAY "anvil-game.day"
#define ANVIL_GAME_EVENT_MONTH "anvil-game.month"
#define ANVIL_GAME_EVENT_YEAR "anvil-game.year"

typedef struct AnvilGameDateChange {
    uint32_t size; /* sizeof(AnvilGameDateChange) as known by anvil-game */
    uint32_t days;
    AnvilGameDate date;
    AnvilGameDate previous;
} AnvilGameDateChange;

/* After the outer frame in which the player's country changed within a
 * session: a formed nation, observe mode, the console's tag. Not for the first
 * country of a session. Payload const AnvilGamePlayerChange*. */
#define ANVIL_GAME_EVENT_PLAYER "anvil-game.player"

typedef struct AnvilGamePlayerChange {
    uint32_t size; /* sizeof(AnvilGamePlayerChange) as known by anvil-game */
    AnvilGameTag tag;
    AnvilGameTag previous;
    uint64_t session; /* AnvilGameSession.number */
} AnvilGamePlayerChange;

/* A war started or ended, after the outer frame of the day it happened. The
 * wars are compared once a game day, so a war that starts and ends within one
 * day is not reported. Not for the wars a session starts with, and no ENDED
 * for those still running when it ends: at a session's start ask war_ids.
 * Payload const AnvilGameWarChange*, with its name, valid for the handler. */
#define ANVIL_GAME_EVENT_WAR "anvil-game.war"

typedef enum AnvilGameWarChangeKind {
    ANVIL_GAME_WAR_STARTED = 1,
    ANVIL_GAME_WAR_ENDED = 2
} AnvilGameWarChangeKind;

typedef struct AnvilGameWarChange {
    uint32_t size;   /* sizeof(AnvilGameWarChange) as known by anvil-game */
    uint32_t change; /* AnvilGameWarChangeKind */
    uint64_t war;    /* the id of AnvilGameWar: no longer valid for ENDED */
    AnvilGameTag attacker;
    AnvilGameTag defender;
    const char *name; /* UTF-8, as the game names the war */
    uint64_t session; /* AnvilGameSession.number */
} AnvilGameWarChange;

/* Since anvil-game 1.29.0 (ANVIL_GAME_CAN_EVENT_PROVINCE_OWNER): a province
 * changed owner, after the outer frame of the day it happened, one event per
 * province and after that day's anvil-game.war. The owners are compared once a
 * game day, so a province that changes owner and changes back within one day
 * is not reported, and a change made while the game is paused (a peace signed
 * in a pause) comes with the next day. None for the owners a session starts
 * with: at a session's start ask province(). Payload const
 * AnvilGameProvinceOwnerChange*, valid for the handler. */
#define ANVIL_GAME_EVENT_PROVINCE_OWNER "anvil-game.province_owner"

typedef struct AnvilGameProvinceOwnerChange {
    uint32_t size;         /* sizeof(AnvilGameProvinceOwnerChange) as known by anvil-game */
    int32_t province;      /* the province's ID */
    AnvilGameTag owner;    /* the owner now; "" when none (a colony given up) */
    AnvilGameTag previous; /* the owner the day before; "" when none (a new colony) */
    uint64_t session;      /* AnvilGameSession.number */
} AnvilGameProvinceOwnerChange;

/* Since anvil-game 1.29.0 (ANVIL_GAME_CAN_EVENT_SAVE): the game saved, or
 * tried to. Every save of the player goes through the one game function this
 * event watches: the save window's, the autosave's, an ironman or a cloud
 * save; the saves the game writes through its own command (the console's save,
 * a multiplayer hot-join) and an out-of-sync dump do not. Published after the outer frame in
 * which that function returned, one event per save, before that frame's
 * anvil-game.session. Payload const AnvilGameSave*, valid for the handler. */
#define ANVIL_GAME_EVENT_SAVE "anvil-game.save"

/* AnvilGameSave.flags, as the game asked for the save. */
#define ANVIL_GAME_SAVE_IRONMAN 0x1u
#define ANVIL_GAME_SAVE_CLOUD 0x2u
#define ANVIL_GAME_SAVE_AUTOSAVE 0x4u
#define ANVIL_GAME_SAVE_COMPRESSED 0x8u
#define ANVIL_GAME_SAVE_BINARY 0x10u

typedef struct AnvilGameSave {
    uint32_t size;      /* sizeof(AnvilGameSave) as known by anvil-game */
    uint32_t status;    /* 0: written; else the game's reason: 1 an invalid file, 2 no space on
                         * the drive, 3 no space in the buffer, 4 no cloud connection, 5 other */
    uint32_t flags;     /* ANVIL_GAME_SAVE_* */
    uint32_t reserved;
    const char *name;   /* UTF-8, the name the game saved under, as it was given */
    AnvilGameDate date; /* the session's date after that frame; size 0 outside a session */
} AnvilGameSave;

/* Since anvil-game 1.29.0 (ANVIL_GAME_CAN_EVENT_LOAD): the game loaded a save,
 * or tried to, from the main menu, the load window, a multiplayer join or a
 * plugin's work. Published after the outer frame in which the game's load
 * function returned (for a load in work queued with run_on_main_thread, after
 * the next one), before the anvil-game.session events of that frame: the
 * session a load begins comes after it. Payload const AnvilGameLoad*, valid
 * for the handler. */
#define ANVIL_GAME_EVENT_LOAD "anvil-game.load"

typedef struct AnvilGameLoad {
    uint32_t size;     /* sizeof(AnvilGameLoad) as known by anvil-game */
    uint32_t loaded;   /* nonzero: the game loaded it; 0: the game's load failed */
    const char *name;  /* UTF-8, the file as the game opened it */
} AnvilGameLoad;

/* Since anvil-game 1.29.0 (ANVIL_GAME_CAN_EVENT_PEACE): a peace was signed. The
 * game runs a peace treaty through one function, whoever offered it (the
 * player's peace window, the AI, a demand accepted); this event watches it. A
 * war that ends without a treaty (its leader gone, a script's white peace)
 * comes only as anvil-game.war's ENDED. Published after the outer frame in
 * which the treaty ran, before that frame's anvil-game.war and
 * anvil-game.province_owner: what the terms changed comes after it (the
 * owners, compared once a day, with the next day when it was signed in a
 * pause). Payload const AnvilGamePeace*, valid for the handler. */
#define ANVIL_GAME_EVENT_PEACE "anvil-game.peace"

/* AnvilGamePeace.flags */
#define ANVIL_GAME_PEACE_DEMAND 0x1u /* the side that takes asked for it; else the side that gives offered it */
#define ANVIL_GAME_PEACE_WHITE 0x2u  /* no term was chosen: a white peace */

typedef struct AnvilGamePeace {
    uint32_t size;      /* sizeof(AnvilGamePeace) as known by anvil-game */
    uint32_t flags;     /* ANVIL_GAME_PEACE_* */
    uint64_t war;       /* the id of AnvilGameWar between the two, as it ran when the treaty was
                         * signed; 0 when anvil-game found none. The war may have ended since:
                         * anvil-game.war tells it, with this id */
    AnvilGameTag giver; /* the negotiator of the side that gives (the side that lost) */
    AnvilGameTag taker; /* the negotiator of the side that takes */
    uint32_t terms;     /* the number of terms chosen; 0 for a white peace */
    uint32_t reserved;
    uint64_t session;   /* AnvilGameSession.number */
} AnvilGamePeace;

/* AnvilGameProvince.flags. Ask anvil-game.world whether it has the later ones
 * (ANVIL_GAME_WORLD_CAN_PROVINCE_*): an older anvil-game leaves them 0. */
#define ANVIL_GAME_PROVINCE_LAND 0x1u      /* not a sea or a lake */
#define ANVIL_GAME_PROVINCE_WASTELAND 0x2u
#define ANVIL_GAME_PROVINCE_HRE 0x4u       /* since anvil-game 1.26.0: part of the Holy Roman Empire */
#define ANVIL_GAME_PROVINCE_CITY 0x8u      /* since anvil-game 1.26.0: a city, not a colony */
#define ANVIL_GAME_PROVINCE_COASTAL 0x10u  /* since anvil-game 1.26.0: land the game counts as coastal */
#define ANVIL_GAME_PROVINCE_STATE 0x20u    /* since anvil-game 1.27.0: in a state of its owner's, not a territory */

/* AnvilGameProvince.values, since anvil-game 1.27.0: the fields below this game build has. */
#define ANVIL_GAME_PROVINCE_VALUE_LOCAL_AUTONOMY 0x1u
#define ANVIL_GAME_PROVINCE_VALUE_DEVASTATION 0x2u
#define ANVIL_GAME_PROVINCE_VALUE_TRADE_POWER 0x4u

/* AnvilGameCountry.flags */
#define ANVIL_GAME_COUNTRY_OBSERVER 0x1u   /* the observer's pseudo-country */

/* The `which` of countries (since anvil-game 1.29.0). */
#define ANVIL_GAME_COUNTRIES_ALL 0u    /* every country of the game's list */
#define ANVIL_GAME_COUNTRIES_ON_MAP 1u /* those that own a province now: AnvilGameCountry.province_count > 0 */

/* AnvilGameCountry.values: the fields below this game build has. */
#define ANVIL_GAME_VALUE_TREASURY 0x1u
#define ANVIL_GAME_VALUE_STABILITY 0x2u
#define ANVIL_GAME_VALUE_PRESTIGE 0x4u
#define ANVIL_GAME_VALUE_MANPOWER 0x8u
#define ANVIL_GAME_VALUE_MONTHLY_INCOME 0x10u

/* Set `size` to sizeof(the struct) before a call: only that much is written,
 * so a plugin built against an older header stays safe. After the call `size`
 * holds how much was written: the caller's size, or less when the caller's
 * header is newer than anvil-game, so a field past it was not filled (since
 * anvil-game 1.29.0; an older one leaves the caller's size there). The same
 * holds for every struct of these services that the caller sizes. Values
 * marked x 1000 are as the game stores them: 4500 is 4.5. */
typedef struct AnvilGameProvince {
    uint32_t size;
    int32_t id;
    AnvilGameTag owner;
    AnvilGameTag controller;
    int32_t base_tax;        /* x 1000, without the capital's bonus */
    int32_t base_production; /* x 1000 */
    int32_t base_manpower;   /* x 1000 */
    uint32_t flags;          /* ANVIL_GAME_PROVINCE_* */
    /* Since anvil-game 1.27.0 */
    uint32_t values;         /* ANVIL_GAME_PROVINCE_VALUE_*; a field without its bit is 0 */
    int32_t local_autonomy;  /* x 1000: as the game shows it, within the province's minimum and maximum */
    int32_t devastation;     /* x 1000, 0 to 100000 */
    int32_t trade_power;     /* x 1000: its trade power in its trade node, as of the game's last update */
} AnvilGameProvince;

typedef struct AnvilGameCountry {
    uint32_t size;
    AnvilGameTag tag;
    int32_t capital;        /* a province ID; 0: none */
    int32_t province_count; /* > 0: the country exists on the map */
    uint32_t flags;         /* ANVIL_GAME_COUNTRY_* */
    uint32_t values;        /* ANVIL_GAME_VALUE_*; a field without its bit is 0 */
    int32_t treasury;       /* x 1000, ducats */
    int32_t stability;      /* x 1000 */
    int32_t prestige;       /* x 1000 */
    int32_t manpower;       /* x 1000 of the game's thousands: 25000 is 25 000 men */
    int32_t monthly_income; /* x 1000: the income total of the economy view, before expenses, as of the last
                             * monthly update */
} AnvilGameCountry;

typedef struct AnvilGameWar {
    uint32_t size;
    uint32_t reserved;
    uint64_t id;           /* stays the same while the war runs; the game's address, so a later war may reuse it */
    AnvilGameTag attacker; /* who started it */
    AnvilGameTag defender; /* whom it was declared on */
} AnvilGameWar;

/* AnvilGameWorldService.war_side */
#define ANVIL_GAME_WAR_ATTACKERS 0u
#define ANVIL_GAME_WAR_DEFENDERS 1u

/* --- Since anvil-game 1.15.0: units ---------------------------------------- */

/* AnvilGameUnit.kind, AnvilGameUnitRef.kind */
#define ANVIL_GAME_UNIT_ARMY 0u
#define ANVIL_GAME_UNIT_NAVY 1u

/* AnvilGameUnit.mission: what the unit does on its own, by the game's numbers. */
#define ANVIL_GAME_MISSION_UNKNOWN (-1) /* not one the service could read */
#define ANVIL_GAME_MISSION_NONE 0       /* no mission: the player moves it */
#define ANVIL_GAME_MISSION_PROTECT_TRADE 1
#define ANVIL_GAME_MISSION_PRIVATEER 2
#define ANVIL_GAME_MISSION_HUNT_PIRATES 3
#define ANVIL_GAME_MISSION_PATROL 4
#define ANVIL_GAME_MISSION_EXPLORE 5
#define ANVIL_GAME_MISSION_EVADE 6
#define ANVIL_GAME_MISSION_HUNT_FLEETS 7
#define ANVIL_GAME_MISSION_BLOCKADE 8
#define ANVIL_GAME_MISSION_INTERCEPT 9
#define ANVIL_GAME_MISSION_REPAIR 10
#define ANVIL_GAME_MISSION_CIRCUMNAVIGATE 11
#define ANVIL_GAME_MISSION_EXPLORE_LAND 12
#define ANVIL_GAME_MISSION_HUNT_REBELS 13
#define ANVIL_GAME_MISSION_SIEGE 14     /* besiege the enemy's provinces on its own */
#define ANVIL_GAME_MISSION_DRILL 15

typedef struct AnvilGameUnit {
    uint32_t size;
    uint32_t kind;        /* ANVIL_GAME_UNIT_* */
    uint64_t id;          /* the game's id: stays the same while the unit exists */
    AnvilGameTag country; /* the country it belongs to */
    int32_t location;     /* the province it is in or at; 0: none */
    int32_t mission;      /* ANVIL_GAME_MISSION_* */
    uint32_t subunits;    /* regiments or ships */
    int32_t strength;     /* the sum of the regiments' or ships' strength, x 1000: men for an army */
    uint32_t reserved;
    uint64_t leader;      /* the leader's id; 0: no leader */
} AnvilGameUnit;

/* One unit of the player's selection. It comes in arrays and has no `size`,
 * so it never grows within version 1: more about a unit comes from unit(). */
typedef struct AnvilGameUnitRef {
    uint64_t id;
    AnvilGameTag country;
    uint32_t kind; /* ANVIL_GAME_UNIT_* */
} AnvilGameUnitRef;

/* --- Since anvil-game 1.20.0: rulers, heirs and consorts ------------------- */

/* The `kind` of the monarch calls: the game's own numbers. */
#define ANVIL_GAME_MONARCH_RULER 0u
#define ANVIL_GAME_MONARCH_HEIR 1u
#define ANVIL_GAME_MONARCH_CONSORT 2u

/* AnvilGameMonarch.flags */
#define ANVIL_GAME_MONARCH_FEMALE 0x1u
#define ANVIL_GAME_MONARCH_REGENCY 0x2u /* a regency council or a regent rules for them */

typedef struct AnvilGameMonarch {
    uint32_t size;
    uint32_t kind;          /* ANVIL_GAME_MONARCH_RULER, _HEIR or _CONSORT */
    uint64_t id;            /* the game's id of the person: stays the same while they live */
    AnvilGameTag country;   /* the country asked about */
    uint32_t flags;         /* ANVIL_GAME_MONARCH_FEMALE, _REGENCY */
    int32_t adm;            /* skills as the game stores them, without modifiers */
    int32_t dip;
    int32_t mil;
    int32_t claim;          /* an heir's claim strength x 1000; 0 for a ruler or a consort */
    AnvilGameDate birth;    /* its `session` is the current one */
    uint64_t leader;        /* the id of the leader they also are (AnvilGameUnit.leader); 0: none */
} AnvilGameMonarch;

/* --- Since anvil-game 1.20.0: flags ----------------------------------------- */

/* One flag that is set. It comes in arrays and has no `size`, so it never
 * grows within version 1. */
typedef struct AnvilGameFlag {
    int32_t id;         /* from flag_id; flag_name gives the name back */
    uint32_t reserved;
    AnvilGameDate date; /* when it was set; its `session` is the current one */
} AnvilGameFlag;

/* --- Since anvil-game 1.21.0: pending events ---------------------------------
 *
 * The events waiting for a country's choice, from the game's own list of pending
 * events. The list holds every country's events with options; an AI's and a
 * hidden event leave it in the frame after they came, so the service counts an
 * entry only once it was there at two outer frames in a row (and every entry a
 * session starts with, a loaded save's included). A real event shows up at most
 * one frame late. A save keeps the AI's and the hidden entries that were waiting
 * when it was written, and after its load they count as well while the game
 * has not run them: ANVIL_GAME_PENDING_HIDDEN tells the hidden ones. */

/* AnvilGamePendingEvent.flags */
#define ANVIL_GAME_PENDING_HIDDEN 0x1u /* the event is hidden: the game shows no window for it */

typedef struct AnvilGamePendingEvent {
    uint32_t size;
    int32_t pending_id;        /* what ANVIL_GAME_COMMAND_EVENT_OPTION takes; unique while it waits */
    AnvilGameTag country;      /* the country it waits for, by the game's rule ("" for none) */
    int32_t province;          /* the scope's province; 0 for a country event */
    uint32_t options;          /* the event's options in its file; the window may disable some */
    uint32_t flags;            /* ANVIL_GAME_PENDING_* */
    AnvilGameDate auto_select; /* the game chooses for the player the day after; `session` is the current one */
} AnvilGamePendingEvent;

/* After an outer frame, a pending event of the player's own country (the one
 * anvil-game.commands acts for) that came or left since the last outer frame:
 * chosen by the player, by EVENT_OPTION, or by the game on its auto-select date.
 * Not for the events a session starts with, and nothing when the player's
 * country changes (a new baseline then: ask pending_events). Payload
 * const AnvilGamePendingChange*, valid for the handler. */
#define ANVIL_GAME_EVENT_PENDING "anvil-game.pending_event"

typedef enum AnvilGamePendingChangeKind {
    ANVIL_GAME_PENDING_ADDED = 1,
    ANVIL_GAME_PENDING_REMOVED = 2
} AnvilGamePendingChangeKind;

typedef struct AnvilGamePendingChange {
    uint32_t size;       /* sizeof(AnvilGamePendingChange) as known by anvil-game */
    uint32_t change;     /* AnvilGamePendingChangeKind */
    int32_t pending_id;  /* no longer valid for REMOVED */
    AnvilGameTag country;
    uint64_t session;    /* AnvilGameSession.number */
} AnvilGamePendingChange;

/* --- Since anvil-game 1.21.0: statistics ------------------------------------ */

/* The `kind` of country_statistics: the four series of the game's graphs. */
#define ANVIL_GAME_STATISTIC_INCOME 0u      /* the income graph, whole ducats (the game's value / 1000, truncated) */
#define ANVIL_GAME_STATISTIC_SCORE 1u       /* the score, whole points (/ 1000, truncated) */
#define ANVIL_GAME_STATISTIC_NATION_SIZE 2u /* the provinces it owns, a count */
#define ANVIL_GAME_STATISTIC_INFLATION 3u   /* inflation, whole percent (/ 1000, truncated) */

/* One year of a series. It comes in arrays and has no `size`, so it never grows
 * within version 1. Unlike the rest of the service the value is not x 1000. */
typedef struct AnvilGameStatisticPoint {
    int32_t year;  /* the year whose 1 January wrote it: 1720 holds the value at the end of 1719 */
    int32_t value;
} AnvilGameStatisticPoint;

/* --- Since anvil-game 1.21.0: timed modifiers ------------------------------ */

/* AnvilGameTimedModifier.flags */
#define ANVIL_GAME_TIMED_HIDDEN 0x1u   /* hidden = yes: the game's windows do not list it */
#define ANVIL_GAME_TIMED_RULER 0x2u    /* a ruler modifier (add_ruler_modifier): it goes with the ruler */
#define ANVIL_GAME_TIMED_NO_END 0x4u   /* given for good (duration = -1): no end date; `end` is all 0 */
#define ANVIL_GAME_TIMED_NO_START 0x8u /* the game keeps no start date; `start` is all 0 */

/* One named modifier a country or a province has for a time, as an effect such
 * as add_country_modifier or add_province_modifier gave it: what
 * has_country_modifier and has_province_modifier look for. It comes in arrays
 * and has no `size`, so it never grows within version 1; its key comes from the
 * matching _keys call. Triggered and static modifiers are not among them. The
 * list is the game's own, so it also holds a few the game sets up by itself and
 * leaves out of a save, such as world_port. */
typedef struct AnvilGameTimedModifier {
    uint32_t flags;      /* ANVIL_GAME_TIMED_* */
    uint32_t reserved;
    AnvilGameDate start; /* when it was given; its `session` is the current one */
    AnvilGameDate end;   /* when it ends: the date its save entry has */
} AnvilGameTimedModifier;

/* --- Since anvil-game 1.22.0: diplomacy ------------------------------------- */

/* The `kind` of country_relations: the game's lists of relations. A relation of
 * two countries is one object in both their lists, so a symmetric one (an
 * alliance, a royal marriage) shows up from either side with the same `first`
 * and `second`. Who did what comes from `first` and `second`, as the game's
 * save writes them, never from whose list it is; military access alone has a
 * list per side. */
#define ANVIL_GAME_RELATION_ALLIANCE 0u
#define ANVIL_GAME_RELATION_ROYAL_MARRIAGE 1u
#define ANVIL_GAME_RELATION_GUARANTEE 2u              /* first guarantees second */
#define ANVIL_GAME_RELATION_MILITARY_ACCESS 3u        /* the country is first: it has access to second's land */
#define ANVIL_GAME_RELATION_GIVING_MILITARY_ACCESS 4u /* the country is second: it gives first access */
#define ANVIL_GAME_RELATION_SUBSIDIES 5u              /* first pays second */
#define ANVIL_GAME_RELATION_DEPENDENCY 6u             /* first is the overlord, second the subject */
#define ANVIL_GAME_RELATION_WARNING 7u                /* first warns second */

/* Since anvil-game 1.26.0. The `key` of province_key and country_key: which of
 * the game's database objects to name, by its script key as the game's files
 * write it. */
#define ANVIL_GAME_KEY_RELIGION 0u       /* "orthodox"; a country's state religion */
#define ANVIL_GAME_KEY_CULTURE 1u        /* "russian"; a country's primary culture */
#define ANVIL_GAME_KEY_TRADE_GOODS 2u    /* "grain"; provinces only */
#define ANVIL_GAME_KEY_RELIGION_GROUP 3u /* "christian"; the religion's group */
#define ANVIL_GAME_KEY_CULTURE_GROUP 4u  /* "east_slavic"; the culture's group */
#define ANVIL_GAME_KEY_AREA 5u           /* "uppland_area"; provinces only */
#define ANVIL_GAME_KEY_REGION 6u         /* "scandinavia_region"; provinces only */
#define ANVIL_GAME_KEY_SUPERREGION 7u    /* "europe_superregion"; provinces only */
#define ANVIL_GAME_KEY_CONTINENT 8u      /* "europe"; provinces only */
#define ANVIL_GAME_KEY_TRADE_NODE 9u     /* "baltic_sea"; provinces only */

/* One relation. It comes in arrays and has no `size`, so it never grows within
 * version 1. */
typedef struct AnvilGameRelation {
    AnvilGameTag first;
    AnvilGameTag second;
    AnvilGameDate start; /* when it began; its `session` is the current one; all 0 when the game keeps none */
    AnvilGameDate end;   /* when it ends, as the game keeps it, even when past; all 0 when it has none, as most */
} AnvilGameRelation;

/* AnvilGameDiplomacyStatus.flags */
#define ANVIL_GAME_DIPLOMACY_TRUCE 0x1u /* the two have a truce; the game works out its end, so no date */

/* What one country keeps about another: the values its save writes under
 * `active_relations`, and its opinion from the game's cache. */
typedef struct AnvilGameDiplomacyStatus {
    uint32_t size;
    int32_t opinion;   /* from's opinion of to, whole points: the number of the diplomacy window, as the
                        * game's cache holds it (see diplomacy_status) */
    int32_t timed_sum; /* the sum of from's timed opinion modifiers toward to, whole points, kept by the game
                        * and not clamped: it is not the opinion (-399 where the opinion is -200) */
    uint32_t trust;    /* 0..100; 50 until something changes it */
    int32_t favors;    /* x 1000 */
    uint32_t flags;    /* ANVIL_GAME_DIPLOMACY_* */
} AnvilGameDiplomacyStatus;

/* --- Since anvil-game 1.23.0: the player's tags ----------------------------- */

/* AnvilGamePlayer.flags */
#define ANVIL_GAME_PLAYER_OBSERVER 0x1u /* `own` is the observer's pseudo-country: observe mode */

/* The two tags the game keeps for the local player and the one it acts on.
 * In a normal game `tag` and `own` are the player's country, also after the
 * console's `tag` or a formed nation, and `observed` is as the game stores it:
 * usually "", but it can hold a tag left over. In observe mode
 * `own` is the observer's pseudo-country, ANVIL_GAME_PLAYER_OBSERVER is set,
 * and `tag` is `observed`, the country watched, while there is one. */
typedef struct AnvilGamePlayer {
    uint32_t size;
    AnvilGameTag tag;      /* the country the game treats as the player's: what player() answers */
    AnvilGameTag own;      /* the player's own tag, as the game stores it ("" for none) */
    AnvilGameTag observed; /* the observed country, as the game stores it ("" for none) */
    uint32_t flags;        /* ANVIL_GAME_PLAYER_* */
} AnvilGamePlayer;

#define ANVIL_GAME_WORLD_SERVICE "anvil-game.world"
#define ANVIL_GAME_WORLD_SERVICE_VERSION 1
/* Version 2 (anvil-game 1.29.0) is the same table, and its calls answer in one
 * more place: inside anvil-script's callbacks ("Inside the game's update",
 * below). A plugin that reads the world there asks for version 2, which an
 * older anvil-game answers with NULL. One that reads after a frame keeps
 * asking for version 1 and so still finds the world on an older Anvil. */
#define ANVIL_GAME_WORLD_SERVICE_VERSION_2 2

/* The world of the running session, read straight from the game. NULL from
 * get_service with an older anvil-game, or on a game build whose symbols for
 * it are declared absent.
 *
 * Thread. Call only on the game's main thread, after an outer frame: from a
 * handler of an anvil-game event or from run_on_main_thread work. Anywhere
 * else, and outside a session, a call answers ANVIL_ERROR_WRONG_PHASE and reads
 * nothing: the game is in the middle of a day on any other thread and in any
 * frame drawn inside its update. A save loaded during a frame (by a plugin's
 * handler or work calling the game's loader) closes the world for the rest of
 * that frame: the next frame reports the new session.
 *
 * Inside the game's update (version 2, anvil-game 1.29.0). The calls also
 * answer on the main thread inside the callbacks anvil-script makes from the
 * game's update: a Day end, an effect's execute and an effect's describe
 * (anvil_script.h). The game runs those where it reads and writes the world
 * itself, on the main thread and with no parallel pass of the day in flight
 * (docs/adr/0017-world-window.md). What a call reads there is the world of
 * that moment: at a Day end the finished day, in execute and describe a
 * command or a day that is still running. A save that loads keeps the world
 * closed there too.
 *   - Five calls describe one client's screen and stay with the frame: there
 *     selected_units, province_view, selected_province, province_at and
 *     unit_at answer ANVIL_ERROR_WRONG_PHASE, as anvil-game.camera and
 *     anvil-game.commands do.
 *   - In multiplayer every client runs those callbacks and must end with the
 *     same state. What a plugin writes there must not depend on what differs
 *     between clients: player, player_tags and pending_events(NULL) answer
 *     for the local player.
 *
 * Results. ANVIL_ERROR_NOT_FOUND for an unknown province ID or tag,
 * ANVIL_ERROR_INVALID_ARGUMENT for a bad argument or a tag that is not three
 * characters, ANVIL_ERROR_INTERNAL when the game's memory is not what it should
 * be, which costs that answer only.
 *
 * Buffers are the caller's. A list or a name is filled as far as it fits and
 * *count or *length gets the whole size, so a call with capacity 0 asks for it.
 *
 * Cost. A province read takes about 100 ns, and nothing is kept between calls.
 * A pass over the whole map takes about 0.6 ms: fine once a month, not for a
 * plugin that does it every day of a 35 ms game day without a reason.
 *
 * What it shows. Everything: provinces under terra incognita and any country,
 * also in multiplayer, where that is more than the player sees. Anvil cannot
 * hide what a native plugin can read for itself, so it does not try. A plugin
 * that shows such values in multiplayer does not enter Anvil's catalog.
 * Modifiers are the same: a rival's modifiers in multiplayer are more than the
 * player sees, and a read changes nothing, so it cannot cause a desync.
 *
 * Within version 1 fields are only appended to the structs and functions to
 * the end of the service; check with ANVIL_GAME_WORLD_HAS. */
typedef struct AnvilGameWorldService {
    uint32_t size; /* sizeof(AnvilGameWorldService) as known by anvil-game */

    /* The country the game treats as the player's, the observed one in
     * observe mode. */
    AnvilResult (*player)(AnvilGameTag *out);
    /* Valid province IDs are 1 .. limit - 1; 0 where a call is not allowed. */
    int32_t (*province_limit)(void);
    AnvilResult (*province)(int32_t id, AnvilGameProvince *out);
    /* The name the game displays, which follows the owner's culture, in UTF-8
     * with a NUL, cut at a whole character. */
    AnvilResult (*province_name)(int32_t id, char *utf8, uint32_t capacity, uint32_t *length);
    AnvilResult (*province_cores)(int32_t id, AnvilGameTag *out, uint32_t capacity, uint32_t *count);
    /* `tag` ignores case. */
    AnvilResult (*country)(const char *tag, AnvilGameCountry *out);
    /* The IDs of the provinces it owns, in the game's order. */
    AnvilResult (*country_provinces)(const char *tag, int32_t *ids, uint32_t capacity, uint32_t *count);
    /* The ids of the running wars. ANVIL_ERROR_NOT_DECLARED for all four war
     * calls when a port declared the war symbols absent. */
    AnvilResult (*war_ids)(uint64_t *ids, uint32_t capacity, uint32_t *count);
    /* ANVIL_ERROR_NOT_FOUND for an id that is not a running war. */
    AnvilResult (*war)(uint64_t id, AnvilGameWar *out);
    AnvilResult (*war_name)(uint64_t id, char *utf8, uint32_t capacity, uint32_t *length);
    /* The countries on one side now, ANVIL_GAME_WAR_ATTACKERS or _DEFENDERS. */
    AnvilResult (*war_side)(uint64_t id, uint32_t side, AnvilGameTag *out, uint32_t capacity, uint32_t *count);
    /* Since anvil-game 1.15.0, for the three calls below. The id of a modifier
     * from its script key, as written in the game's files ("land_morale",
     * "local_tax_modifier"), case included. An id holds as long as the game
     * runs, so ask once: this call walks every definition.
     * ANVIL_ERROR_NOT_FOUND for an unknown key; ANVIL_ERROR_NOT_DECLARED for
     * all three when a port declared the modifier symbols absent. */
    AnvilResult (*modifier_id)(const char *key, int32_t *id);
    /* The value of a modifier as the game uses it, x 1000: the sum of
     * everything that adds to it, after the game's own adjustment for a DLC
     * that is off, which mostly makes it 0. A yes or no modifier is 1000 or 0.
     * ANVIL_ERROR_NOT_FOUND for an unknown tag or id. */
    AnvilResult (*country_modifier)(const char *tag, int32_t id, int32_t *value);
    /* The same for a province: only what the province has itself, not its
     * owner's values. */
    AnvilResult (*province_modifier)(int32_t province, int32_t id, int32_t *value);
    /* Since anvil-game 1.15.0, for the five calls below. The ids of a
     * country's armies and navies, in the game's order. A unit is read by its
     * country and its id: ANVIL_ERROR_NOT_FOUND when the country has no unit
     * with that id (it was disbanded, merged or destroyed). All five answer
     * ANVIL_ERROR_NOT_DECLARED when a port declared the unit symbols absent.
     * A read walks the country's list up to the unit: a few hundred ns at
     * most for a large one. */
    AnvilResult (*country_units)(const char *tag, uint64_t *ids, uint32_t capacity, uint32_t *count);
    AnvilResult (*unit)(const char *tag, uint64_t id, AnvilGameUnit *out);
    /* The name the game shows ("1st Army"), in UTF-8 with a NUL. */
    AnvilResult (*unit_name)(const char *tag, uint64_t id, char *utf8, uint32_t capacity, uint32_t *length);
    /* Its leader's name; ANVIL_ERROR_NOT_FOUND also for a unit without one. */
    AnvilResult (*unit_leader_name)(const char *tag, uint64_t id, char *utf8, uint32_t capacity, uint32_t *length);
    /* The armies and navies the player has selected, in the game's order;
     * provinces and other things on the map are left out. Units of other
     * countries can be in it: the game lets a player select them to look. */
    AnvilResult (*selected_units)(AnvilGameUnitRef *out, uint32_t capacity, uint32_t *count);
    /* Since anvil-game 1.20.0, for the three calls below. A country's ruler,
     * heir or consort, by `kind` (ANVIL_GAME_MONARCH_*). A country without one
     * holds the game's placeholder of that kind, one object per process that
     * every such country shares and the game never resets: the service answers
     * ANVIL_ERROR_NOT_FOUND for it, as for an unknown tag, and never its data.
     * ANVIL_ERROR_INVALID_ARGUMENT for another kind; ANVIL_ERROR_NOT_DECLARED
     * for these three and monarch_flags when a port declared the monarch
     * symbols absent. Their values are as the game stores them: the skills and
     * the name are the person's own, also under a regency council. */
    AnvilResult (*monarch)(const char *tag, uint32_t kind, AnvilGameMonarch *out);
    /* The name the game keeps for them, in UTF-8 with a NUL; empty in an
     * interregnum, where the game shows a fixed text instead. */
    AnvilResult (*monarch_name)(const char *tag, uint32_t kind, char *utf8, uint32_t capacity, uint32_t *length);
    /* The dynasty's name, as the game shows it: under a regency council (not a
     * consort's regency) the heir's dynasty, when the country has an heir. */
    AnvilResult (*monarch_dynasty)(const char *tag, uint32_t kind, char *utf8, uint32_t capacity, uint32_t *length);
    /* Since anvil-game 1.20.0, for the six calls below. A flag's id from its
     * name, as the game's files and effects write it, case included. Names are
     * the game's for every scope, and an id holds as long as the game runs, so
     * ask once: this call walks every name. ANVIL_ERROR_NOT_FOUND for a name
     * no effect or save has set yet in this run of the game; ask again later.
     * ANVIL_ERROR_NOT_DECLARED for all six when a port declared the flag
     * symbols absent. */
    AnvilResult (*flag_id)(const char *name, int32_t *id);
    AnvilResult (*flag_name)(int32_t id, char *utf8, uint32_t capacity, uint32_t *length);
    /* The flags set now, in the game's order, with the date each was set. */
    AnvilResult (*country_flags)(const char *tag, AnvilGameFlag *out, uint32_t capacity, uint32_t *count);
    /* What has_province_flag sees: the province's flags and its permanent ones. */
    AnvilResult (*province_flags)(int32_t province, AnvilGameFlag *out, uint32_t capacity, uint32_t *count);
    /* A ruler's, heir's or consort's flags (has_ruler_flag, has_heir_flag,
     * has_consort_flag); ANVIL_ERROR_NOT_FOUND as for monarch(). */
    AnvilResult (*monarch_flags)(const char *tag, uint32_t kind, AnvilGameFlag *out, uint32_t capacity,
                                 uint32_t *count);
    AnvilResult (*global_flags)(AnvilGameFlag *out, uint32_t capacity, uint32_t *count);
    /* Since anvil-game 1.20.0, for the four calls below. A country's or a
     * province's variable by its name, case included, x 1000.
     * ANVIL_ERROR_NOT_FOUND when it has no such variable (the game's triggers
     * take that as 0) or for an unknown tag or province; ANVIL_ERROR_NOT_DECLARED
     * for all four when a port declared the variable symbols absent. Since
     * anvil-game 1.29.0 a lookup finds the name in the bucket of its hash, as
     * the game's getter does, whatever the scope's count; a name that is not
     * there (none such, or Windows-1252 asked for in UTF-8) walks the scope's
     * variables one name at a time. A name the game holds byte for byte wins
     * over one that only converts to it. */
    AnvilResult (*country_variable)(const char *tag, const char *name, int32_t *value);
    AnvilResult (*province_variable)(int32_t province, const char *name, int32_t *value);
    /* The names of all its variables, in the game's order, each in UTF-8 and
     * followed by a NUL, one after the other. Filled with whole names as far as
     * they fit; *length gets the size of them all, their NULs included. */
    AnvilResult (*country_variable_names)(const char *tag, char *names, uint32_t capacity, uint32_t *length);
    AnvilResult (*province_variable_names)(int32_t province, char *names, uint32_t capacity, uint32_t *length);
    /* Since anvil-game 1.21.0, for the four calls below. The ids of the events
     * waiting for `tag`'s choice, in the game's order; NULL for the player's
     * own country (ANVIL_ERROR_NOT_FOUND in observe mode). The same event can
     * wait twice, so key on the id, never on the event's key. Any country's
     * events can be read, also another human's in multiplayer, which is more
     * than the player sees. ANVIL_ERROR_NOT_DECLARED for all four when a port
     * declared the pending event symbols absent. */
    AnvilResult (*pending_events)(const char *tag, int32_t *ids, uint32_t capacity, uint32_t *count);
    /* ANVIL_ERROR_NOT_FOUND for an id that is not waiting (or not yet counted). */
    AnvilResult (*pending_event)(int32_t pending_id, AnvilGamePendingEvent *out);
    /* The event's key as the game's files name it ("flavor_tur.203", or "732"
     * for an event with a number), in UTF-8 with a NUL. */
    AnvilResult (*pending_event_key)(int32_t pending_id, char *utf8, uint32_t capacity, uint32_t *length);
    /* Its title's localisation key, not the translated text: the window's
     * texts and whether an option's button is enabled stay the window's. */
    AnvilResult (*pending_event_title)(int32_t pending_id, char *utf8, uint32_t capacity, uint32_t *length);
    /* Since anvil-game 1.21.0. A country's yearly series of the game's graphs,
     * by `kind` (ANVIL_GAME_STATISTIC_*), oldest first: one point per year end
     * since the history began (the save's history included), written by the
     * game's yearly update on 1 January only, so it changes at anvil-game.year.
     * The game keeps 0 for the years before the country had a value, which its
     * save leaves out. A tag that no longer exists keeps its series. For this
     * year's value read the country itself. A read walks every country's
     * series: about 15 us with 1380 countries. ANVIL_ERROR_NOT_FOUND for a tag
     * without a series (none has one before its first year end);
     * ANVIL_ERROR_INVALID_ARGUMENT for another kind; ANVIL_ERROR_NOT_DECLARED
     * when a port declared the statistics symbols absent. */
    AnvilResult (*country_statistics)(const char *tag, uint32_t kind, AnvilGameStatisticPoint *out, uint32_t capacity,
                                      uint32_t *count);
    /* Since anvil-game 1.21.0, for the four calls below. A country's or a
     * province's timed modifiers, in the game's order (the order of its save),
     * and their keys in the same order: each key as the game's files write it,
     * in UTF-8 and followed by a NUL, one after the other, filled with whole keys
     * as far as they fit; *length gets the size of them all, their NULs included.
     * Ask both in one handler or work: the list changes only between frames.
     * ANVIL_ERROR_NOT_DECLARED for all four when a port declared the timed
     * modifier symbols absent. A read walks the list: a few hundred ns. */
    AnvilResult (*country_timed_modifiers)(const char *tag, AnvilGameTimedModifier *out, uint32_t capacity,
                                           uint32_t *count);
    AnvilResult (*country_timed_modifier_keys)(const char *tag, char *keys, uint32_t capacity, uint32_t *length);
    AnvilResult (*province_timed_modifiers)(int32_t province, AnvilGameTimedModifier *out, uint32_t capacity,
                                            uint32_t *count);
    AnvilResult (*province_timed_modifier_keys)(int32_t province, char *keys, uint32_t capacity, uint32_t *length);
    /* Since anvil-game 1.21.0. The province the game's province view shows while
     * that window is open: *province gets its ID. ANVIL_ERROR_NOT_FOUND while no
     * province view is open (also before the first one in a session);
     * ANVIL_ERROR_NOT_DECLARED when a port declared the view symbols absent. It
     * reads the window's own state, so it follows every way the view opens: a
     * click on the map, the outliner, a link or a plugin. */
    AnvilResult (*province_view)(int32_t *province);
    /* Since anvil-game 1.22.0, for the six calls below: diplomacy.
     * ANVIL_ERROR_NOT_DECLARED for all six when a port declared the diplomacy
     * symbols absent. Like the rest of the service they show every country's
     * relations, also in multiplayer, where trust, favors and the opinions of
     * others are more than the player sees.
     *
     * A country's relations of one `kind` (ANVIL_GAME_RELATION_*), in the
     * game's order. ANVIL_ERROR_INVALID_ARGUMENT for another kind. */
    AnvilResult (*country_relations)(const char *tag, uint32_t kind, AnvilGameRelation *out, uint32_t capacity,
                                     uint32_t *count);
    /* The subject type of `subject` under `overlord`, its key as the game's
     * files write it ("vassal", "march", "crown_colony"), in UTF-8 with a NUL.
     * ANVIL_ERROR_NOT_FOUND when `subject` is not `overlord`'s subject. */
    AnvilResult (*subject_type)(const char *overlord, const char *subject, char *utf8, uint32_t capacity,
                                uint32_t *length);
    /* What `from` keeps about `to`. The opinion is the game's cache, not one
     * worked out now: the game refreshes a human's row at least monthly and an
     * AI's at least yearly, and its tooltip works the number out again, so the
     * window can show another number for a moment after a change. The service
     * calls no game code for it. ANVIL_ERROR_NOT_FOUND for a `from` or `to`
     * that owns no province now (the game keeps stale rows for those), and when
     * the cache has no entry for `to` yet (a country released since, before the
     * next refresh); ANVIL_ERROR_INVALID_ARGUMENT for the same country twice. */
    AnvilResult (*diplomacy_status)(const char *from, const char *to, AnvilGameDiplomacyStatus *out);
    /* The countries `tag` has chosen as rivals, in the game's order. */
    AnvilResult (*country_rivals)(const char *tag, AnvilGameTag *out, uint32_t capacity, uint32_t *count);
    /* ANVIL_ERROR_NOT_FOUND also for a country without an overlord. */
    AnvilResult (*country_overlord)(const char *tag, AnvilGameTag *out);
    /* Its direct subjects, in the game's order; their subjects are their own. */
    AnvilResult (*country_subjects)(const char *tag, AnvilGameTag *out, uint32_t capacity, uint32_t *count);
    /* Since anvil-game 1.23.0. What player() answers and the two tags it is
     * chosen from, by the same rule, read at once. It reads the same symbols
     * as player(), so it is there wherever the service is. Set out->size;
     * ANVIL_ERROR_INVALID_ARGUMENT for NULL or a size below `size`'s own. */
    AnvilResult (*player_tags)(AnvilGamePlayer *out);
    /* Since anvil-game 1.24.0, for the three calls below: the map. Each
     * answers ANVIL_ERROR_NOT_DECLARED when a port declared its symbols absent.
     *
     * The province last selected on the map (a click, the outliner, a link):
     * the session's selection object keeps it until another one is selected,
     * also after its province view closed. *province 0 while none has been
     * selected in this session. In the game's map mode 0x25 a selection
     * stores another value there instead (from the code, most likely none,
     * so *province 0); not checked in the game. */
    AnvilResult (*selected_province)(int32_t *province);
    /* The province under the point (x, y) of the game window's client area, in
     * pixels, as the game's hover finds it: the graphical map's own province
     * pick (symbol province_from_point), where the pick ray through the
     * point meets the terrain, so it follows the camera. Sea and wasteland
     * provinces count; *province 0 off the map. It calls that function and
     * changes nothing; a call costs about as much as one hover. */
    AnvilResult (*province_at)(int32_t x, int32_t y, int32_t *province);
    /* The army or navy the map picks at the same point, as the game's cursor
     * does (the graphical map's selectable pick, symbol selectable_at_point,
     * with an empty selection): its id,
     * owner and kind. ANVIL_ERROR_NOT_FOUND when the map picks no unit there
     * (a province, or nothing). Any country's unit, as the game shows it. */
    AnvilResult (*unit_at)(int32_t x, int32_t y, AnvilGameUnitRef *out);
    /* Since anvil-game 1.25.0, for the three calls below: regions. Each
     * answers ANVIL_ERROR_NOT_DECLARED when a port declared its symbols absent.
     * A region is the index the game lists it by in the map's regions, from 0;
     * it stays the same for the whole game (the map is loaded once).
     *
     * The regions the fleet `fleet` may explore, as the game's naval
     * exploration dialog offers them: `explore` ANVIL_GAME_EXPLORE_COAST for
     * the dialog's coast list, ANVIL_GAME_EXPLORE_SEA for its sea list. It
     * calls the naval exploration mission's own region list (symbol
     * exploration_regions) for the fleet and its owner, frees what that allocates, and changes
     * nothing; the game works out both lists in each call. Each region once,
     * in the game's order (not sorted). From the game's code, the lists follow
     * the country (its range, from its provinces) and the fleet's flagships
     * (a range bonus), not the fleet's place. The lists do not say whether
     * the fleet may explore now: in the game, the dialog's Explore button
     * refused fleets these lists answered for (one at sea, one without an
     * explorer). Any country's fleet, as the game would offer it to that
     * country.
     * ANVIL_ERROR_INVALID_ARGUMENT for a NULL `fleet`, another `explore` or an
     * army; ANVIL_ERROR_NOT_FOUND for no such unit. */
    AnvilResult (*exploration_regions)(const AnvilGameUnitRef *fleet, int32_t explore, int32_t *regions,
                                       uint32_t capacity, uint32_t *count);
    /* The region's name as the game shows it (the region's name getter, its
     * translation in the game's language), and its script key
     * (`baltic_sea_region`); ANVIL_ERROR_NOT_FOUND for an index past the map's
     * regions. */
    AnvilResult (*region_name)(int32_t region, char *utf8, uint32_t capacity, uint32_t *length);
    AnvilResult (*region_key)(int32_t region, char *utf8, uint32_t capacity, uint32_t *length);
    /* Since anvil-game 1.25.0. The keys of the province triggered modifiers a
     * province has been given (add_province_triggered_modifier), in the
     * game's order, in the format of province_timed_modifier_keys. With the
     * timed modifiers' keys they are all the keys has_province_modifier looks
     * for. A key is listed whether or not the modifier's trigger holds now,
     * as has_province_modifier answers. A key that also names a static
     * modifier (vanilla's religious_center) has_province_modifier looks for
     * only among the timed ones. ANVIL_ERROR_NOT_DECLARED when a port
     * declared this symbol or the timed modifier symbols absent. */
    AnvilResult (*province_triggered_modifier_keys)(int32_t province, char *keys, uint32_t capacity,
                                                    uint32_t *length);
    /* Since anvil-game 1.26.0. The script key of a province's religion,
     * culture, trade goods, the group of its religion or culture, or its
     * area, region, superregion, continent or trade node (`key`, ANVIL_GAME_KEY_*), as
     * the game's files write it ("orthodox", "russian", "grain", "christian",
     * "uppland_area"), in UTF-8 with a NUL, as province_name gives its text.
     * ANVIL_ERROR_NOT_FOUND when the province has none (the sea, wasteland). ANVIL_ERROR_INVALID_ARGUMENT for another
     * key. ANVIL_ERROR_NOT_DECLARED when a port declared these symbols
     * absent. */
    AnvilResult (*province_key)(int32_t province, uint32_t key, char *utf8, uint32_t capacity, uint32_t *length);
    /* Since anvil-game 1.26.0. The same for a country: its state religion
     * (ANVIL_GAME_KEY_RELIGION) or primary culture (ANVIL_GAME_KEY_CULTURE)
     * and their groups. ANVIL_ERROR_NOT_DECLARED for the two groups alone
     * when a port declared only their symbols absent. ANVIL_ERROR_NOT_FOUND when it has none (a country that does not exist
     * now may have none). ANVIL_ERROR_INVALID_ARGUMENT for another key,
     * ANVIL_GAME_KEY_TRADE_GOODS and the four places included. */
    AnvilResult (*country_key)(const char *tag, uint32_t key, char *utf8, uint32_t capacity, uint32_t *length);
    /* Since anvil-game 1.29.0; ask with ANVIL_GAME_WORLD_SUPPORTS. Nonzero when
     * this anvil-game, on this game build, has `capability`
     * (ANVIL_GAME_WORLD_CAN_*); 0 for a number it does not know. The answer
     * does not change while the process runs; callable from any thread, also
     * outside a session. */
    int (*supports)(uint32_t capability);
    /* Since anvil-game 1.29.0. The game's countries, in the order of its own
     * list, as the game walks them in its updates: the tags it loaded with the
     * game, those that own no province now included (rebels, pirates, nations
     * a player may release or form, and the spare tags of colonial, custom and
     * other nations made in play), and never the observer's pseudo-country
     * or the list's first entry, a placeholder with no tag.
     * `which` ANVIL_GAME_COUNTRIES_ALL for all of them,
     * ANVIL_GAME_COUNTRIES_ON_MAP for those that own a province now. A read
     * walks the list once. ANVIL_ERROR_INVALID_ARGUMENT for another `which`;
     * ANVIL_ERROR_NOT_DECLARED when a port declared its symbol absent. */
    AnvilResult (*countries)(uint32_t which, AnvilGameTag *out, uint32_t capacity, uint32_t *count);
    /* Since anvil-game 1.29.0, for the three calls below: names and localised
     * text as the game shows them, in UTF-8 with a NUL, cut at a whole
     * character, as province_name gives its text. Each calls a lookup of the
     * game's that changes nothing (docs/design.md §13.1). The text follows
     * the language the game runs in, which can differ between the machines
     * of a multiplayer game. ANVIL_ERROR_NOT_DECLARED when a port declared
     * their symbols absent.
     *
     * A country's name ("Russia"), as its windows and the map show it: a
     * custom name a player gave it, the name of its revolutionary form, or
     * its tag's name. `tag` ignores case. */
    AnvilResult (*country_name)(const char *tag, char *utf8, uint32_t capacity, uint32_t *length);
    /* Its adjective ("Russian"), the same way. */
    AnvilResult (*country_adjective)(const char *tag, char *utf8, uint32_t capacity, uint32_t *length);
    /* The game's text for a localisation key ("prestige", "RUS_ADJ", a
     * mod's own key; case counts, as in the game's files), as its
     * localisation files give it: the game's colour codes are left out, and
     * its $...$ placeholders and other formatting stay as they are.
     * The game finds a key by its 32-bit hash, so a key it does not have can,
     * rarely, answer another key's text, as it would in the game.
     * ANVIL_ERROR_NOT_FOUND for a key the game does not have;
     * ANVIL_ERROR_INVALID_ARGUMENT for NULL, "" or a key over 1024 bytes. */
    AnvilResult (*localised)(const char *key, char *utf8, uint32_t capacity, uint32_t *length);
} AnvilGameWorldService;

/* Nonzero when `service` provides `field`. */
#define ANVIL_GAME_WORLD_HAS(service, field) \
    ((service)->size >= offsetof(AnvilGameWorldService, field) + sizeof((service)->field))

/* The capabilities of anvil-game.world (ADR 0024; see ANVIL_GAME_CAN_EVENT_*):
 * the flags of AnvilGameProvince that came after province(). With one, the
 * flag says yes or no; without it, it reads 0 whatever the province is. */
#define ANVIL_GAME_WORLD_CAN_PROVINCE_HRE 1u     /* ANVIL_GAME_PROVINCE_HRE (1.26.0) */
#define ANVIL_GAME_WORLD_CAN_PROVINCE_CITY 2u    /* ANVIL_GAME_PROVINCE_CITY (1.26.0) */
#define ANVIL_GAME_WORLD_CAN_PROVINCE_COASTAL 3u /* ANVIL_GAME_PROVINCE_COASTAL (1.26.0) */
#define ANVIL_GAME_WORLD_CAN_PROVINCE_STATE 4u   /* ANVIL_GAME_PROVINCE_STATE (1.27.0) */

/* Nonzero when `service` has `supports` and it answers yes for `capability`.
 * An anvil-game without `supports` (1.28.0 and older) is older than the rule:
 * it has HRE, CITY and COASTAL when ANVIL_GAME_WORLD_HAS(service, province_key)
 * (1.26.0), and STATE only in an answer whose `values` is nonzero (1.27.0),
 * which its table does not tell. The SDKs' typed wrappers answer that way for
 * such a provider, and no for STATE; this macro answers 0. */
#define ANVIL_GAME_WORLD_SUPPORTS(service, capability)                             \
    (ANVIL_GAME_WORLD_HAS(service, supports) && (service)->supports != NULL &&     \
     (service)->supports(capability) != 0)

/* --- Since anvil-game 1.17.0: game commands ---------------------------------
 *
 * A game command is an object the session queues, the host of a multiplayer
 * game sends out and every machine runs at the same place in the queue. The
 * service posts the commands a player's click on the unit panel would post,
 * built by the game's own constructors and handed to the session as the
 * buttons do, so a plugin needs no game address for them (Anvil's ADR 0004,
 * stage 3; anvil#256).
 *
 * Who. Only a plugin with affects_gameplay = true, and only while Anvil has not
 * suspended it (ironman or multiplayer without the player's opt-in). `post`
 * takes the caller's own `self`: ANVIL_ERROR_UNSUPPORTED for a plugin with
 * affects_gameplay = false or a pointer that is no plugin's, and
 * ANVIL_ERROR_SUSPENDED for a suspended one; nothing then reaches the game.
 * This keeps honest plugins from mistakes; native code can pass any `self`.
 *
 * What. Only the player's own units, given as AnvilGameUnitRef from
 * anvil-game.world, and only through the game's commands: no pointer leaves the
 * service, and nothing is written outside a command. Each unit is looked up in
 * its country's list. ANVIL_ERROR_NOT_FOUND for a unit that is gone or belongs
 * to another country (also every unit in observe mode); ANVIL_ERROR_INVALID_ARGUMENT
 * for a unit of the wrong kind, one given twice, or a bad combination. Either
 * way nothing of the call is posted.
 *
 * Intents, not toggles. The game's drill command toggles, so two in flight
 * would undo each other. DRILL with ANVIL_GAME_COMMAND_START posts only for the
 * armies that do not drill now, and without it only for those that do; the
 * others count as `skipped`.
 *
 * Thread and moment. Call only on the game's main thread, after an outer frame,
 * in a session: from a handler of an anvil-game event, from run_on_main_thread
 * work, or from an anvil-overlay.input handler, and not after a save was loaded
 * during the same frame. Anywhere else, and while this
 * machine takes part in a hot-join (the game would drop the command on every
 * machine), ANVIL_ERROR_WRONG_PHASE and nothing is posted; try again later. The
 * service draws nothing from the game's random numbers.
 *
 * Bounded. At most ANVIL_GAME_COMMAND_MAX_UNITS units per call and
 * ANVIL_GAME_COMMAND_MAX_PER_FRAME commands per frame for all callers together:
 * above that ANVIL_ERROR_LIMIT, and nothing of that call is posted.
 *
 * Results. `posted` is not "happened": a posted command runs at the session's
 * next turn of the queue on every machine, also while the game is paused, and
 * the game checks it again then. In multiplayer a command is only on its way to
 * the host. `refused` counts the commands the session did not take at its own
 * check (a session without a server, or an observer's game, which allows
 * posting only inside its input handling). The service frees a refused
 * command. A plugin that needs the outcome reads
 * anvil-game.world a few frames later.
 *
 * Game builds. A build whose symbols for a command type are declared absent
 * answers ANVIL_ERROR_NOT_DECLARED for that type, and `supports` says no for
 * it; the others keep working. NULL from get_service with an older anvil-game,
 * or when the post function's own symbols are absent.
 *
 * Versions and types. Version 2 (also anvil-game 1.17.0) adds
 * ANVIL_GAME_COMMAND_EVENT_OPTION and the two fields it reads, version 3
 * (anvil-game 1.22.0) SPEED, EXPLORE, MOVE, SIEGE_AREA and SUPPRESS_AREA with
 * `speed`, `explore` and `province`. anvil-game registers the same table as
 * versions 1 and 2 too, so a plugin built against an older version keeps
 * working. Version 3 is the last one a type brings: since anvil-game 1.29.0 a
 * caller asks for a type with `supports` (ANVIL_GAME_COMMANDS_SUPPORTS), which
 * also answers for this game build, and a new type raises no version (ADR
 * 0024).
 *
 * Choosing an event option. The type does what the option's button does: it
 * finds the event window of the local player's pending event by its id and
 * calls the event window's own option choice (symbol option_selected), which
 * posts the command and
 * closes the window. A command posted beside the window would leave it open,
 * and a click in it would run the option's effects a second time, so there is
 * no other path. Before the call the service checks the conditions the game's
 * post function checks (a session with a server; a dummy session, or one that
 * allows posting): when they fail it answers `refused` and leaves the window
 * alone, since the game would close the window and drop the command.
 *   - Only an option whose button is in the window and enabled now: that
 *     covers the option's trigger and the half second (real time, also while
 *     paused) the game keeps the buttons disabled after the window opens. The
 *     service does not wait: ANVIL_ERROR_WRONG_PHASE, try a frame later.
 *   - `count` is 0 and `units` NULL; `size` covers `option_index`.
 *   - Results: `posted` 1 when the option choice was called; `skipped` 1 when the
 *     window is there but already chosen (the same frame); ANVIL_ERROR_NOT_FOUND
 *     without a window for the id (chosen already, an AI's or another
 *     country's event, or the game's event windows turned off);
 *     ANVIL_ERROR_INVALID_ARGUMENT for an option without a button, or units;
 *     ANVIL_ERROR_WRONG_PHASE for a disabled button, a hot-join, or outside the
 *     main thread between frames; `refused` 1 when the post's conditions fail.
 *   - Known limit: a pending event without a window (the console's `msg`, an
 *     observer's save, a player whose country was annexed) has no choice
 *     through the service, and the game's own auto-choice does not run either.
 *
 * Game speed (version 3, anvil-game 1.22.0). ANVIL_GAME_COMMAND_SPEED does what
 * the speed bar's + and - buttons do, as many times as it takes to reach
 * `speed` (1 the slowest, 5 the fastest, as the bar shows it): it posts one
 * game command per step, and the speed changes when the session runs them, on
 * every machine. The game's buttons do nothing while the in-game menu is
 * shown, or for a player without admin rights (a client in multiplayer, where
 * the host sets the speed); the service then answers `refused` 1 and posts
 * nothing.
 *   - `count` is 0, `units` NULL, `flags` 0; `size` covers `speed`.
 *   - Results: `posted` the steps posted; `skipped` 1 when the game is at
 *     `speed` already; ANVIL_ERROR_INVALID_ARGUMENT for a speed outside 1..5.
 *   - Pausing is not a speed: the game's pause stays the player's.
 *
 * Exploration (version 3, anvil-game 1.22.0). ANVIL_GAME_COMMAND_EXPLORE posts
 * the command the unit panel's land-explore button and the naval exploration
 * dialog post, one per unit, as an intent by `explore`:
 *   - ANVIL_GAME_EXPLORE_LAND: armies start exploring the land around them, as
 *     the button does; armies exploring already count as `skipped`.
 *   - ANVIL_GAME_EXPLORE_CIRCUMNAVIGATE: fleets start a circumnavigation;
 *     fleets on one already count as `skipped`.
 *   - ANVIL_GAME_EXPLORE_STOP: armies and fleets that explore (land, sea or a
 *     circumnavigation) stop; the others count as `skipped`. Since anvil-game
 *     1.29.0 it posts the game's stop-mission command, as a panel's Cancel
 *     does, asked first with its own check: a fleet the game does not let
 *     abort its exploration where it is counts as `refused`. Before 1.29.0
 *     it posted the explore command with no mission, which the game drops
 *     when it runs it: `posted`, and the unit went on exploring.
 *   - ANVIL_GAME_EXPLORE_SEA and ANVIL_GAME_EXPLORE_COAST (anvil-game 1.29.0;
 *     ask with ANVIL_GAME_COMMANDS_SUPPORTS for ANVIL_GAME_COMMANDS_CAN_EXPLORE_SEA
 *     and _COAST): fleets explore the sea zones or the coast of `region`, as
 *     the naval exploration dialog's entry does. `region` is an index from
 *     anvil-game.world's exploration_regions() for that fleet and that
 *     intent; the service reads the list for each fleet first and answers
 *     ANVIL_ERROR_NOT_FOUND, posting nothing, when `region` is not in one of
 *     them, since the game's command does not check it. `size` covers
 *     `region`. These are not intents on a state: every fleet given gets the
 *     command, also one exploring already (the new region replaces the old
 *     one), and `skipped` stays 0. In EU4 1.37.5 the game then lets only a
 *     fleet in port with an explorer and at least three light or heavy ships
 *     explore (transports do not count); `posted` counts the others too.
 *   The game checks the command when it runs it, as for the button: a unit
 *   the game does not let explore stays as it was, so read anvil-game.world a
 *   few frames later. `flags` 0; ANVIL_ERROR_INVALID_ARGUMENT for another
 *   `explore`, a navy with LAND, or an army with CIRCUMNAVIGATE, SEA or COAST.
 *
 * Movement (version 3, anvil-game 1.22.0). ANVIL_GAME_COMMAND_MOVE does what a
 * right-click on the map does for a plain move: one command per unit to
 * `province`, which replaces its path, or, with ANVIL_GAME_COMMAND_QUEUE, adds
 * to it as Shift does. As the click does, the service first asks the command
 * whether the move is legal now (a path the unit may take); one that is not is
 * freed and counted as `refused`. An attack, a siege or a transport that a
 * right-click would choose for some provinces is not part of this type.
 * ANVIL_ERROR_NOT_FOUND for a province the map does not have (anvil-game.world's
 * province_limit or above).
 *
 * Siege and rebel suppression by area (version 3, anvil-game 1.22.0).
 * ANVIL_GAME_COMMAND_SIEGE_AREA and ANVIL_GAME_COMMAND_SUPPRESS_AREA do what a
 * click on a map area does in the siege and rebel-suppression map modes, for
 * each army given: the map area of `province` is added to the army's
 * autonomous siege (or rebel hunt), or taken out of it when it is in it
 * already, a toggle as the click is. The game checks the area for the army
 * first, as for the click, and posts the command with the army's new areas itself; an army the game
 * says no for counts as `refused`, the others as `posted`. Armies only;
 * `flags` 0; ANVIL_ERROR_NOT_FOUND for a province without a map area.
 *
 * Within a version types and fields are only appended; check `size`. */

/* AnvilGameCommand.type */
#define ANVIL_GAME_COMMAND_DRILL 1u /* armies: start or stop drilling, an intent (ANVIL_GAME_COMMAND_START) */
#define ANVIL_GAME_COMMAND_MERGE 2u /* two or more armies, or navies, in one province: into the first */
#define ANVIL_GAME_COMMAND_SPLIT 3u /* one army or navy: in half, rounded up, as the button does */
#define ANVIL_GAME_COMMAND_EVENT_OPTION 4u /* version 2: the local player's pending event, choose an option */
#define ANVIL_GAME_COMMAND_SPEED 5u /* version 3: the game speed, 1 .. 5, as the speed bar's buttons set it */
#define ANVIL_GAME_COMMAND_EXPLORE 6u /* version 3: armies or fleets start or stop exploring (`explore`) */
#define ANVIL_GAME_COMMAND_MOVE 7u /* version 3: armies or fleets move to `province`, as a right-click */
#define ANVIL_GAME_COMMAND_SIEGE_AREA 8u    /* version 3: armies besiege `province`'s map area, or stop it */
#define ANVIL_GAME_COMMAND_SUPPRESS_AREA 9u /* version 3: armies hunt rebels in `province`'s map area, or stop it */

/* AnvilGameCommand.flags */
#define ANVIL_GAME_COMMAND_START 0x1u /* DRILL: start; without it, stop */
#define ANVIL_GAME_COMMAND_QUEUE 0x2u /* MOVE: add to the path, as Shift; without it, replace it */

/* AnvilGameCommand.explore (version 3) */
#define ANVIL_GAME_EXPLORE_STOP 0
#define ANVIL_GAME_EXPLORE_LAND 1           /* armies */
#define ANVIL_GAME_EXPLORE_SEA 2            /* fleets, `region`; posted since 1.29.0 (CAN_EXPLORE_SEA) */
#define ANVIL_GAME_EXPLORE_COAST 3          /* fleets, `region`; posted since 1.29.0 (CAN_EXPLORE_COAST) */
#define ANVIL_GAME_EXPLORE_CIRCUMNAVIGATE 4 /* fleets */

#define ANVIL_GAME_COMMAND_MAX_UNITS 64u
#define ANVIL_GAME_COMMAND_MAX_PER_FRAME 256u

typedef struct AnvilGameCommand {
    uint32_t size;                 /* sizeof(AnvilGameCommand) as the caller knows it */
    uint32_t type;                 /* ANVIL_GAME_COMMAND_* */
    uint32_t flags;                /* ANVIL_GAME_COMMAND_START or _QUEUE, as the type takes; other bits:
                                    * ANVIL_ERROR_INVALID_ARGUMENT */
    uint32_t count;                /* units, 1 .. ANVIL_GAME_COMMAND_MAX_UNITS */
    const AnvilGameUnitRef *units; /* from anvil-game.world */
    /* Version 2, read only for EVENT_OPTION. */
    int32_t pending_event_id;      /* the pending event's id, as its event window holds it */
    int32_t option_index;          /* the option in the event file's order, from 0 */
    /* Version 3, read only for SPEED, EXPLORE, MOVE, SIEGE_AREA and SUPPRESS_AREA. */
    int32_t speed;                 /* the speed to reach, 1 (slowest) .. 5 (fastest) */
    int32_t explore;               /* EXPLORE: ANVIL_GAME_EXPLORE_* */
    int32_t province;              /* MOVE: the province to go to; SIEGE_AREA, SUPPRESS_AREA: one in the area */
    /* Since anvil-game 1.29.0, read only for EXPLORE with SEA or COAST. */
    int32_t region;                /* a region index from anvil-game.world's exploration_regions() */
} AnvilGameCommand;

typedef struct AnvilGameCommandResult {
    uint32_t size;    /* set by the caller: only that much is written, and it comes back as what was */
    uint32_t posted;  /* commands the session took (in multiplayer: sent to the host) */
    uint32_t skipped; /* units already in the asked state: nothing posted for them */
    uint32_t refused; /* commands the session's own check refused at posting */
} AnvilGameCommandResult;

#define ANVIL_GAME_COMMANDS_SERVICE "anvil-game.commands"
#define ANVIL_GAME_COMMANDS_SERVICE_VERSION 3

typedef struct AnvilGameCommandsService {
    uint32_t size; /* sizeof(AnvilGameCommandsService) as known by anvil-game */

    /* Posts the commands a player's click would post for `command`, through
     * the session. ANVIL_OK when the call was done, whatever the counts in
     * *out say (`out` may be NULL); any other result posted nothing, but
     * ANVIL_ERROR_OUT_OF_MEMORY, after which *out tells what was posted. */
    AnvilResult (*post)(AnvilPlugin *self, const AnvilGameCommand *command, AnvilGameCommandResult *out);

    /* Since anvil-game 1.29.0; ask with ANVIL_GAME_COMMANDS_SUPPORTS. Nonzero
     * when this anvil-game, on this game build, posts `capability`
     * (ANVIL_GAME_COMMANDS_CAN_*); 0 for a type whose symbols the build lacks
     * and for a number it does not know. The answer does not change while the
     * process runs; callable from any thread, also outside a session. */
    int (*supports)(uint32_t capability);
} AnvilGameCommandsService;

/* Nonzero when `service` provides `field`. */
#define ANVIL_GAME_COMMANDS_HAS(service, field) \
    ((service)->size >= offsetof(AnvilGameCommandsService, field) + sizeof((service)->field))

/* The capabilities of anvil-game.commands (ADR 0024; see
 * ANVIL_GAME_CAN_EVENT_*): the command types, each under its type's number,
 * so supports(command.type) asks for a type. A flag or an `explore` value that
 * comes later than its type gets a number from 0x100 up. START and QUEUE came
 * with DRILL and MOVE and need none. */
#define ANVIL_GAME_COMMANDS_CAN_DRILL 1u
#define ANVIL_GAME_COMMANDS_CAN_MERGE 2u
#define ANVIL_GAME_COMMANDS_CAN_SPLIT 3u
#define ANVIL_GAME_COMMANDS_CAN_EVENT_OPTION 4u
#define ANVIL_GAME_COMMANDS_CAN_SPEED 5u
#define ANVIL_GAME_COMMANDS_CAN_EXPLORE 6u
#define ANVIL_GAME_COMMANDS_CAN_MOVE 7u
#define ANVIL_GAME_COMMANDS_CAN_SIEGE_AREA 8u
#define ANVIL_GAME_COMMANDS_CAN_SUPPRESS_AREA 9u
/* EXPLORE with ANVIL_GAME_EXPLORE_SEA or _COAST and `region` (1.29.0); no on a
 * build without anvil-game.world's exploration_regions() symbols. */
#define ANVIL_GAME_COMMANDS_CAN_EXPLORE_SEA 0x100u
#define ANVIL_GAME_COMMANDS_CAN_EXPLORE_COAST 0x101u

/* Nonzero when `service` has `supports` and it answers yes for `capability`.
 * An anvil-game without `supports` (1.28.0 and older) is older than the rule:
 * it has the types of the version the caller found (DRILL, MERGE and SPLIT
 * under version 1, EVENT_OPTION too under version 2, all nine under version 3),
 * never EXPLORE with SEA or COAST,
 * and answers ANVIL_ERROR_NOT_DECLARED at the post for a type whose symbols
 * the build lacks. The SDKs' typed wrappers answer that way for such a
 * provider; this macro answers 0. */
#define ANVIL_GAME_COMMANDS_SUPPORTS(service, capability)                          \
    (ANVIL_GAME_COMMANDS_HAS(service, supports) && (service)->supports != NULL &&  \
     (service)->supports(capability) != 0)

/* --- Since anvil-game 1.25.0: the map camera --------------------------------
 *
 * The game's map camera: client state, not game state. Only this
 * client's view moves, as with the player's own keys and mouse; nothing goes
 * to the game state or to the other players in multiplayer.
 *
 * Map units: y is the height above the map's plane, x and z lie on it.
 * `position` is where the camera is, `look_at` the point it looks at; the
 * game moves both towards their targets over the next frames after a pan, so
 * a pan shows in them a frame or more later.
 * LOCKED: the game holds the camera still (its lock byte, set while a menu is
 * open or the graphics cannot draw); the arrow keys and the mouse then do not
 * move it, and pan() refuses. */
#define ANVIL_GAME_CAMERA_LOCKED 0x1u

typedef struct AnvilGameCameraView {
    uint32_t size; /* set to sizeof(AnvilGameCameraView) before the call; it comes back as what was written */
    float position[3];
    float look_at[3];
    uint32_t flags; /* ANVIL_GAME_CAMERA_* */
} AnvilGameCameraView;

#define ANVIL_GAME_CAMERA_SERVICE "anvil-game.camera"
#define ANVIL_GAME_CAMERA_SERVICE_VERSION 1

/* NULL from get_service with an older anvil-game, or on a game build whose
 * symbols for version 1 are declared absent.
 *
 * Thread. Call only on the game's main thread, after an outer frame (from a
 * handler of an anvil-game event or from run_on_main_thread work), while a
 * session runs, as anvil-game.world's reads do: elsewhere, in the main menu
 * and during a load a call answers ANVIL_ERROR_WRONG_PHASE and does nothing.
 *
 * Results. ANVIL_ERROR_INVALID_ARGUMENT for a bad argument,
 * ANVIL_ERROR_INTERNAL when the game's memory is not what it should be, which
 * costs that answer only.
 *
 * Within version 1 fields are only appended to the struct and functions to the
 * end of the service; check with ANVIL_GAME_CAMERA_HAS. */
typedef struct AnvilGameCameraService {
    uint32_t size; /* sizeof(AnvilGameCameraService) as known by anvil-game */

    /* The map camera now. The caller sets out->size; a smaller struct gets the
     * fields its size covers. ANVIL_ERROR_INVALID_ARGUMENT for NULL or a size
     * below position's end. */
    AnvilResult (*view)(AnvilGameCameraView *out);
    /* Pans the map camera for one frame as the arrow keys do: `right` and `up`
     * from -1 to 1, so (1, 0) is the right arrow held for this frame and
     * (0.5, 0) half that; a longer vector is shortened to length 1. The speed is
     * the arrows' own: the player's scroll speed setting, the camera's height
     * and this frame's time (capped as the game caps it). So a plugin calls it
     * once a frame for as long as its input lasts, for one while
     * anvil-overlay.input's held() says its key is down. The game's own keys
     * and mouse still pan too, and a second call in the same frame pans twice.
     * ANVIL_ERROR_INVALID_ARGUMENT for a value that is not finite;
     * ANVIL_ERROR_WRONG_PHASE also while the camera is LOCKED. (0, 0) is
     * ANVIL_OK and does nothing. */
    AnvilResult (*pan)(float right, float up);
} AnvilGameCameraService;

/* Nonzero when `service` provides `field`. */
#define ANVIL_GAME_CAMERA_HAS(service, field) \
    ((service)->size >= offsetof(AnvilGameCameraService, field) + sizeof((service)->field))

/* --- Since anvil-game 1.29.0: the game's primitives -------------------------
 *
 * The game's own building blocks, which a plugin with hooks of its own needs
 * to hand the game memory and text it frees itself: its allocator, its
 * std::string, its console and the root of its state with the live date.
 * anvil-game declares their addresses for every supported build and checks
 * their bytes, so a plugin takes them from here instead of declaring them
 * again in its own symbols.toml.
 *
 * Two kinds of member. alloc, free, string_assign and string_free are the
 * game's functions themselves, not wrappers: call them wherever the game
 * would, on any thread and inside a hook of your own, or hand them on. A fault
 * inside one is the caller's, as in any call into the game. root, date_now
 * and console are anvil-game's: they check what they read and answer
 * AnvilResult.
 *
 * In multiplayer and ironman (Anvil's ADR 0017). The allocator and the
 * strings are this process's memory and change nothing of the campaign. root
 * and date_now only read; what a plugin reads through the root at offsets of
 * its own is its own read, outside the rules anvil-game.world keeps. console
 * and console_as are one player's input outside the game's update; see there.
 * console_as checks its caller as anvil-game.commands does. */

/* The game's std::string (MSVC x64): the text in `buffer` while `capacity` is
 * below 16, else at `pointer`; `length` bytes, then a NUL. An empty string is
 * all zero with capacity 15. Pass one only to the game or to string_assign and
 * string_free. */
typedef struct AnvilGameString {
    union {
        char buffer[16];
        char *pointer;
    } text;
    uint64_t length;
    uint64_t capacity;
} AnvilGameString;

#define ANVIL_GAME_PRIMITIVES_SERVICE "anvil-game.primitives"
#define ANVIL_GAME_PRIMITIVES_SERVICE_VERSION 1

/* At most this many tokens in one console line. */
#define ANVIL_GAME_CONSOLE_MAX_TOKENS 64u

/* NULL from get_service with an older anvil-game, or on a game build whose
 * symbols for it are declared absent.
 *
 * Within version 1 functions are only appended to the end of the service;
 * check with ANVIL_GAME_PRIMITIVES_HAS. */
typedef struct AnvilGamePrimitivesService {
    uint32_t size; /* sizeof(AnvilGamePrimitivesService) as known by anvil-game */

    /* The game's operator new: `size` bytes from the game's heap, for memory
     * the game frees itself (a command it deletes after it ran, a node of one
     * of its lists). It never answers NULL: out of memory it throws the
     * std::bad_alloc of the game's runtime, as for the game's own allocations. */
    void *(*alloc)(uint64_t size);
    /* The game's operator delete: frees what alloc or the game gave. NULL does
     * nothing. */
    void (*free)(void *memory);
    /* The game's std::string assign: `text` becomes a copy of `count` bytes at
     * `chars` (which may lie inside `text`), with the game's allocator, and the
     * call returns `text`. `text` must be a valid string: one the game made, or
     * an empty one (all zero, capacity 15). */
    AnvilGameString *(*string_assign)(AnvilGameString *text, const char *chars, uint64_t count);
    /* The game's std::string clear: frees the text a long string holds and
     * leaves `text` an empty string (length 0, capacity 15), which may be
     * assigned again. */
    void (*string_free)(AnvilGameString *text);

    /* The game's root object, which holds its state (the date, the session,
     * the countries' and provinces' databases): *out set and ANVIL_OK, or
     * ANVIL_ERROR_WRONG_PHASE before the game made it. The object stays for
     * the whole process; a load replaces what it holds. Callable from any
     * thread. ANVIL_ERROR_INVALID_ARGUMENT for a NULL `out`. */
    AnvilResult (*root)(uintptr_t *out);
    /* The date in the root now, not as of the last frame as anvil-game.game's
     * date() answers it: inside the game's update (a hook of the plugin's own,
     * a Day end) it is the day the update works on. `hours` gets the game's
     * own number, hours since 1 January of year -5000 in 365-day years, which
     * grows by 24 a day; `out` the same date as AnvilGameDate, with the
     * session date() reports. Either may be NULL. At the main menu the root
     * holds the game's start, 11 November 1444, with session 0.
     * ANVIL_ERROR_WRONG_PHASE before the game has made its root and while a
     * save is read into it. Callable from any thread; another thread may see
     * the day before. */
    AnvilResult (*date_now)(AnvilGameDate *out, int32_t *hours);
    /* Runs one console command, as the player's console runs a line: the
     * command's name and its arguments as `count` tokens (1 to
     * ANVIL_GAME_CONSOLE_MAX_TOKENS), each a NUL-terminated string. The game's
     * answer goes to `utf8` in UTF-8, cut at a whole character to `capacity`
     * bytes with its NUL (capacity 0: nothing is written); *length gets its
     * whole size and *success the game's verdict (nonzero: the command did
     * what it was asked; an unknown command and a refused one are 0). `utf8`,
     * `length` and `success` may be NULL.
     *
     * The game's own gates stay: where the game refuses the player a command
     * (most of them in multiplayer and ironman, and those it keeps for
     * development), it refuses this call the same way, with *success 0 and
     * its answer, because it is the same dispatcher. A command that the
     * game lets through and that changes the campaign (add_treasury in single
     * player) changes it on this machine only, at once and outside the game's
     * update, as the player's console does: a gameplay plugin changes the
     * world through anvil-script's scripted effects instead (ADR 0018).
     *
     * Thread and moment. Only on the game's main thread, after an outer frame
     * (from a handler of an anvil-game event or from run_on_main_thread work),
     * in a session or in the menus; anywhere else ANVIL_ERROR_WRONG_PHASE, and
     * also before the game made its console. ANVIL_ERROR_INVALID_ARGUMENT for
     * no tokens, too many, a NULL or empty token (or one over 4096 bytes);
     * ANVIL_ERROR_INTERNAL when the game's answer is not a string (anvil-game
     * logs it). A fault inside the command goes on to the crash handler, as
     * from the player's console: the command may have changed the game and
     * allocated, so anvil-game does not swallow it.
     *
     * Prefer console_as, below: this one checks no caller, and the log cannot
     * name the plugin that ran a command. It stays for plugins built against
     * it. */
    AnvilResult (*console)(const char *const *tokens, uint32_t count, char *utf8, uint32_t capacity,
                           uint32_t *length, int32_t *success);

    /* console for the plugin `self` (its own handle, or its module's): the
     * same line, answer, thread and moment, with the checks of
     * anvil-game.commands' post. Only a plugin with affects_gameplay = true,
     * and only while Anvil has not suspended it (ironman or multiplayer
     * without the player's opt-in): ANVIL_ERROR_UNSUPPORTED for a plugin with
     * affects_gameplay = false or a pointer that is no plugin's, and
     * ANVIL_ERROR_SUSPENDED for a suspended one, checked first; nothing then
     * reaches the game. anvil.log names the plugin and the command before the
     * line runs: an info line for the first line of each command a plugin
     * runs (for the first 256 such pairs of the process), a debug line for
     * every other. Check for it with
     * ANVIL_GAME_PRIMITIVES_HAS(service, console_as). */
    AnvilResult (*console_as)(AnvilPlugin *self, const char *const *tokens, uint32_t count, char *utf8,
                              uint32_t capacity, uint32_t *length, int32_t *success);
} AnvilGamePrimitivesService;

/* Nonzero when `service` provides `field`. */
#define ANVIL_GAME_PRIMITIVES_HAS(service, field) \
    ((service)->size >= offsetof(AnvilGamePrimitivesService, field) + sizeof((service)->field))

#ifdef __cplusplus
}
#endif

#endif /* ANVIL_GAME_H */
