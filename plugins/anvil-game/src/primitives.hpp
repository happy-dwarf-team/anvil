// anvil-game.primitives (1.29.0): the game's allocator, its std::string, its
// console and the root of its state, for plugins with hooks of their own. The
// allocator and the strings are handed out as the game's own functions; the
// root, the live date and a console line are read and run here, under guards.
#pragma once

#include <anvil/anvil_game.h>

#include <cstdint>
#include <string>

namespace anvil_game {

struct ConsoleResult;  // the dispatcher's answer: a success byte, then a std::string

struct PrimitivesLayout {
    void* (*alloc)(std::uint64_t size) = nullptr;
    void (*free)(void* memory) = nullptr;
    AnvilGameString* (*string_assign)(AnvilGameString* text, const char* chars, std::uint64_t count) = nullptr;
    void (*string_free)(AnvilGameString* text) = nullptr;
    // The console manager's global, its dispatcher (manager, result, tokens).
    const std::uintptr_t* console_manager = nullptr;
    ConsoleResult* (*console_dispatch)(void* manager, ConsoleResult* result, const void* tokens) = nullptr;
    // The root's global and the date's offset in the root.
    const std::uintptr_t* root = nullptr;
    std::uint32_t date = 0;
};

// The root object; ANVIL_ERROR_WRONG_PHASE while the game has none.
AnvilResult read_root(const PrimitivesLayout& l, std::uintptr_t& root);

// The root's date in hours; ANVIL_ERROR_WRONG_PHASE without a root or while
// the date is the unset one (no game loaded, or a save being read in).
AnvilResult read_date_now(const PrimitivesLayout& l, std::int32_t& hours);

// One console line: each token built with the game's string assign, the
// dispatcher called, its answer copied as UTF-8, and every string cleared with
// the game's clear. The caller checked the thread, the moment and the tokens.
// Only the reads are guarded: a fault in the game's calls goes on to the crash
// handler. ANVIL_ERROR_WRONG_PHASE before the game made its console;
// ANVIL_ERROR_INTERNAL when the answer is not a string (it is then left alone).
AnvilResult run_console(const PrimitivesLayout& l, const char* const* tokens, std::uint32_t count, bool& success,
                        std::string& utf8);

}  // namespace anvil_game
