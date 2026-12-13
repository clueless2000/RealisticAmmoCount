Realistic Ammo Count

A native mod (`dk2ml` API v3) for Door Kickers 2 that replaces unlimited reserve ammo on Primary and Secondary firearms with finite, per-trooper customizable magazine and shell counts, and adds customizable ammo/item counts for Underbarrel Grenade Launchers, Utility Pouches, and Support Gear 1 — complete with live Mobility & Concealment impact.

* Features

1. Loadout Screen Controls

Monochrome black-and-white native GUI controls placed cleanly inside the bottom of each eligible loadout card (persisted per trooper in `settings.ini` and synced with Copy/Paste Loadout):

- Primary & Secondary Firearms (bottom-right of weapon card — reserve ONLY, on top of 1 loaded in the weapon):

  - Primary (magazine-fed): `0–12` reserve mags (default `5`)
  - Secondary (magazine-fed): `0–8` reserve mags (default `3`)
  - Shell-by-shell weapons (`cyclicReload=1`, e.g., shotguns / revolvers): `0–48` loose reserve shells (default `16`, shown as `16S`), with customizable `Shift+Click` step (`2–12`, default `4`)

- All Launchers — Fixed `1 Loaded + N Reserve` (always on, independent of the Magazine Mode toggle):

  - Underbarrel Grenade Launchers (UBGL, bottom-left of Primary card, shown as `4G`): `0–12` reserve rounds on top of `1` chambered round (default = `nativeTotal - 1`, e.g., `4` reserve = `5` total; `0` reserve = `1` total)
  - Standalone Grenade Launchers (`SupportGear1`, e.g., M320 / M79 / MGL): `0–12` reserve rounds on top of `1` loaded round
  - Rocket Launchers (`SupportGear1`, e.g., AT4 / RPG / Carl Gustaf): `0–6` reserve rockets on top of `1` loaded rocket (default `0` reserve = `1` total for single-shot launchers)

- Utility Pouches (`UtilityPouch1`, `UtilityPouch2`) & `SupportGear1` (total carried count):

  - Explosives (breaching charges, slap charges, C4, etc.): `0–12` (default = item's native count)
  - Handhelds (frags, flashbangs, 9-bangs, stingers, smokes, etc. — glowsticks / chemlights excluded): `0–12` (default = item's native count)

- Exclusions: Mounted weapons (e.g., DShK), enemy weapons, glowsticks, and non-consumable tools (Crowbar, Spy Camera, Lockpick, Bolt Cutters, Dynamic Hammer, Shield, etc.) are excluded.

2. Two Reserve Simulation Modes for Firearms (Modloader Menu)

  - Simulated Separate Magazine Tracking (ON): Tracks every reserve magazine individually. The first reload cycle loads initial reserve mags `Mag #1 to Mag #N` strictly in order and retains partially spent mags from tactical reloads at the back (preserving `+1` chambered rounds on closed-bolt firearms). After the initial cycle, reloads pick the reserve mag with the most rounds left.

  - Pooled / CoD Style (OFF): Shared bullet pool; reloads pull only the missing rounds needed to top off the magazine.

3. In-Mission HUD, Radial Wheel & Deployment Card Sync

  - In-Mission HUD Reserve Readout: Displays remaining reserve mags `[mags]` (separate-mag mode) or rounds/shells `(N)` (pooled / shell-by-shell mode) directly above each trooper's native weapon ammo counter.

  - Radial Action Wheel: Updates both numerator and denominator (`cur/max`, e.g., `7/7` → `6/7`) for UBGLs, standalone GLs, rocket launchers, explosives, and handhelds.

  - Deployment Screen & In-Mission Hover Card: Updates utility icon quantities (`#Inv_Utility0..3`) to match actual carried / remaining counts (both deployed and undeployed).

4. Weight / Mobility & Concealment Impact (Opt-In)

- Opt-in Toggles (default OFF): `Enable Mobility Impact (Penalties & Bonuses)` and `Enable Concealment Impact (Penalties & Bonuses)` in the Modloader menu let you independently enable or disable the mod's Mobility and Concealment modifiers (leaving vanilla values untouched when OFF).

- Round-Based Scaling for Primary & Secondary Firearms: Impact is calculated continuously from total reserve rounds carried (e.g., `6 × 30`-rd mags = `3 × 60`-rd mags, and `2 × 100`-rd LMG mags = `5 × 40`-rd AR mags):

  - Primary: scaled per 30 reserve rounds relative to the 150-round baseline (`Mobility/Concealment per Primary Round`)
  - Secondary: scaled per 15 reserve rounds relative to the 45-round baseline (`Mobility/Concealment per Secondary Round`)
  - Shell-by-shell weapons: scaled per individual shell relative to the 16-shell baseline

- Launchers, Explosives & Handhelds: scaled per item relative to each item's native count.

- Updates live on the Customization screen Mobility & Concealment stat bars when clicking `-`/`+` or adjusting sliders, and applies in-mission.

- Modloader Menu Sliders & Reset Buttons: Individual Mobility and Concealment sliders for Primary Round, Secondary Round, Shotgun Shell, 40mm UBGL Round, Explosive, Handheld, Standalone GL Round, and Rocket — each with its own Set to Default button, plus a Reset All Sliders to Default button.

* Installation
1. Install [Door Kickers 2 Modloader (`dk2ml` 2.0.2+)](https://github.com/gabrweu/doorkickers-modloader).
2. Copy the `Realistic Ammo Count` folder to:
   `%LOCALAPPDATA%\KillHouseGames\DoorKickers2\mods_upload\Realistic Ammo Count`

* Requirements

- dk2ml 2.0.2+ (`Door Kickers 2 Modloader`)
- Game version 114 (all symbols, offsets, sizes, and enums are resolved dynamically from `DoorKickers2.pdb`)

* Building from Source
```powershell
.\source\build.ps1 -Zig path\to\zig.exe
```

* Credits
- [Door Kickers 2 Modloader (`dk2ml`)](https://github.com/gabrweu/doorkickers-modloader) by gabrweu — required native plugin loader (API v3) and unmodified `dk2ml.h` header.

* Designed for native compatibility with bascially most of any other mods.

*All plugin code in `source/realistic_ammo_count.c` is original; no code was copied from the gameplay/UI mods listed above.*
*Developed with the full assistance of Gemini 4 Neon.*
