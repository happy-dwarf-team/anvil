/*
 * anvil.modset v1: the core's service that tells plugins the mod set this
 * start detected, the mods enabled in the playset the game starts with
 * (design §14, ADR 0015), and the settings profile the calling plugin runs.
 * Look it up with get_service(self, ANVIL_MODSET_SERVICE,
 * ANVIL_MODSET_SERVICE_VERSION); an older Anvil returns NULL. No manifest key
 * is involved.
 *
 * The list is read once, before any plugin loads, and does not change during
 * the process: a mod enabled later counts at the next start. Every string the
 * service gives stays valid until the process ends. Every function may be
 * called from any thread.
 *
 * Plain C11, like anvil_plugin.h. Within service version 1 functions are only
 * appended to the end of AnvilModsetService (check with ANVIL_MODSET_HAS);
 * AnvilMod and AnvilModsetProfile do not change.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef ANVIL_MODSET_H
#define ANVIL_MODSET_H

#include <anvil/anvil_plugin.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ANVIL_MODSET_SERVICE "anvil.modset"
#define ANVIL_MODSET_SERVICE_VERSION 1

/* One enabled mod, as its descriptor (<user dir>/mod/<x>.mod) says it. */
typedef struct AnvilMod {
    const char *descriptor;  /* as dlc_load.json lists it, e.g. "mod/ugc_2630437525.mod" */
    const char *name;        /* `name`; the descriptor's file name when it has none */
    const char *version;     /* `version` as written ("v3.0", "1"); "" without one */
    const char *workshop_id; /* the Steam Workshop item; "" for a local mod */
} AnvilMod;

/* The settings profile of a plugin with a profile selector (ADR 0015). */
typedef struct AnvilModsetProfile {
    const char *selected;  /* the player's choice: "auto", a profile's id or "custom" */
    const char *resolved;  /* the profile in effect at this start: a profile's id or "custom" */
    const char *automatic; /* what Automatic gives for this mod set */
} AnvilModsetProfile;

typedef struct AnvilModsetService {
    uint32_t size; /* sizeof(AnvilModsetService) as known by Anvil */

    /* The number of enabled mods, in the playset's order. */
    uint32_t (*count)(void);

    /* The mod at `index`: ANVIL_ERROR_INVALID_ARGUMENT for an index at or
     * past count() or a NULL `out`. */
    AnvilResult (*get)(uint32_t index, AnvilMod *out);

    /* The calling plugin's settings profile (a module's handle answers for
     * its plugin): ANVIL_ERROR_NOT_DECLARED when its settings.toml has no
     * profile selector, ANVIL_ERROR_INVALID_ARGUMENT for a NULL argument. */
    AnvilResult (*profile)(AnvilPlugin *self, AnvilModsetProfile *out);

    /* Since Anvil 1.29. The folder of the mod at `index`, in UTF-8: its
     * descriptor's `path`, made absolute (a relative one is in the user folder
     * the start read). The folder may not exist. ANVIL_ERROR_UNSUPPORTED,
     * with *out NULL, for a zipped mod (an `archive` and no `path`);
     * ANVIL_ERROR_NOT_FOUND, with *out NULL, when its descriptor cannot be
     * read or has neither; ANVIL_ERROR_INVALID_ARGUMENT for an index at or
     * past count() or a NULL `out`. */
    AnvilResult (*folder)(uint32_t index, const char **out);
} AnvilModsetService;

/* Nonzero when `service` provides `field`. */
#define ANVIL_MODSET_HAS(service, field) \
    ((service)->size >= offsetof(AnvilModsetService, field) + sizeof((service)->field))

#ifdef __cplusplus
}
#endif

#endif /* ANVIL_MODSET_H */
