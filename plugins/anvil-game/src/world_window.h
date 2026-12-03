/*
 * world_window.h - between Anvil's own plugins, not part of the plugin API:
 * it is not installed with the SDK and may change with any Anvil release.
 *
 * anvil-game.world answers after an outer frame. anvil-script also calls
 * plugins at points inside the game's update where the game itself reads and
 * writes the world on the main thread, with no parallel pass of the day in
 * flight: a Day end, an effect's execute, and an effect's description
 * (docs/design.md §13.1, docs/adr/0017-world-window.md). For the time of
 * such a callback it opens this window, and the world's simulation reads
 * answer there as they do after a frame. What one client's screen shows (the
 * camera, the selection, the province view, what is under a point) and the
 * commands stay with the frame.
 */
#ifndef ANVIL_GAME_WORLD_WINDOW_H
#define ANVIL_GAME_WORLD_WINDOW_H

#include <anvil/anvil_plugin.h>

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ANVIL_GAME_WORLD_WINDOW_SERVICE "anvil-game.world_window"
#define ANVIL_GAME_WORLD_WINDOW_SERVICE_VERSION 1

typedef struct AnvilGameWorldWindow {
    uint32_t size;
    /* Opens the window and answers 1; answers 0 and opens nothing on any
     * thread but the game's main thread. Calls nest. The world still answers
     * ANVIL_ERROR_WRONG_PHASE outside a session and while a save loads. */
    uint32_t (*enter)(void);
    /* Closes what one enter that answered 1 opened, on the same thread. */
    void (*leave)(void);
} AnvilGameWorldWindow;

typedef struct AnvilGameWorldWindowService {
    uint32_t size;
    /* The window, for anvil-script alone: ANVIL_ERROR_WRONG_KIND for any
     * other caller, ANVIL_ERROR_INVALID_ARGUMENT for a NULL argument. */
    AnvilResult (*claim)(AnvilPlugin *self, const AnvilGameWorldWindow **out);
} AnvilGameWorldWindowService;

#ifdef __cplusplus
}
#endif

#endif /* ANVIL_GAME_WORLD_WINDOW_H */
