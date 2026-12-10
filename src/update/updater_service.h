/*
 * anvil-update.updater: the in-game updater of Anvil (ADR 0026 point 12,
 * docs/spec/versioned-install-v1.md), registered by the standard plugin
 * anvil-update and used by anvil-overlay, which owns the `updates` setting
 * (spec §9), words every notice and asks the player. Internal to Anvil's own
 * standard plugins, which ship together in one version folder: not part of the
 * plugin SDK, and no other plugin should rely on it.
 *
 * The plugin has no settings and no UI. It reads the pin (catalog/anvil.json),
 * downloads and stages a newer release beside the running one, and says where
 * it stands. Nothing goes to the network until check() is called with a mode
 * other than OFF, and a benchmark start (ANVIL_BENCHMARK set) never checks or
 * stages (ADR 0026 point 18). The switch takes effect at the next start; the
 * running game keeps its version.
 *
 * Threads. Every function may be called from any thread and returns at once:
 * the network and the files are touched on the plugin's own worker thread.
 * Whenever the status changes, the plugin publishes ANVIL_UPDATE_EVENT_CHANGED
 * (payload NULL) on the thread that changed it, often the worker: a
 * subscriber only notes that it should read status() again (marks its frame
 * dirty) and returns.
 *
 * Plain C, a struct of functions whose first field is `size`; within version 1
 * functions and status fields are only appended. Text is UTF-8.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ANVIL_UPDATER_SERVICE_H
#define ANVIL_UPDATER_SERVICE_H

#include <anvil/anvil_plugin.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ANVIL_UPDATE_ID "anvil-update"
#define ANVIL_UPDATE_SERVICE "anvil-update.updater"
#define ANVIL_UPDATE_SERVICE_VERSION 1
/* The status changed; payload NULL. */
#define ANVIL_UPDATE_EVENT_CHANGED "anvil-update.changed"

/* The `updates` setting's modes that send anything (spec §9); `ask` is the
 * overlay's to resolve before it calls check(). AUTO (ADR 0026 step U5) stages
 * a newer version without update_now() when its pin is signed by a key this
 * build knows (auto_available); otherwise it checks as NOTIFY does. */
typedef enum AnvilUpdateMode {
    ANVIL_UPDATE_MODE_OFF = 0,
    ANVIL_UPDATE_MODE_NOTIFY = 1,
    ANVIL_UPDATE_MODE_AUTO = 2
} AnvilUpdateMode;

typedef enum AnvilUpdatePhase {
    ANVIL_UPDATE_IDLE = 0,       /* nothing asked yet in this start */
    ANVIL_UPDATE_OFF = 1,        /* check() with OFF, or a benchmark start: nothing was sent */
    ANVIL_UPDATE_CHECKING = 2,   /* reading the pin */
    ANVIL_UPDATE_NEWER = 3,      /* `latest` is newer than the installed version and may be staged */
    ANVIL_UPDATE_UP_TO_DATE = 4, /* the pin is not newer (or pins nothing, `latest` ""), or it is declined */
    ANVIL_UPDATE_RUNNING = 5,    /* update_now(): downloading and staging; `step`, `done`, `total` */
    ANVIL_UPDATE_STAGED = 6,     /* `staged` is switched to and starts at the next start */
    ANVIL_UPDATE_FAILED = 7      /* the last check or update failed: `error`, `message` */
} AnvilUpdatePhase;

/* anvil::update::Step (src/update/outcome.hpp), while RUNNING. */
typedef enum AnvilUpdateStep {
    ANVIL_UPDATE_STEP_DOWNLOAD = 0, /* `done` of `total` bytes */
    ANVIL_UPDATE_STEP_VERIFY = 1,
    ANVIL_UPDATE_STEP_UNPACK = 2, /* bytes */
    ANVIL_UPDATE_STEP_VERIFY_MANIFEST = 3,
    ANVIL_UPDATE_STEP_STAGE = 4,
    ANVIL_UPDATE_STEP_LOADER = 5,
    ANVIL_UPDATE_STEP_SWITCH = 6
} AnvilUpdateStep;

/* anvil::update::Error (src/update/outcome.hpp). */
typedef enum AnvilUpdateError {
    ANVIL_UPDATE_ERROR_NONE = 0,
    ANVIL_UPDATE_ERROR_OFFLINE = 1,
    ANVIL_UPDATE_ERROR_PIN_INVALID = 2,
    ANVIL_UPDATE_ERROR_PIN_UNSIGNED = 3,
    ANVIL_UPDATE_ERROR_DOWNLOAD_FAILED = 4,
    ANVIL_UPDATE_ERROR_HASH_MISMATCH = 5,
    ANVIL_UPDATE_ERROR_ZIP_REFUSED = 6,
    ANVIL_UPDATE_ERROR_MANIFEST_MISMATCH = 7,
    ANVIL_UPDATE_ERROR_WRITE_DENIED = 8, /* error 5: a game folder only an administrator may write */
    ANVIL_UPDATE_ERROR_DISK_FULL = 9,
    ANVIL_UPDATE_ERROR_LOADER_WAITING = 10, /* staged, not switched: its loader waits for the next try */
    ANVIL_UPDATE_ERROR_CANCELLED = 11,
    ANVIL_UPDATE_ERROR_FILE_ERROR = 12
} AnvilUpdateError;

#define ANVIL_UPDATE_VERSION_CHARS 64
#define ANVIL_UPDATE_MESSAGE_CHARS 512

typedef struct AnvilUpdateStatus {
    uint32_t size;  /* set by the caller: sizeof(AnvilUpdateStatus) as it knows it */
    uint32_t phase; /* AnvilUpdatePhase */
    uint64_t generation; /* moves at every change */
    uint32_t mode;       /* the AnvilUpdateMode of the last check() */
    uint32_t step;       /* AnvilUpdateStep while RUNNING */
    uint64_t done, total;
    uint32_t error;       /* AnvilUpdateError of the last failure (FAILED), else NONE */
    uint32_t win32;       /* Windows' error code behind it, 0 when none */
    int32_t http_status;  /* the server's answer other than 200, 0 when none */
    uint32_t by_player;   /* the last check() was the player's ("Check now") */
    uint32_t auto_available; /* this build knows a catalog signing key: `auto` can work (ADR 0026 point 13) */
    uint32_t pin_signed;     /* the pin came in a verified envelope */
    uint32_t pending;        /* current.toml: `installed` has not reached the main menu yet */
    int64_t sequence; /* the pin envelope's sequence, for catalog-seen.toml (the overlay records it); 0 unsigned */
    char running[ANVIL_UPDATE_VERSION_CHARS];          /* the Anvil of this process */
    char installed[ANVIL_UPDATE_VERSION_CHARS];        /* current.toml's `current`: what the next start loads */
    char previous[ANVIL_UPDATE_VERSION_CHARS];         /* current.toml's `previous` */
    char rolled_back_from[ANVIL_UPDATE_VERSION_CHARS]; /* current.toml: the version the loader rolled back from */
    char latest[ANVIL_UPDATE_VERSION_CHARS];           /* the pinned version of the last check, "" before one */
    char staged[ANVIL_UPDATE_VERSION_CHARS];           /* update-state.toml: switched to, effective at the next start */
    char loader_waiting[ANVIL_UPDATE_VERSION_CHARS];   /* update-state.toml: a version whose loader waits */
    char declined[ANVIL_UPDATE_VERSION_CHARS];         /* update-state.toml: a version not offered again unasked */
    char message[ANVIL_UPDATE_MESSAGE_CHARS];          /* the last failure in English, for anvil.log; "" */
    /* `pending`, and this process may not replace current.toml (a folder only an
     * administrator can write): the loader cannot count the starts, so Anvil does
     * not go back on its own if `installed` fails to start (anvil#865). */
    uint32_t rollback_off;
    /* The team withdrew `rolled_back_from` (ADR 0026 point 17): the loader left it
     * for that reason, and it is not to be tried again. */
    uint32_t rolled_back_withdrawn;
} AnvilUpdateStatus;

typedef void (*AnvilUpdateNoteLine)(const char *line, void *context);

/* A catalog plugin's update (ADR 0026 point 10), found by the same check as
 * Anvil's: catalog/plugins.json from main, read only when check() runs with a
 * mode other than OFF. Staged in anvil/plugins/.staged/<id>/, it comes in at
 * the next start; the running game keeps the plugin it loaded. */
typedef enum AnvilUpdatePluginState {
    ANVIL_UPDATE_PLUGIN_OFFERED = 0, /* installed at `installed`, the catalog pins `version` */
    ANVIL_UPDATE_PLUGIN_STAGING = 1, /* stage_plugin(): downloading (`done` of `total` bytes) and unpacking */
    ANVIL_UPDATE_PLUGIN_STAGED = 2,  /* waits in .staged: comes in at the next start */
    ANVIL_UPDATE_PLUGIN_FAILED = 3   /* the last stage_plugin() failed: `error`, `message` */
} AnvilUpdatePluginState;

#define ANVIL_UPDATE_ID_CHARS 72
#define ANVIL_UPDATE_NAME_CHARS 128

typedef struct AnvilUpdatePlugin {
    uint32_t size;  /* set by the caller: sizeof(AnvilUpdatePlugin) as it knows it */
    uint32_t state; /* AnvilUpdatePluginState */
    uint32_t affects_gameplay; /* the catalog says it changes the game (ADR 0011) */
    uint32_t error;            /* AnvilUpdateError of a FAILED stage, else NONE */
    uint32_t win32;
    int32_t http_status;
    uint64_t done, total;
    char id[ANVIL_UPDATE_ID_CHARS];
    char name[ANVIL_UPDATE_NAME_CHARS];       /* the catalog's name */
    char installed[ANVIL_UPDATE_VERSION_CHARS]; /* in anvil/plugins */
    char version[ANVIL_UPDATE_VERSION_CHARS];   /* the catalog's pin */
    char message[ANVIL_UPDATE_MESSAGE_CHARS];   /* a failure in English, for anvil.log */
} AnvilUpdatePlugin;

typedef struct AnvilUpdateService {
    uint32_t size; /* sizeof(AnvilUpdateService) as anvil-update knows it */

    /* Fills `out` up to out->size (set it first); the strings end in NUL. */
    void (*status)(AnvilUpdateStatus *out);
    /* Reads the pin on the worker thread: NEWER, UP_TO_DATE or FAILED. Once per
     * start, unless `by_player` (the player's "Check now", which also offers a
     * declined version, spec §8) or another mode than the last call's (a
     * setting changed: checked again as a check the player did not start); a
     * later call with neither does nothing and answers OK. OFF records the mode and sends nothing. While a check
     * runs, a call answers OK at once; another mode is recorded and counts when that check ends (OFF drops its
     * result and the phase is OFF, another mode checks again). Before anvil-game is
     * ready the check waits for anvil-game.ready. ANVIL_ERROR_WRONG_PHASE
     * while an update runs; ANVIL_ERROR_INVALID_ARGUMENT for another mode. */
    AnvilResult (*check)(uint32_t mode, uint32_t by_player);
    /* "Update now": downloads the pinned package, checks it and stages it
     * beside the running version (anvil::update::run), with progress in the
     * status, then STAGED or FAILED. Needs NEWER, or FAILED after a check that
     * found a newer version; else ANVIL_ERROR_WRONG_PHASE. */
    AnvilResult (*update_now)(void);
    /* Stops a check or an update that runs; staging finishes once its loader
     * step started (anvil::update::run). A stopped check goes back to IDLE, a
     * stopped update back to NEWER, a stopped plugin stage back to OFFERED,
     * without an error. ANVIL_ERROR_NOT_FOUND when none runs. */
    AnvilResult (*cancel)(void);
    /* The pin's "What's new" lines of the last check in `language` (a code of
     * spec §5: "en", "de", "zh-Hans", ...), in English when it has none:
     * `line` is called for each, on the calling thread. Returns their count. */
    uint32_t (*notes)(const char *language, AnvilUpdateNoteLine line, void *context);
    /* "Try <new> again" after the loader rolled back (ADR 0026 point 7), on
     * the worker thread, since it waits for the install folder's lock: current.toml
     * names `rolled_back_from` again as a pending version
     * (anvil::update::retry_rolled_back), then STAGED with that version in
     * `staged`, or FAILED with the reason in `message` (error FILE_ERROR).
     * ANVIL_ERROR_NOT_FOUND when current.toml names no version rolled back
     * from; ANVIL_ERROR_WRONG_PHASE while a check or an update runs. */
    AnvilResult (*retry_rolled_back)(void);
    /* The catalog plugins' updates of the last check, in the catalog's order:
     * fills up to `capacity` entries of `out` (each entry's `size` set first;
     * `out` may be NULL with capacity 0) and returns how many there are. Empty
     * before a check, after a check with OFF and when the catalog could not be
     * read (anvil.log says why). */
    uint32_t (*plugins)(AnvilUpdatePlugin *out, uint32_t capacity);
    /* "Update at the next start" for plugin `id` (ADR 0026 point 10): on the
     * worker thread, downloads its pinned zip, checks it and stages it
     * (anvil::update::stage_plugin_update), then STAGED or FAILED in plugins().
     * ANVIL_ERROR_NOT_FOUND for an id the last check did not offer;
     * ANVIL_ERROR_WRONG_PHASE while a check, an update or another stage runs. */
    AnvilResult (*stage_plugin)(const char *id);
} AnvilUpdateService;

#ifdef __cplusplus
}
#endif

#endif /* ANVIL_UPDATER_SERVICE_H */
