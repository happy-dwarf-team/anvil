#pragma once

// What the game process and its crash helper process (anvil-crash.exe, ADR
// 0022) share: one page of memory and two events, handed to the helper as
// inherited handles. The game writes a dump request at a crash, the helper
// answers it, and when the game has ended the helper records how in the start
// journal. Nothing here allocates: the game side runs on a crashed process.

#include <windows.h>

#include <cstdint>

namespace anvil::crash {

struct Channel {
    static constexpr uint32_t kMagic = 0x48435641;  // "AVCH"
    static constexpr uint32_t kVersion = 1;
    uint32_t magic;
    uint32_t version;

    // Set by the helper once it has the minidump writer and its pending file.
    volatile LONG ready;

    // A dump request, from the game: the crashed thread, its
    // EXCEPTION_POINTERS in the game's memory, and the name the dump is kept
    // under in the crash folder (<stem>.dmp). `requested` numbers it.
    volatile LONG requested;
    DWORD thread;
    uint64_t pointers;
    wchar_t stem[64];

    // The helper's answer: `answered` = `requested` when done; `error` 0 when
    // the dump is kept, else the Win32 error.
    volatile LONG answered;
    DWORD error;

    // How the game ends, for the start journal (the helper reads it after the
    // game has ended).
    volatile LONG reports;        // crash reports claimed
    volatile LONG64 last_fatal;   // GetTickCount64 of the last fatal-looking exception
    volatile LONG exiting;        // Anvil's own exit began (the process detaches its DLLs)
    volatile LONG journal_ended;  // and Anvil wrote this start's end in the journal
};

// The command line's switches: anvil-crash.exe --game <handle> --channel
// <handle> --wake <handle> --done <handle> --crashes <folder> --anvil
// <folder> --start <id>. Handles are inherited, written in decimal.
inline constexpr const wchar_t* kHelperExe = L"anvil-crash.exe";

// The helper's pending dump file in the crash folder, kept open and deleted on
// close unless a dump keeps it (the game's own fallback uses pending-<pid>.dmp).
inline constexpr const wchar_t* kHelperPending = L"pending-%lu.helper.dmp";

}  // namespace anvil::crash
