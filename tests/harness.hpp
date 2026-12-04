// The unit tests' harness: Catch2's test cases and checks, the sequences of
// cases that share one function's state (sequence.hpp), and what main
// (catch_main.cpp) adds: the program's own arguments and its helper modes.
#pragma once

#include "sequence.hpp"

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <windows.h>

#include <cstdio>

namespace anvil_test {

// The program's own arguments (the paths its CMake test passes), as a main
// would see them: argv()[0] is the program, argv()[argc()] is null.
int argc();
char** argv();

// The exit code of a program with a skipped case and no failed one; its CMake
// test has it as SKIP_RETURN_CODE.
inline constexpr int kSkipReturnCode = 4;

// A helper mode (a child process the test starts, a report): it sees the whole
// command line before Catch2 and returns its exit code, or -1 when the command
// line is not its own.
struct ModeRegistration {
    explicit ModeRegistration(int (*mode)(int, char**));
};

}  // namespace anvil_test

#define ANVIL_TEST_MODE(mode) static const ::anvil_test::ModeRegistration anvil_test_mode_##mode(&mode)

// Checks and failures so far in this program, kept by main's listener. A test
// reads them to print its log when a check failed.
inline int g_failures = 0;
inline int g_checks = 0;

// True when the tests run under Wine or Proton (Linux). It reads Wine's own registry hive, so it does not
// depend on the code under test (which has its own detect_wine()). Windows runs are unaffected.
inline bool under_wine() {
    static const bool wine = [] {
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Wine", 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
        RegCloseKey(key);
        return true;
    }();
    return wine;
}

// Names a check that Wine cannot run, so the log says what was skipped and why. Every use is tied to a
// behavior that was probed on its own (see tests/wine.md).
inline void wine_skip(const char* what) { std::printf("  skipped under Wine: %s\n", what); }
