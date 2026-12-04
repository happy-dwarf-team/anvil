#include "instructions.hpp"

#include <Zydis/Zydis.h>

#include <algorithm>
#include <cstdio>
#include <vector>

namespace anvil {
namespace {

constexpr size_t kMaxInstruction = 15;  // the longest x86 instruction

std::string offset_text(size_t offset, uint32_t rva) {
    char text[64];
    std::snprintf(text, sizeof(text), "+0x%zX (rva 0x%llX)", offset, static_cast<unsigned long long>(rva) + offset);
    return text;
}

// Instructions SafetyHook mis-encodes when it relocates them: their rel8 has
// no rel32 form.
const char* unrelocatable(ZydisMnemonic mnemonic) {
    switch (mnemonic) {
    case ZYDIS_MNEMONIC_JCXZ: return "jcxz";
    case ZYDIS_MNEMONIC_JRCXZ: return "jrcxz";
    case ZYDIS_MNEMONIC_JECXZ: return "jecxz";
    case ZYDIS_MNEMONIC_LOOP: return "loop";
    case ZYDIS_MNEMONIC_LOOPE: return "loope";
    case ZYDIS_MNEMONIC_LOOPNE: return "loopne";
    default: return nullptr;
    }
}

// A short (rel8) jcc or jmp: SafetyHook's E9 trampoline holds it as a near one.
bool widened_branch(const ZydisDecodedInstruction& instruction) {
    return instruction.meta.branch_type == ZYDIS_BRANCH_TYPE_SHORT &&
           (instruction.meta.category == ZYDIS_CATEGORY_COND_BR ||
            instruction.meta.category == ZYDIS_CATEGORY_UNCOND_BR);
}

}  // namespace

bool has_instruction_boundaries(const Symbol& symbol, MemoryKind section_kind) {
    return section_kind == MemoryKind::Code &&
           (symbol.kind == SymbolKind::Function || symbol.kind == SymbolKind::Site) &&
           symbol.bytes.size() >= kHookJumpSize;
}

StolenBytes stolen_bytes(const uint8_t* code, size_t available, size_t jump) {
    StolenBytes result;
    ZydisDecoder decoder;
    ZydisDecoderInit(&decoder, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
    struct Short {
        size_t at;
        size_t end;
        int64_t target;
    };
    std::vector<Short> shorts;
    size_t at = 0;
    size_t last_at = 0;
    bool last_calls = false;
    while (at < jump) {
        ZydisDecodedInstruction instruction;
        if (at >= available ||
            !ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&decoder, nullptr, code + at, available - at, &instruction))) {
            result.problem = StolenBytes::Problem::Undecodable;
            result.at = at;
            return result;
        }
        if (const char* name = unrelocatable(instruction.mnemonic)) {
            result.problem = StolenBytes::Problem::Unrelocatable;
            result.at = at;
            result.name = name;
            return result;
        }
        const size_t end = at + instruction.length;
        if (widened_branch(instruction)) {
            shorts.push_back({at, end, static_cast<int64_t>(end) + static_cast<int64_t>(instruction.raw.imm[0].value.s)});
        }
        // The call before this instruction was not the last one.
        if (last_calls && result.earlier_call == StolenBytes::kNoCall) result.earlier_call = last_at;
        last_calls = instruction.meta.category == ZYDIS_CATEGORY_CALL &&
                     instruction.meta.branch_type == ZYDIS_BRANCH_TYPE_NEAR;
        last_at = at;
        at = end;
    }
    if (last_calls) result.last_call = last_at;
    // SafetyHook widens a short branch and keeps its old rel8 when the target is
    // inside the stolen bytes, which is right only for a forward target with no
    // other widened branch between: a loop head (dec ecx; jnz back) would jump
    // into the middle of an instruction of the copy.
    for (const Short& s : shorts) {
        if (s.target < 0 || s.target >= static_cast<int64_t>(at)) continue;  // relocated by its address
        const bool backward = s.target <= static_cast<int64_t>(s.at);
        const bool across = std::any_of(shorts.begin(), shorts.end(), [&](const Short& other) {
            return other.at > s.at && static_cast<int64_t>(other.at) < s.target;
        });
        // A target inside the branch itself is no instruction either.
        const bool itself = s.target > static_cast<int64_t>(s.at) && s.target < static_cast<int64_t>(s.end);
        if (backward || across || itself) {
            result.problem = StolenBytes::Problem::BranchInside;
            result.at = s.at;
            result.target = static_cast<size_t>(s.target);
            return result;
        }
    }
    // A thread that stands inside the stolen bytes when the jump goes in goes on
    // at the same offset of the copy; past a widened branch the copy runs longer.
    for (const Short& s : shorts) {
        if (s.end < at) {
            result.problem = StolenBytes::Problem::BranchNotLast;
            result.at = s.at;
            return result;
        }
    }
    result.length = at;
    return result;
}

std::string check_instruction_boundaries(const Symbol& symbol, uint32_t rva, const ImageReader& reader) {
    const size_t size = symbol.bytes.size();
    // The declared bytes and as many bytes after them as the image has (up to
    // one instruction), so an instruction that runs past the end still decodes.
    std::vector<uint8_t> code(size + kMaxInstruction);
    if (!reader.read(rva, code.data(), size)) return "instruction boundaries: the bytes cannot be read";
    size_t available = size;
    for (size_t extra = kMaxInstruction; extra > 0; --extra) {
        if (reader.read(rva + static_cast<uint32_t>(size), code.data() + size, extra)) {
            available += extra;
            break;
        }
    }

    const std::string first = " in the first " + std::to_string(kHookJumpSize) + " bytes";
    const StolenBytes stolen_rule = stolen_bytes(code.data(), available);
    switch (stolen_rule.problem) {
    case StolenBytes::Problem::None: break;
    case StolenBytes::Problem::Undecodable:
        return "instruction boundaries: no valid x86-64 instruction at " + offset_text(stolen_rule.at, rva);
    case StolenBytes::Problem::Unrelocatable:
        return "instruction boundaries: " + std::string(stolen_rule.name) + " at " + offset_text(stolen_rule.at, rva) +
               " lies" + first + ", which a hook relocates, and cannot be relocated";
    case StolenBytes::Problem::BranchInside: {
        char target[32];
        std::snprintf(target, sizeof(target), "+0x%zX", stolen_rule.target);
        return "instruction boundaries: the short branch at " + offset_text(stolen_rule.at, rva) + " goes to " + target +
               ", inside the instructions" + first + ", which a hook relocates: its copy would miss that target";
    }
    case StolenBytes::Problem::BranchNotLast:
        return "instruction boundaries: the short branch at " + offset_text(stolen_rule.at, rva) +
               " is not the last of the instructions" + first +
               ", which a hook relocates; hook the code at or after it instead";
    }

    ZydisDecoder decoder;
    ZydisDecoderInit(&decoder, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64);
    size_t offset = 0;
    while (offset < size) {
        ZydisDecodedInstruction instruction;
        if (!ZYAN_SUCCESS(ZydisDecoderDecodeInstruction(&decoder, nullptr, code.data() + offset, available - offset,
                                                        &instruction))) {
            return "instruction boundaries: no valid x86-64 instruction at " + offset_text(offset, rva);
        }
        const size_t end = offset + instruction.length;
        if (end > size) {
            return "instruction boundaries: the " + std::to_string(instruction.length) + "-byte instruction at " +
                   offset_text(offset, rva) + " ends past the declared " + std::to_string(size) +
                   " bytes; declare whole instructions (" + std::to_string(end) + " bytes)";
        }
        offset = end;
    }
    const size_t stolen = stolen_rule.length;
    // A hook writes over the stolen bytes: at least one of them must be fixed,
    // so the jump never lands on code that only "??" bytes matched.
    if (!symbol.mask.empty()) {
        bool fixed = false;
        for (size_t i = 0; i < stolen && i < symbol.mask.size(); ++i) fixed |= symbol.mask[i] == 0xFF;
        if (!fixed) {
            return "instruction boundaries: the " + std::to_string(stolen) +
                   " bytes a hook overwrites are all \"??\"; at least one of them must be a fixed byte";
        }
    }
    return {};
}

}  // namespace anvil
