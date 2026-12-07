/* The ABI between the loader (version.dll) and anvil_core.dll (ADR 0026,
   docs/spec/versioned-install-v1.md §4). The struct only grows: a field is
   read only when `size` covers it. */
#pragma once

#include <stdint.h>
#include <wchar.h>

#define ANVIL_LOADER_ABI 1

typedef struct anvil_loader_info {
    uint32_t size;                /* sizeof(anvil_loader_info) as the loader knows it */
    uint32_t loader_abi;          /* ANVIL_LOADER_ABI of the loader */
    const char* loader_version;   /* the loader's own version, "1.29.0" */
    const wchar_t* game_dir;      /* <EU4>, no trailing separator */
    const wchar_t* version_dir;   /* <EU4>\anvil\versions\<v> */
    const char* version;          /* <v> */
    uint32_t pending;             /* 1: the first starts of a new version (spec §3) */
    uint32_t rolled_back;         /* 1: the loader rolled back at this start */
    const char* rolled_back_from; /* the version it rolled back from, or "" */
    const char* loader_log;       /* what the loader decided, lines separated by '\n'; "" when nothing */
} anvil_loader_info;

/* Exported by anvil_core.dll: the oldest loader ABI it works with. */
#define ANVIL_CORE_MIN_LOADER_ABI_EXPORT "anvil_core_min_loader_abi"
/* Exported by anvil_core.dll. Called once, on the game's main thread at its
   entry point, outside the loader lock. 0: started. */
#define ANVIL_CORE_START_EXPORT "anvil_core_start"
typedef int(__cdecl* anvil_core_start_fn)(const anvil_loader_info* info);
