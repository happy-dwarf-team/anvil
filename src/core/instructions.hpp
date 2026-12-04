#pragma once

#include "pe_image.hpp"
#include "symbols.hpp"

#include <cstdint>
#include <string>

namespace anvil {

// The bytes a hook overwrites at least: a 5-byte `jmp rel32`. SafetyHook
// relocates the whole instructions that cover them (the stolen bytes).
inline constexpr uint32_t kHookJumpSize = 5;

// The stolen bytes of a hook at some code: the whole instructions that start in
// the first `jump` bytes, or the first reason a hook must not take them (design
// §8.3). The loader asks when a plugin requests a hook, and `anvil check` asks
// for every symbol a hook could take, so the two hold a site to the same rules.
struct StolenBytes {
    enum class Problem : uint8_t {
        None,
        Undecodable,    // no x86-64 instruction decodes at `at`
        Unrelocatable,  // `name` at `at`: its rel8 has no rel32 form, and SafetyHook mis-encodes it
        BranchInside,   // the short branch at `at` goes to `target` inside the stolen bytes, and the
                        // copy would miss it: SafetyHook widens short branches and keeps their rel8
        BranchNotLast,  // the short branch at `at` is not the last stolen instruction: the copy runs
                        // longer after it, so a thread moved to the copy would land inside an
                        // instruction (anvil#535)
    };
    static constexpr size_t kNoCall = static_cast<size_t>(-1);
    Problem problem = Problem::None;
    size_t at = 0;
    size_t target = 0;           // BranchInside
    const char* name = nullptr;  // Unrelocatable: "jrcxz", "jecxz", "loop", "loope", "loopne"
    size_t length = 0;           // with Problem::None: how many bytes are stolen
    // With Problem::None, the near calls among the stolen instructions (`call
    // rel32`, `call r/m64`). Neither is a problem: a hook is made over both.
    size_t last_call = kNoCall;     // the last stolen instruction is a call, at this offset: a hook
                                    // makes it with the game's own return address (design §8.3)
    size_t earlier_call = kNoCall;  // the first call that is not the last stolen instruction: its
                                    // return address lies inside the hook's jump, so its copy
                                    // returns into the trampoline
};

// `code` holds `available` bytes from the site on. Problems are reported in this
// order: the first instruction that does not decode or cannot be relocated, then
// a short branch to inside, then one that is not the last.
StolenBytes stolen_bytes(const uint8_t* code, size_t available, size_t jump = kHookJumpSize);

// Whether the instruction-boundary rule (design §16) applies to a symbol: a
// function or a site in code with at least kHookJumpSize declared bytes. Data
// and pointer slots are not code; shorter sites can only take a byte patch.
bool has_instruction_boundaries(const Symbol& symbol, MemoryKind section_kind);

// Decodes the symbol's declared bytes at `rva` as x86-64 code (Zydis, read
// through `reader`, so "??" bytes take the image's values) and checks that
//   - every byte belongs to a valid instruction and the last instruction ends
//     exactly at the end of the declared bytes: a block replacement owns whole
//     instructions, and a hook's stolen bytes lie inside what was verified;
//   - the stolen bytes (the instructions that start in the first
//     kHookJumpSize bytes) pass stolen_bytes(), the rules the loader applies
//     when a hook is requested;
//   - at least one of the stolen bytes is a fixed byte, not "??" (anvil#536).
// Returns the first problem, or an empty string.
std::string check_instruction_boundaries(const Symbol& symbol, uint32_t rva, const ImageReader& reader);

}  // namespace anvil
