#ifndef RAC_LOADOUT_COUNTS_API_H
#define RAC_LOADOUT_COUNTS_API_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RAC_LOADOUT_COUNTS_INTERFACE_NAME    "RAC.LoadoutCounts"
#define RAC_LOADOUT_COUNTS_INTERFACE_VERSION 1u

/*
 * Optional integration interface published by Realistic Ammo Count (RAC) via:
 *   api->PublishInterface(RAC_LOADOUT_COUNTS_INTERFACE_NAME,
 *                         RAC_LOADOUT_COUNTS_INTERFACE_VERSION,
 *                         &table);
 *
 * Consumer lookup (e.g. Gear Management Overhaul, after PLUGINS_LOADED):
 *   uint32_t ver = 0;
 *   const RAC_LoadoutCounts_V1* rac = (const RAC_LoadoutCounts_V1*)
 *       api->GetInterface(RAC_LOADOUT_COUNTS_INTERFACE_NAME,
 *                         RAC_LOADOUT_COUNTS_INTERFACE_VERSION,
 *                         &ver);
 *   if (rac && rac->structSize >= sizeof(RAC_LoadoutCounts_V1)) { ... }
 *
 * Parameters:
 *   - trooper: live Roster::Trooper* pointer
 *   - slot:    native Inventory::eType enum value
 *              Supported slots (when holding a RAC-managed item):
 *                PRIMARY_WEAPON, SECONDARY_WEAPON,
 *                UTILITY_POUCH1, UTILITY_POUCH2,
 *                SUPPORT_GEAR1, SUPPORT_GEAR2, SUPPORT_GEAR3
 *
 * Count semantics (identical to RAC's UI selectors and INI persistence):
 *   - Magazine-fed firearms (Primary / Secondary / Support firearm): reserve magazines (0..N)
 *   - Cyclic / tube-fed firearms (shotguns, revolvers, etc.):        reserve shells (0..N)
 *   - Standalone launchers (M320, RPG, AT4, etc.):                   reserve rounds (1 loaded + N reserve, 0..N)
 *   - Explosives / grenades / smokes / handhelds / glowsticks:       total count (0..N; drones clamped to >= 1)
 *   - Secondary count on PRIMARY_WEAPON (when equipped with UBGL):   reserve UBGL rounds (1 loaded + N reserve, 0..N)
 *
 * Managed paste flow:
 *   1. Call BeginManagedPaste(trooper) before mutating trooper's loadout slots
 *      (refcounted; safe to nest and safe across multiple troopers during Paste to All / preset load).
 *   2. Copy/apply eligible equipment slots on trooper.
 *   3. For each eligible slot, call SetCount(...) (and SetSecondaryCount(...) if
 *      GetSecondaryCount(...) succeeded on the source).
 *   4. Call EndManagedPaste(trooper). RAC suppresses its automatic whole-loadout
 *      count copy and deferred Roster::Save / preset-hash count overwrite for that
 *      trooper, updates its internal squad snapshot, and refreshes the customize UI/stats.
 */
typedef struct RAC_LoadoutCounts_V1 {
    uint32_t structSize;

    /* Reads RAC's effective count for (trooper, slot) into *count.
     * Returns false if trooper/count is NULL or the slot/equipped item is unsupported. */
    bool (*GetCount)(const void* trooper, int32_t slot, int32_t* count);

    /* Verifies that trooper's slot currently equips expectedItemId (case-insensitive),
     * validates/clamps count (0 is valid; negative returns false), updates and persists
     * ONLY that slot's count, and refreshes live unused firearms if in-mission. */
    bool (*SetCount)(void* trooper, int32_t slot, const char* expectedItemId, int32_t count);

    /* Begins a managed paste scope for trooper. While active (and across deferred
     * Roster::Save after EndManagedPaste), RAC skips automatic whole-loadout count
     * copying for this trooper. Returns false if trooper is NULL or table is full. */
    bool (*BeginManagedPaste)(void* trooper);

    /* Ends a managed paste scope for trooper, syncing RAC's squad snapshot so
     * deferred Roster::Save will not overwrite counts, and refreshing customize UI/stats. */
    void (*EndManagedPaste)(void* trooper);

    /* Optional secondary independent count for slots that carry two counts
     * (currently PRIMARY_WEAPON's underbarrel grenade launcher reserve count).
     * Returns false if the slot/equipped item has no secondary count. */
    bool (*GetSecondaryCount)(const void* trooper, int32_t slot, int32_t* count);
    bool (*SetSecondaryCount)(void* trooper, int32_t slot, const char* expectedItemId, int32_t count);
} RAC_LoadoutCounts_V1;

#ifdef __cplusplus
}
#endif

#endif /* RAC_LOADOUT_COUNTS_API_H */
