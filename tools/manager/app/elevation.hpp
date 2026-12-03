#pragma once

#include "elevated_step.hpp"

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace anvil::manager {

// The Manager's side of "Retry as administrator" (elevated_step.hpp,
// design §15): it stays unelevated and hands one step to an elevated copy.
struct ElevatedRun {
    bool cancelled = false;  // the player said no to Windows' question
    std::string error;       // the copy did not start or left no result
    std::optional<ElevatedResult> result;
};

// Writes the request to a fresh folder in the temporary folder, asks Windows
// to start this exe as administrator with `--elevated-step` (Windows asks the
// player), waits for that copy to exit and reads its result; the folder goes
// afterwards. Blocks for as long as the player and the step take: run it on
// a worker thread. `zip` is the plugin zip of a PluginZip step.
ElevatedRun run_elevated(HWND owner, const ElevatedStep& step, const std::vector<uint8_t>& zip);

// The elevated copy: `--elevated-step <folder> <sha256>`. No window; it runs
// the step, writes <folder>/result.toml and exits (0 when the step worked).
int run_elevated_step_command(const std::filesystem::path& folder, const std::wstring& sha256);

}  // namespace anvil::manager
