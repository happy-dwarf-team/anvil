#include "primitives.hpp"

#include <windows.h>

#include <cstddef>
#include <cstring>
#include <vector>

#include "session.hpp"
#include "world.hpp"

namespace anvil_game {

// The console dispatcher's answer, which it builds in the caller's memory.
struct ConsoleResult {
    std::uint8_t success;
    std::uint8_t padding[7];
    AnvilGameString text;
};
static_assert(sizeof(AnvilGameString) == 0x20);
static_assert(sizeof(ConsoleResult) == 0x28);

namespace {

constexpr std::uint64_t kMaxAnswer = 1u << 20;  // a longer answer is taken as garbage

// The game's vector of strings, as the dispatcher reads the tokens.
struct TokenVector {
    AnvilGameString* begin;
    AnvilGameString* end;
    AnvilGameString* capacity_end;
};

// Only reads are guarded (docs/design.md, "Faults"): the string functions
// allocate and free with the game's heap and a command may change the game,
// so a fault in them goes on to the crash handler, as in the player's console.
// No objects with destructors here: the body runs under __try.
bool guarded_read(std::uintptr_t address, void* out, std::size_t size) {
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(address), size);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER
                                                                  : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

// The answer's bytes, checked against its own length and capacity first.
AnvilResult copy_answer(const AnvilGameString& text, std::string& out) {
    if (text.length > text.capacity || text.length > kMaxAnswer || text.capacity < 15) return ANVIL_ERROR_INTERNAL;
    out.resize(static_cast<std::size_t>(text.length));
    if (out.empty()) return ANVIL_OK;
    const auto at = text.capacity >= 16 ? reinterpret_cast<std::uintptr_t>(text.text.pointer)
                                        : reinterpret_cast<std::uintptr_t>(text.text.buffer);
    return guarded_read(at, out.data(), out.size()) ? ANVIL_OK : ANVIL_ERROR_INTERNAL;
}

}  // namespace

AnvilResult read_root(const PrimitivesLayout& l, std::uintptr_t& root) {
    std::uintptr_t value = 0;
    if (l.root == nullptr || !guarded_read(reinterpret_cast<std::uintptr_t>(l.root), &value, sizeof value)) {
        return ANVIL_ERROR_INTERNAL;
    }
    if (value == 0) return ANVIL_ERROR_WRONG_PHASE;
    root = value;
    return ANVIL_OK;
}

AnvilResult read_date_now(const PrimitivesLayout& l, std::int32_t& hours) {
    std::uintptr_t root = 0;
    if (const AnvilResult r = read_root(l, root); r != ANVIL_OK) return r;
    std::int32_t value = 0;
    if (!guarded_read(root + l.date, &value, sizeof value)) return ANVIL_ERROR_INTERNAL;
    if (value <= 0 || value == kUnsetDate) return ANVIL_ERROR_WRONG_PHASE;
    hours = value;
    return ANVIL_OK;
}

AnvilResult run_console(const PrimitivesLayout& l, const char* const* tokens, std::uint32_t count, bool& success,
                        std::string& utf8) {
    std::uintptr_t manager = 0;
    if (!guarded_read(reinterpret_cast<std::uintptr_t>(l.console_manager), &manager, sizeof manager)) {
        return ANVIL_ERROR_INTERNAL;
    }
    if (manager == 0) return ANVIL_ERROR_WRONG_PHASE;
    // Each token a string of the game's, so that whatever the command keeps
    // of it was made by the game's own allocator.
    std::vector<AnvilGameString> strings(count);
    for (AnvilGameString& s : strings) s.capacity = 15;
    for (std::uint32_t i = 0; i < count; ++i) l.string_assign(&strings[i], tokens[i], std::strlen(tokens[i]));
    const TokenVector vector{strings.data(), strings.data() + count, strings.data() + count};
    ConsoleResult result;
    std::memset(&result, 0, sizeof result);
    l.console_dispatch(reinterpret_cast<void*>(manager), &result, &vector);
    for (AnvilGameString& s : strings) l.string_free(&s);
    success = result.success != 0;
    std::string raw;
    const AnvilResult copied = copy_answer(result.text, raw);
    // An answer that is not a string is left as it is: clearing it could free garbage.
    if (copied != ANVIL_OK) return copied;
    l.string_free(&result.text);
    utf8 = game_text_to_utf8(raw);
    return ANVIL_OK;
}

}  // namespace anvil_game
