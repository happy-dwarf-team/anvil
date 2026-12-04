// Shared by the unit test files: the harness (harness.hpp) and manifest helpers.
#pragma once

#include "core/manifest.hpp"
#include "harness.hpp"

#include <windows.h>

#include <cstdio>
#include <exception>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>

inline anvil::Manifest manifest(const std::string& toml) {
    auto r = anvil::parse_manifest_text(toml, L"C:\\plugins\\x");
    // Thrown rather than read from an empty optional: run() fails the test with the parse error.
    if (!r.manifest) throw std::runtime_error("manifest error: " + r.error);
    return *std::move(r.manifest);
}

// A minimal valid plugin.toml v2 with `extra` appended.
inline std::string plugin_toml(const std::string& id, const std::string& extra = "",
                               const std::string& version = "1.0.0", const std::string& phase = "main") {
    return "id = \"" + id + "\"\nname = \"" + id + "\"\nversion = \"" + version + "\"\napi = 2\nentry = \"" + id +
           ".dll\"\nphase = \"" + phase + "\"\naffects_gameplay = false\n" + extra;
}

int fake_benchmark_game();       // anvil_manager_tests --bench-game as the game
