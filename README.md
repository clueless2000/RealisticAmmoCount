# Realistic Ammo Count (v1.2.6)

Steam Workshop: https://steamcommunity.com/sharedfiles/filedetails/?id=3855065129

> **v1.2.6-1 (DK2 v1.16) — What's New:**
> - **Integration patch with Gear Management OverHaul:** Published the optional `RAC.LoadoutCounts` v1 C interface via `dk2ml` (`PublishInterface`/`GetInterface`, see `source/rac_loadout_counts_api.h`) with per-slot `GetCount`/`SetCount`, optional `GetSecondaryCount`/`SetSecondaryCount` (for Primary UBGL reserve counts), and `BeginManagedPaste`/`EndManagedPaste` (handling both immediate and deferred `Roster::Save` suppression) so GMO can copy/paste individual slots, Paste to All, and load presets without overwriting locked or unchanged slots.

> **v1.2.6 (DK2 v1.15) — What's New:**
> - **Glowstick / Chemlight Ammo Count (`0–24`, default `8`):** Added ammo-count-only customization for glowsticks, chemlights, chemsticks, and cyalumes across all Utility and Support slots (`0–24` total, default `8`), with **zero Mobility or Concealment penalty** and full radial action wheel, deployment card, preset, and Co-op sync support.

> **v1.2.5 (DK2 v1.15) — What's New:**
> - **Fixed "Paste to All" Loadouts:** Fixed both native `bApplyToAll` and modded bulk-paste flows (via `Roster::Save` tracking) so Paste-All copies customized ammo, grenade, and gear counts to every trooper in the squad.
> - **Full `SupportGear2` & `SupportGear3` Large-Slot Support:** Extended full consumable, launcher, explosive, drone, and glowstick tracking and persistence to `SupportGear2` and `SupportGear3` (fixing modded large-slot item count resets).
> - **Load-Order-Independent Persistence & Non-ASCII Keys:** Hex-encoded non-ASCII bytes in `settings.ini` trooper keys to prevent name collisions on non-English/symbol trooper names, and flushed `settings.ini` immediately on save so custom counts persist reliably regardless of mod load order.

> **v1.2.4-3 (DK2 v1.15) — What's New:**
> - **Normalized Grenade & Pouch-Explosive Weights:** Fixed inconsistent/backwards weights in multi-pack mods like Blue Vector (where V40 mini grenades could weigh more than regular frags or a 5-pack weighed more per item than a 3-pack). When Mobility or Concealment Impact is enabled, RAC now cancels each pack's baked XML modifier and applies pure per-item weight for the actual carried count (`Mini/V40 = 0.60×`, `Flashbang/Smoke/Stinger = 1.0×`, `Frag/Lethal = 1.30×`; `Slap/Tape/Strip/Door charges = 0.75×`, heavy `Breaching/C4 = 1.0×`), so identical counts always weigh the same regardless of pack size or pouch slot.

> **v1.2.4-2 (DK2 v1.15) — What's New:**
> - **Extended Reserve Magazine Cap (`0–30`):** Raised the maximum customizable reserve magazine count from `12` (Primary) / `8` (Secondary) up to **`30` reserve mags** for both Primary and Secondary magazine-fed firearms across loadout `-`/`+` controls, Modloader default sliders, Era/GMO presets, and Co-op sync.

> **v1.2.4-1 (DK2 v1.15) — What's New:**
> - **Opt-In Hide In-Game Ammo UI Toggles (default OFF):** Added two independent checkboxes under **General** in the Modloader menu for immersive/hardcore runs (live-toggleable in both Single-Player and Co-op):
>   - **Hide In-Game Current Mag Ammo UI:** Hides the current magazine round counter (e.g. `27/30`) on the upper-left trooper HUD, in-mission trooper hover card, and the loaded portion of the breaching shotgun radial/tooltip counter.
>   - **Hide In-Game Reserve Mag / Ammo Pool UI:** Hides RAC's reserve `[mags]` / `(rounds)` HUD label and the `[reserve]` portion of the breaching shotgun radial/in-mission hover counters. *(Deployment screen tooltips still show full counts before mission start.)*

> **v1.2.4 (DK2 v1.15) — What's New:**
> - **Customize Screen Mobility Bar Fix (v1.15):** Replaced the broken `#mobility_stats` child-walk fallback with a direct PRE-hook on `UpdateStatsBar` (triggered via `Customize_UpdateEquipmentRelatedStats`) so Mobility penalties/bonuses update live on the Loadout/Customize screen on DK2 `v1.15`. *(Note: Overt units already at `0.00` / `OVERT` base Concealment cannot go lower than `OVERT`, while covert units show live Concealment bar shifts.)*
> - **Grenade & Explosive Mass Scaling:** Added per-type weight multipliers (`gear_item_weight_scale()`) to Mobility and Concealment calculations (both Customize preview and in-mission, plus Co-op Host → Guest sync): Mini/Micro/V40 grenades `0.65×`, Flashbangs/Smokes/Stingers `1.0×`, Lethal/Frag/Offensive/HE/Incendiary grenades `1.30×` (+30% heavier than flashbangs), Slap charges `0.75×`, and Breaching charges/C4 `1.0×`.
> - **Blue Vector FPV Drone Multi-Spawn Fix (SP & Co-op):** Reworked multi-drone deployment to keep the server `Equipment::m_quantity` at native `1` while tracking `droneRemaining` (`1–6`) separately, intercepting `Inventory_Server::Unequip` and re-arming the slot after `Human_Server::ProcessCmdDiscardWeapon` runs. Every deploy (`N → N-1` through `1 → 0`) now triggers DK2's authentic native drone spawn, with Guest client quantity encoding matched to Host in two-way Co-op.

> **DK2 v1.15 Compatibility & Reload/Tracking Fix — What Was Updated:**
> - **Door Kickers 2 v1.15 Support:** Updated manifest (`gameVersion="115"` / `MOD_GAME_VERSION 115u`) and added clean fallbacks for functions MSVC-inlined in DK2 v1.15 (`Firearm::CancelReload`, `Inventory_Server::GetMobilityModifiers` → `Human_Server::GetDefaultMoveSpeed`/`GetTurnSpeed`, `EquipmentHelpers::GetTotalMobilityPercent` → live `#mobility_stats` bar fallback, optional `GameGUI::Customize_OnTrooperSelected`).
> - **Reload & Long-Session Utility Tracking Fixes (reported by `bibbetson33`):** Added `prune_dead_tracking_entries()` to purge stale firearm/gear entries across restarts and multi-mission Operations, raised table caps (`MAX_TROOPER_PROFILES=1024`, `MAX_ACTIVE_FIREARMS=256`, `MAX_ACTIVE_GEAR=512`), explicitly returned `false` (`rax=0`) when blocking `Firearm::Reload`, and hardened reload-completion detection in `Firearm::Update`.

> **v1.2.3 — What's New:**
> - **Blue Vector FPV Drone & Deployable Drone Support (`GEAR_DRONE`):** Fixed `BV_Drone` (and `Drone HRT` / other modded deployable drone items whose `discardWithEntityWhenEmpty` spawns a controllable `Human` entity) failing to spawn when carrying `2+` count, and added a dedicated **`1–6` Drone counter** on the Customization card, radial wheel, hover tooltips, Era/GMO presets, and two-way Co-op sync. Every non-final deploy (`N → N-1`) now spawns a real controllable drone via DK2's native `GameServer::AddDelayedEntitySpawn` (and the final deploy `1 → 0` spawns natively via `discardWithEntityWhenEmpty`), while spawned expendable drone units (`m_expendable`) and `BV_Drone_Boom` remain untouched.
> - **Size & Runtime Optimization:** Stripped dead sections/symbols in `build.ps1` (`realistic_ammo_count.dll` reduced by ~57% to ~146 KB), re-encoded `mod_image.jpg` (~67% smaller at identical `1344×756` resolution), deduplicated source helpers, and cached negative `settings.ini` trooper lookups in memory to eliminate repeated disk reads on uncustomized troopers.

> **v1.2.2 Hotfix v2 — What Was Fixed:**
> - **Breaching Shotgun Radial Wheel & Tooltip HUD:** Breaching Shotguns (`SupportGear1–3`) now display both loaded shells and reserve shells (`cur/max [reserve]`, e.g. `3/3 [10]`) on the radial action wheel and Deployment/In-Mission hover tooltips, matching Primary/Secondary firearms.
> - **Breaching Shotgun Capacity (`2+1 = 3`):** Fixed cyclic closed-bolt 3-round SupportGear breaching shotguns (such as vanilla `Breacher Shotgun` and Blue Vector `FOG_Breacher Shotgun`, which define `roundsPerMagazine="3"` + `closedBolt="1"` in XML and previously spawned `4/4`) to hold **2 shells in the tube + 1 in the chamber = `3/3`** across server capacity/reloads, radial wheel, hover tooltips, top-left HUD, and two-way Co-op (Host ↔ Guest).

> **v1.2.2 Hotfix — What Was Fixed:**
> - **Problem:** Customized magazine, handheld, UBGL, and support gear counts could revert to default item values once in-game due to four interacting deploy-phase issues:
>   1. Deploy slots initialized with a placeholder/previous trooper name locked `trooperNameResolved = true` and never re-applied the real trooper's custom config when placed or edited on the Deploy screen.
>   2. `Human_Server::Deploy` recreated `Equipment` instances (`Equipment::New` + `Firearm::InitBullets`), resetting `m_quantity` back to template defaults.
>   3. `Human_Client::Net_SerializeStateRead` overwrote `Human_Client::m_inventory` quantities *after* `OnNewStateReceived`, causing the radial wheel (`OpenWaypointMenu`) to display default counts.
>   4. During deploy/planning (`m_gameTime == 0`), engine resets on `+1` counts (e.g., `2 → 3` grenades) could falsely trip `hasBeenUsed = true`.
> - **Fix:** Added `resolvedName` + `appliedCfgHash` tracking, gated `hasBeenUsed` on `GameCommon::m_gameTime > 0`, hooked `Human_Server::Deploy` and `Human_Client::Net_SerializeStateRead` (POST), pre-synced client inventory in `OpenWaypointMenu` (PRE), and hardened two-way Co-op Host ↔ Guest sync (`strstr` packet parsing + deploy-phase Guest re-sync).

A native plugin (`dk2ml` API v3) for **Door Kickers 2** that replaces unlimited reserve ammo on Primary, Secondary, and Support-slot firearms (including Breaching Shotguns) with finite, per-trooper customizable magazine and shell counts, and adds customizable ammo/item counts for Underbarrel Grenade Launchers, Utility Pouches, and Support Gear — complete with live Mobility & Concealment impact, loadout preset integration, and two-way Co-op sync.

Works **standalone** with vanilla DK2 + `dk2ml` (no other mods required), as well as alongside UI and content mods.

---

## Features

### 1. Loadout Screen Controls
Monochrome black-and-white native GUI controls placed cleanly inside each eligible loadout card (persisted per trooper in `settings.ini` and synced with Copy/Paste Loadout):

- **Primary, Secondary & Support Firearms** *(reserve ONLY, on top of 1 loaded in the weapon)*:
  - **Primary (magazine-fed):** `0–30` reserve mags (default `5`)
  - **Secondary (magazine-fed):** `0–30` reserve mags (default `3`)
  - **Shell-by-shell weapons** (`cyclicReload=1`, e.g., shotguns / revolvers): `0–48` loose reserve shells (default `16`, shown as `16S`), with customizable `Shift+Click` step (`2–12`, default `4`)
  - **Breaching Shotguns & Support Firearms** (`SupportGear1`, `SupportGear2`, `SupportGear3` — e.g., vanilla `Breacher Shotgun`, Blue Vector `FOG_Breacher Shotgun`, or modded mag-fed support firearms): `0–48` loose reserve shells (default `8S`) or `0–8` reserve mags for mag-fed support firearms, with full reload enforcement, in-mission HUD readout, Mobility/Concealment scaling, preset support, and Co-op sync

- **All Launchers — Fixed `1 Loaded + N Reserve`** *(always on, independent of the Magazine Mode toggle)*:
  - **Underbarrel Grenade Launchers (UBGL)** *(bottom-left of Primary card, shown as `4G`)*: `0–12` reserve rounds on top of `1` chambered round (default = `nativeTotal - 1`, e.g., `4` reserve = `5` total; `0` reserve = `1` total)
  - **Standalone Grenade Launchers** (`SupportGear1–3`, e.g., M320 / M79 / MGL): `0–12` reserve rounds on top of `1` loaded round
  - **Rocket Launchers** (`SupportGear1–3`, e.g., AT4 / RPG / M3 Carl Gustaf): `0–6` reserve rockets on top of `1` loaded rocket (default `0` reserve = `1` total for single-shot launchers)

- **Utility Pouches (`UtilityPouch1`, `UtilityPouch2`) & Support Gear (`SupportGear1–3`)** *(total carried count)*:
  - **Explosives** (breaching charges, slap charges, C4, etc.): `0–12` (default = item's native count)
  - **Handhelds** (frags, flashbangs, 9-bangs, stingers, smokes, etc.): `0–12` (default = item's native count)
  - **Glowsticks / Chemlights** *(ammo count only — zero Mobility/Concealment penalty)*: `0–24` (default `8`)
  - **Deployable Drones** (e.g., Blue Vector `BV_Drone`, `Drone HRT`): `1–6` (default = item's native count)

- **Exclusions:** Mounted weapons (e.g., DShK), enemy weapons, and non-consumable tools (Crowbar, Spy Camera, Lockpick, Bolt Cutters, Dynamic Hammer, Shield, etc.) are excluded.

### 2. Two Reserve Simulation Modes for Firearms (Modloader Menu)
- **Simulated Separate Magazine Tracking (ON):** Tracks every reserve magazine individually. The first reload cycle loads initial reserve mags `Mag #1` to `Mag #N` strictly in order and retains partially spent mags from tactical reloads at the back (preserving `+1` chambered rounds on closed-bolt firearms). After the initial cycle, reloads pick the reserve mag with the most rounds left.
- **Pooled / CoD Style (OFF):** Shared bullet pool; reloads pull only the missing rounds needed to top off the magazine.

### 3. In-Mission HUD, Radial Wheel & Deployment Card Sync
- **In-Mission HUD Reserve Readout:** Displays remaining reserve mags `[mags]` (separate-mag mode) or rounds/shells `(N)` (pooled / shell-by-shell mode) directly above each trooper's native weapon ammo counter (including when switching to a Breaching Shotgun).
- **Radial Action Wheel:** Updates both numerator and denominator (`cur/max`, e.g., `7/7` → `6/7`) for UBGLs, standalone GLs, rocket launchers, explosives, and handhelds.
- **Deployment Screen & In-Mission Hover Card:** Updates utility icon quantities (`#Inv_Utility0..3`) to match actual carried / remaining counts (both deployed and undeployed).

### 4. Weight / Mobility & Concealment Impact (Opt-In)
- **Opt-In Toggles (default OFF):** `Enable Mobility Impact (Penalties & Bonuses)` and `Enable Concealment Impact (Penalties & Bonuses)` in the Modloader menu let you independently enable or disable the mod's Mobility and Concealment modifiers (leaving vanilla values untouched when OFF).
- **Round-Based Scaling for Firearms:** Impact is calculated continuously from total reserve rounds carried (e.g., `6 × 30`-rd mags = `3 × 60`-rd mags, and `2 × 100`-rd LMG mags = `5 × 40`-rd AR mags):
  - **Primary:** scaled per 30 reserve rounds relative to the 150-round baseline (`Mobility/Concealment per Primary Round`)
  - **Secondary:** scaled per 15 reserve rounds relative to the 45-round baseline (`Mobility/Concealment per Secondary Round`)
  - **Shell-by-shell weapons:** scaled per individual shell relative to the 16-shell baseline (8-shell baseline for Breaching Shotguns)
- **Launchers, Explosives & Handhelds:** scaled per item relative to each item's native count.
- **Live Updates:** Updates live on the Customization screen Mobility & Concealment stat bars when clicking `-`/`+` or adjusting sliders, and applies in-mission.
- **Modloader Menu Sliders & Reset Buttons:** Individual Mobility (`0–15%` Primary/UBGL/Explosive/Handheld/Standalone GL, `0–10%` Secondary, `0–8%` Shell, `0–25%` Rocket) and Concealment (`0–6.0` Primary/UBGL/Handheld/Standalone GL, `0–5.0` Secondary, `0–4.0` Shell, `0–8.0` Explosive, `0–10.0` Rocket) sliders — each with its own **Set to Default** button, plus a **Reset All Sliders to Default** button.

### 5. Co-op Two-Way Sync & Loadout Preset Integration
- **Co-op Support (Host ↔ Guest):** Automatically syncs Guest trooper loadout counts (and the Guest's own Reload Style) to the Host, and broadcasts authoritative live reserve mags, reserve rounds, support-firearm reserves, UBGL/consumables, and Mobility/Concealment results back to Guest clients over DK2's native reliable channel (completely silent in chat and idle in single-player). Both players see identical reserve HUDs, radial wheel counters, and hover tooltips, and Modloader setting differences between players are completely negligible (Host's troopers use Host's Reload Style; Guest's troopers use Guest's Reload Style).
- **Loadout Preset Integration (SP & Co-op Safe):** Automatically saves and restores RAC ammo, UBGL, consumable, and Breaching Shotgun counts alongside presets from **era's UI Enhancements** (operator `1–5`, team `1–5`, default, erase, and undo) and **Gear Management Overhaul** (Trooper, Section, and Unit presets).

---

## Requirements

- [Door Kickers 2 Modloader (`dk2ml` 2.0.2+)](https://github.com/gabrweu/doorkickers-modloader)
- Door Kickers 2 **game version 115** (all symbols, offsets, sizes, and enums are resolved dynamically from `DoorKickers2.pdb`)

## Installation

1. Install [Door Kickers 2 Modloader (`dk2ml` 2.0.2+)](https://github.com/gabrweu/doorkickers-modloader).
2. Subscribe on the [Steam Workshop](https://steamcommunity.com/sharedfiles/filedetails/?id=3855065129), or copy the `Realistic Ammo Count` folder to:
   ```text
   %LOCALAPPDATA%\KillHouseGames\DoorKickers2\mods_upload\Realistic Ammo Count
   ```

## Building from Source

Requires [Zig](https://ziglang.org/) (tested with Zig 0.17.x):

```powershell
.\source\build.ps1 -Zig path\to\zig.exe
```

This compiles `source/realistic_ammo_count.c` into `Realistic Ammo Count/native/realistic_ammo_count.dll`.

## Credits

- [Door Kickers 2 Modloader (`dk2ml`)](https://github.com/gabrweu/doorkickers-modloader) by gabrweu — required native plugin loader (API v3) and unmodified `dk2ml.h` header.

Designed for native compatibility with basically any other mod.

*All plugin code in `source/realistic_ammo_count.c` is original; no code was copied from any other gameplay or UI mod.*
*Developed with the full assistance of Gemini 4 Neon.*
