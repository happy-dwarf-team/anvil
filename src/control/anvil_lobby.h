/*
 * anvil-game.lobby: what anvil-game tells the core of the multiplayer lobby
 * (design 13, 13.1; anvil#466). Not part of the SDK, like anvil_control.h: the
 * core is its only reader, and it may change in any release.
 *
 * Outside a session, the application's game session is single player's dummy or
 * a real one: a multiplayer lobby, a client joining a running game, or a host
 * waiting alone. anvil-game reads it after each outer frame of the main loop
 * while the front end is up and publishes ANVIL_LOBBY_EVENT when it changes:
 * ENTERED when the session became a real one, LEFT when it is the dummy, or
 * none, again. It is not read while a session runs, so a lobby that starts its
 * game sends nothing (ANVIL_GAME_EVENT_SESSION says that), and the lobby is
 * still entered when that session ends. A lobby is no session: the session
 * event, its numbers and session() do not count it.
 */
#ifndef ANVIL_LOBBY_H
#define ANVIL_LOBBY_H

#include <stdint.h>

#define ANVIL_LOBBY_EVENT "anvil-game.lobby" /* payload const AnvilLobby* */

typedef enum AnvilLobbyChange {
    ANVIL_LOBBY_ENTERED = 1,
    ANVIL_LOBBY_LEFT = 2
} AnvilLobbyChange;

typedef struct AnvilLobby {
    uint32_t size;   /* sizeof(AnvilLobby) as known by anvil-game */
    uint32_t change; /* AnvilLobbyChange */
} AnvilLobby;

#endif /* ANVIL_LOBBY_H */
