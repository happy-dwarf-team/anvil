#pragma once

#include "load_reason.hpp"

#include <string>

namespace anvil {

// What became of a plugin at one start (GLOSSARY: Outcome). A plugin whose
// phase has not run has none yet; a module has none of its own, it shares its
// plugin's.
struct Outcome {
    enum class Kind { loaded, failed, skipped, disabled };
    Kind kind = Kind::loaded;
    // failed, skipped and disabled: why, as the resolver, the start plan or
    // the plugin set's load decided it (skipped: its kind is the one the
    // benchmark record names; disabled: by the benchmark arm or the player).
    LoadReason reason;
};

// The words the log, the crash report and the benchmark record use:
// "loaded", "failed", "skipped", "disabled", and "pending" for no outcome yet.
const char* outcome_name(Outcome::Kind kind);
const char* outcome_name(const Outcome* outcome);

}  // namespace anvil
