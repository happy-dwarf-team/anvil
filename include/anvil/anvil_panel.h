/*
 * anvil-overlay.panel: a window of a plugin in Anvil's overlay, for a plugin
 * with no game addresses (Anvil's ADR 0004). The plugin hands over rows of
 * text and buttons, and the overlay draws them; it never gets an ImGui context.
 * Depend on the overlay in plugin.toml ([[dependencies]] id = "anvil-overlay",
 * optional = true, for a plugin that also works without a window) and look the
 * service up with get_service. It is NULL with an older overlay.
 *
 * What it does not do. It changes nothing in the game and sends nothing to it,
 * so a panel needs no affects_gameplay = true. It needs no mod and no address,
 * and it keeps the game's checksum. The overlay runs on Direct3D 9: on the
 * OpenGL renderer the calls work and nothing is drawn.
 *
 * Text is UTF-8. Anvil translates none of it: ask language() and choose your
 * own words. Latin, Greek and Cyrillic draw from Segoe UI, Chinese, Japanese
 * and Korean from the fonts Windows ships; a Windows without those shows `?`
 * for them, and so does any other script Segoe UI lacks, such as Thai or
 * Devanagari. A row wraps at about 40 characters' width. "##" in a title or a
 * button shows as "# #", since ImGui reads it as an id.
 *
 * Threads. Every call may come from any thread, and rows are copied. A panel
 * lives until the process ends. Clicks run on the game's main thread after an
 * outer frame, as run_on_main_thread work of anvil-game, so a click handler may
 * read anvil-game.world. Without anvil-game no click is delivered.
 *
 * Events (since anvil-overlay 1.29.0, docs/adr/0019-panel-events-and-rows.md).
 * on_event() hears when the panel is shown or hidden, a refresh while it is
 * shown (set_refresh), and a heading folded or a checkbox ticked. Events run
 * like clicks: on the game's main thread after an outer frame, in one queue
 * with the clicks, so a handler may read anvil-game.world and call every
 * function of this service. Return soon: the game's next frame waits. A
 * plugin whose window only needs fresh rows while the player looks needs no
 * thread of its own: fill the rows at SHOWN and at each REFRESH.
 *
 * Plain C11, like anvil_game.h. Within version 1 functions are only appended
 * to the end of the service, and rows grow behind row_size: pass
 * sizeof(AnvilPanelRow) as this header has it. An older overlay reads only the
 * fields it knows; this one reads the ones row_size covers and takes the rest
 * as 0.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ANVIL_PANEL_H
#define ANVIL_PANEL_H

#include <anvil/anvil_plugin.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ANVIL_OVERLAY_ID "anvil-overlay"
#define ANVIL_PANEL_SERVICE "anvil-overlay.panel"
#define ANVIL_PANEL_SERVICE_VERSION 1

typedef struct AnvilPanel AnvilPanel;

typedef enum AnvilPanelRowKind {
    ANVIL_PANEL_TEXT = 1,     /* `label`, and `value` beside it when not NULL */
    ANVIL_PANEL_BUTTON = 2,   /* a button with `label`; a click gives back `id` */
    ANVIL_PANEL_SEPARATOR = 3, /* a line */
    /* Since anvil-overlay 1.26.0 (ANVIL_PANEL_CAN_SWATCH): a square of `color`
     * before `label`, and `value` beside it when not NULL. An older overlay refuses the kind with
     * ANVIL_ERROR_INVALID_ARGUMENT. Needs row_size >= sizeof(AnvilPanelRow). */
    ANVIL_PANEL_SWATCH = 4,
    /* Since anvil-overlay 1.29.0 (ANVIL_PANEL_CAN_HEADING, _CHECKBOX and
     * _COLUMNS); ANVIL_PANEL_HAS(service, set_refresh) says it too.
     * An older overlay refuses these kinds with ANVIL_ERROR_INVALID_ARGUMENT,
     * and so does this one in rows shorter than ANVIL_PANEL_ROW_SIZE_2.
     *
     * A heading that folds: `label`, and `value` beside it when not NULL (a
     * count, say). Open while `state` is nonzero. A click flips the arrow at
     * once and sends ANVIL_PANEL_EVENT_CHANGED with `id` and the new state;
     * the rows under it are the plugin's: send them while it is open, leave
     * them out while it is closed. */
    ANVIL_PANEL_HEADING = 5,
    /* A checkbox with `label`, ticked while `state` is nonzero. A click
     * ticks it at once and sends ANVIL_PANEL_EVENT_CHANGED with `id` and the
     * new state; the next set_rows says what stays. */
    ANVIL_PANEL_CHECKBOX = 6,
    /* Cells in columns: `label` is the first cell, `cells` the others (at
     * most ANVIL_PANEL_MAX_CELLS in all). Consecutive column rows are one
     * table whose columns line up; a row with `state` nonzero is a header. */
    ANVIL_PANEL_COLUMNS = 7
} AnvilPanelRowKind;

#define ANVIL_PANEL_MAX_INDENT 8 /* `indent` at most */
#define ANVIL_PANEL_MAX_CELLS 8  /* a column row's cells, `label` included */

typedef struct AnvilPanelRow {
    uint32_t kind; /* AnvilPanelRowKind */
    uint32_t reserved;
    const char *label; /* UTF-8; NULL for a separator */
    const char *value; /* UTF-8; NULL for none */
    uint64_t id;       /* given back on a click */
    /* Since anvil-overlay 1.26.0, read for ANVIL_PANEL_SWATCH only. */
    uint32_t color;    /* 0x00RRGGBB */
    uint32_t reserved2;
    /* Since anvil-overlay 1.29.0; an older overlay ignores them. */
    uint32_t indent;   /* steps of indentation before the row, 0 to ANVIL_PANEL_MAX_INDENT; any kind
                        * (ANVIL_PANEL_CAN_INDENT) */
    uint32_t state;    /* nonzero: a HEADING open, a CHECKBOX ticked, a COLUMNS header row */
    const char *const *cells; /* COLUMNS: cell_count texts (UTF-8) after `label` */
    uint32_t cell_count;      /* COLUMNS: 0 to ANVIL_PANEL_MAX_CELLS - 1 */
    uint32_t reserved3;
} AnvilPanelRow;

/* The row_size that carries the 1.29.0 fields and kinds. */
#define ANVIL_PANEL_ROW_SIZE_2 (offsetof(AnvilPanelRow, reserved3) + sizeof(uint32_t))

/* A click on a button; see "Threads" above. */
typedef void (*AnvilPanelClick)(void *context, uint64_t id);

/* Since anvil-overlay 1.29.0: what on_event() hears; see "Events" above. */
typedef enum AnvilPanelEventKind {
    /* The panel is now shown (show(1), or the player's switch in the
     * overlay's status line): fill the rows. SHOWN and HIDDEN report a
     * state: they alternate, SHOWN first, and a change that was undone
     * before it was delivered is not delivered. */
    ANVIL_PANEL_EVENT_SHOWN = 1,
    /* The panel is now hidden (its close button, the switch, or show(0)). */
    ANVIL_PANEL_EVENT_HIDDEN = 2,
    /* Shown and drawn for one more interval of set_refresh(). Only after a
     * frame that drew the panel (not over a loading screen, not while the
     * overlay is hidden or draws nothing); the first one interval after
     * SHOWN. At most one is queued: a busy main thread gets fewer. */
    ANVIL_PANEL_EVENT_REFRESH = 3,
    /* The player folded or opened a heading or ticked a checkbox: `id` and
     * the new `state`. One per click. */
    ANVIL_PANEL_EVENT_CHANGED = 4
} AnvilPanelEventKind;

typedef struct AnvilPanelEvent {
    uint32_t size;      /* sizeof(AnvilPanelEvent) as known by the overlay */
    uint32_t kind;      /* AnvilPanelEventKind; ignore a kind you do not know */
    AnvilPanel *panel;
    uint64_t id;        /* CHANGED: the row's id */
    uint32_t state;     /* CHANGED: the row's new state, 0 or 1 */
    uint32_t reserved;
} AnvilPanelEvent;

/* An event of a panel; valid during the call only. See "Events" above. */
typedef void (*AnvilPanelEventHandler)(void *context, const AnvilPanelEvent *event);

typedef struct AnvilPanelService {
    uint32_t size; /* sizeof(AnvilPanelService) as known by the overlay */

    /* A hidden panel with a title, which also names it in the overlay's status
     * tab, where the player can show and hide it. At most 64 panels in a
     * process: ANVIL_ERROR_OUT_OF_MEMORY after that. */
    AnvilResult (*create)(const char *title, AnvilPanel **out);
    /* Replaces the rows; at most 1024, each text at most 4096 bytes, else
     * ANVIL_ERROR_INVALID_ARGUMENT. Pass row_size = sizeof(AnvilPanelRow). */
    AnvilResult (*set_rows)(AnvilPanel *panel, const AnvilPanelRow *rows, uint32_t count, uint32_t row_size);
    /* The handler of the panel's buttons, replacing the last one. */
    AnvilResult (*on_click)(AnvilPanel *panel, AnvilPanelClick click, void *context);
    /* Shows or hides it. The player may close it at any time: ask shown(). */
    AnvilResult (*show)(AnvilPanel *panel, int shown);
    int (*shown)(const AnvilPanel *panel);
    /* The player's language: "en", "fr", "de", "es", "zh-Hans", "zh-Hant",
     * "ja", "ko", or since 1.16 "pl". Valid until the process ends. */
    const char *(*language)(void);

    /* Since anvil-overlay 1.29.0; check ANVIL_PANEL_HAS(service, set_refresh),
     * which covers these, the 1.29.0 row kinds and the row fields. */

    /* The handler of the panel's events, replacing the last one; NULL stops
     * them. Set on a shown panel, it hears SHOWN. ANVIL_ERROR_UNSUPPORTED
     * without anvil-game, which delivers them (as it delivers clicks). */
    AnvilResult (*on_event)(AnvilPanel *panel, AnvilPanelEventHandler handler, void *context);
    /* ANVIL_PANEL_EVENT_REFRESH every `interval_ms` while the panel is shown
     * and drawn: 0 (the default) for none, else 100 to 3600000, else
     * ANVIL_ERROR_INVALID_ARGUMENT. */
    AnvilResult (*set_refresh)(AnvilPanel *panel, uint32_t interval_ms);
    /* Nonzero when this overlay has `capability` (ANVIL_PANEL_CAN_*); 0 for a
     * number it does not know. The answer does not change while the process
     * runs; any thread may ask. */
    int (*supports)(uint32_t capability);
} AnvilPanelService;

/* Nonzero when `service` provides `field`. */
#define ANVIL_PANEL_HAS(service, field) \
    ((service)->size >= offsetof(AnvilPanelService, field) + sizeof((service)->field))

/* The capabilities of anvil-overlay.panel (docs/adr/0024-how-a-service-grows.md):
 * the values that came after the function they are passed to. Numbers are
 * appended and never reused; 0 is none. */
#define ANVIL_PANEL_CAN_SWATCH 1u   /* ANVIL_PANEL_SWATCH (1.26.0) */
#define ANVIL_PANEL_CAN_HEADING 2u  /* ANVIL_PANEL_HEADING (1.29.0) */
#define ANVIL_PANEL_CAN_CHECKBOX 3u /* ANVIL_PANEL_CHECKBOX (1.29.0) */
#define ANVIL_PANEL_CAN_COLUMNS 4u  /* ANVIL_PANEL_COLUMNS (1.29.0) */
#define ANVIL_PANEL_CAN_INDENT 5u   /* AnvilPanelRow.indent (1.29.0) */

/* Nonzero when `service` has `supports` and it answers yes for `capability`.
 * An overlay without `supports` (1.28.0 and older) is older than the rule: it
 * has none of these but SWATCH from 1.26.0 on, which its table does not tell
 * (an older one refuses the rows with ANVIL_ERROR_INVALID_ARGUMENT). This
 * macro and the SDKs' wrappers answer 0 for such an overlay. */
#define ANVIL_PANEL_SUPPORTS(service, capability)                                  \
    (ANVIL_PANEL_HAS(service, supports) && (service)->supports != NULL &&          \
     (service)->supports(capability) != 0)

#ifdef __cplusplus
}
#endif

#endif /* ANVIL_PANEL_H */
