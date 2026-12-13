/*
 * realistic_ammo_count.c
 *
 * Door Kickers 2 native mod (dk2ml API v3): "Realistic Ammo Count"
 * Designed for dk2ml 2.0.2+ and era's UI Enhancements.
 *
 * Features:
 *   1. Finite Reserve Ammo for Primary & Secondary Firearms ONLY (mounted
 *      weapons like DShK and enemy weapons are excluded).
 *   2. Native Black & White Loadout Selectors ([ - ] count [ + ]) placed cleanly
 *      in the bottom-right corner of the Primary and Secondary weapon cards:
 *      - Magazine-fed Primary:   0..12 reserve mags (default 5)
 *      - Magazine-fed Secondary: 0..8  reserve mags (default 3)
 *      - Shell-by-shell weapons (cyclicReload=1): 0..48 reserve shells
 *        (default 16), with customizable Shift+Click step (2..12, default 4).
 *      - Underbarrel Grenade Launcher (UBGL, projectilesPerMagazine > 0):
 *        0..12 40mm rounds (default = weapon's native count), stacked right
 *        above the Primary mag control and synced with the radial action wheel
 *        counter (e.g. 5/5 -> 8/8 -> 7/8).
 *      - Persisted per trooper in settings.ini and synced with Copy/Paste Loadout.
 *   3. Two Reserve Simulation Modes (Modloader toggle):
 *      - Simulated Separate Magazine Tracking (ON): first reload cycle loads
 *        initial reserve mags #1..#N strictly in order, retaining partial mags
 *        at the back (preserving +1 chambered round on closed-bolt guns).
 *        After the initial cycle, reloads pick the reserve mag with the most ammo.
 *      - Pooled / CoD Style (OFF): shared round pool topping off missing rounds.
 *   4. Native In-Mission HUD Reserve Readout: reads GameGUI::m_profiles +
 *      m_profileHumans and attaches #rac_hud_res_0..15 inside each trooper's
 *      #Weapon panel right above #Quantity showing [mags] or (rounds).
 *   5. Weight / Mobility & Concealment Impact: customizable per-mag, per-shell,
 *      and per-GL-round sliders in the Modloader menu; updates LIVE on the
 *      Customization screen bars when clicking -/+ and applies in-mission!
 *
 * Zero stock XML overrides; zero hardcoded addresses/offsets/sizes/enums (R1/R2).
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dk2ml/dk2ml.h"

#define MOD_NAME "Realistic Ammo Count"
#define MOD_VERSION "1.2.1"
#define MOD_AUTHOR "Local"
#define MOD_GAME_VERSION 114u

DK2ML_PLUGIN_MANIFEST(DK2ML_API_VERSION, MOD_NAME, MOD_VERSION, MOD_AUTHOR, "", MOD_GAME_VERSION);

#define ENTITY_POOL_CAP 12000u
#define MAX_PRIMARY_MAGS 12
#define MAX_SECONDARY_MAGS 8
#define MAX_RESERVE_SHELLS 48
#define MAX_GL_ROUNDS 12
#define MAX_EXPLOSIVES 12
#define MAX_HANDHELDS 12
#define MAX_STANDALONE_GL 12
#define MAX_ROCKETS 6
#define MAX_TROOPER_PROFILES 128
#define MAX_ACTIVE_FIREARMS 128
#define MAX_ACTIVE_GEAR 256
#define MAX_HUD_RESERVE_SLOTS 16

#define BASELINE_PRIMARY_MAGS 5
#define BASELINE_SECONDARY_MAGS 3
#define BASELINE_PRIMARY_REF_MAG 30
#define BASELINE_SECONDARY_REF_MAG 15
#define BASELINE_PRIMARY_ROUNDS (BASELINE_PRIMARY_MAGS * BASELINE_PRIMARY_REF_MAG)
#define BASELINE_SECONDARY_ROUNDS (BASELINE_SECONDARY_MAGS * BASELINE_SECONDARY_REF_MAG)
#define BASELINE_SHELLS 16

#define RAC_WIDGET_W 108.0f
#define RAC_WIDGET_H 34.0f
#define RAC_GEAR_WIDGET_W 100.0f
#define RAC_GEAR_WIDGET_H 30.0f

typedef enum GearItemKind {
    GEAR_NONE = 0,
    GEAR_EXPLOSIVE = 1,
    GEAR_HANDHELD = 2,
    GEAR_STANDALONE_GL = 3,
    GEAR_ROCKET = 4
} GearItemKind;

typedef struct Vec2 {
    float x;
    float y;
} Vec2;

typedef struct Vec2i {
    int32_t x;
    int32_t y;
} Vec2i;

/* Function pointer types matching x64 Microsoft ABI (verified from DoorKickers2.pdb mangled signatures) */
typedef void* (*FnGetType)(const void* self);
typedef void (*FnFirearmCancelReload)(void* firearm);
typedef bool (*FnStaticTextChangeText)(void* staticText, const char* text);
typedef void (*FnHumanUpdateConcealment)(void* humanServer);
typedef const void* (*FnObjLibGetEqpByHash)(const void* objLib, uint32_t hash);
typedef const void* (*FnObjLibGetEqpByName)(const void* objLib, const char* name);
typedef bool (*FnCustomizeOnEvent)(void* gameGui, uint32_t eventId, const void* params);
typedef void (*FnCustomizeOnTrooperSelected)(void* gameGui, const void* rosterTrooper);
typedef const void* (*FnDeploySlotGetTrooper)(const void* deploySlot);

/* --- Loader API & Modloader Options --- */
static const DK2ML_API* g_api = NULL;
static wchar_t g_iniPath[4096] = {0};

static bool g_optEnabled = true;
static bool g_optSeparateMags = true;       /* ON = Realistic individual mags, OFF = CoD pooled */
static int g_optDefaultPrimaryMags = 5;     /* 0..12 */
static int g_optDefaultSecondaryMags = 3;   /* 0..8 */
static int g_optDefaultShells = 16;         /* 0..48 */
static int g_optShellShiftStep = 4;         /* 2..12 */
static bool g_optShowHudReserve = true;
static bool g_optMobImpact = false;         /* opt-in: apply mod's mobility penalties & bonuses */
static bool g_optConcealImpact = false;     /* opt-in: apply mod's concealment penalties & bonuses */

/* Per-item Mobility (% move speed) & Concealment impact sliders */
static float g_optMobPerPriMag    = 1.0f;   /* 0.0..5.0% per primary mag */
static float g_optMobPerSecMag    = 0.5f;   /* 0.0..3.0% per secondary mag */
static float g_optMobPerShell     = 0.25f;  /* 0.0..2.0% per shotgun/revolver shell */
static float g_optMobPerGl        = 0.5f;   /* 0.0..5.0% per 40mm UBGL round */
static float g_optMobPerExplosive = 1.5f;   /* 0.0..5.0% per explosive charge */
static float g_optMobPerHandheld  = 0.75f;  /* 0.0..5.0% per handheld grenade (non-glowstick) */
static float g_optMobPerStdGl     = 0.5f;   /* 0.0..5.0% per standalone GL round */
static float g_optMobPerRocket    = 3.0f;   /* 0.0..10.0% per rocket */

static float g_optConcealPerPriMag    = 0.35f; /* 0.0..2.0 per primary mag */
static float g_optConcealPerSecMag    = 0.15f; /* 0.0..1.5 per secondary mag */
static float g_optConcealPerShell     = 0.10f; /* 0.0..1.0 per shotgun/revolver shell */
static float g_optConcealPerGl        = 0.25f; /* 0.0..2.0 per 40mm UBGL round */
static float g_optConcealPerExplosive = 0.60f; /* 0.0..3.0 per explosive charge */
static float g_optConcealPerHandheld  = 0.30f; /* 0.0..2.0 per handheld grenade */
static float g_optConcealPerStdGl     = 0.25f; /* 0.0..2.0 per standalone GL round */
static float g_optConcealPerRocket    = 1.50f; /* 0.0..5.0 per rocket */

/* --- Resolved game globals & functions --- */
static void** g_ppGameClient = NULL;
static void** g_ppGameServer = NULL;
static void** g_ppGameGUI = NULL;
static void** g_ppObjectLibrary = NULL;
static void** g_ppHumanServerType = NULL;
static void** g_ppHumanClientType = NULL;

static FnFirearmCancelReload g_fnFirearmCancelReload = NULL;
static FnStaticTextChangeText g_fnStaticTextChangeText = NULL;
static FnHumanUpdateConcealment g_fnHumanUpdateConcealmentCall = NULL;
static FnObjLibGetEqpByHash g_fnObjLibGetEqpByHash = NULL;
static FnObjLibGetEqpByName g_fnObjLibGetEqpByName = NULL;
static FnCustomizeOnEvent g_fnCustomizeOnEventCall = NULL;
static FnCustomizeOnTrooperSelected g_fnCustomizeOnTrooperSelectedCall = NULL;
static FnDeploySlotGetTrooper g_fnDeploySlotGetTrooper = NULL;

/* Hook target addresses */
static void* g_fnHumanServerUpdate = NULL;
static void* g_fnFirearmReload = NULL;
static void* g_fnFirearmUpdate = NULL;
static void* g_fnFirearmIsMagazineFull = NULL;
static void* g_fnInvGetMobilityModifiers = NULL;
static void* g_fnHumanUpdateConcealment = NULL;
static void* g_fnEqpGetTotalMobilityPct = NULL;
static void* g_fnEqpWorkOutConcealment = NULL;
static void* g_fnUpdateTrooperProfiles = NULL;
static void* g_fnCustomizeOnPaste = NULL;
static void* g_fnOpenWaypointMenu = NULL;
static void* g_fnDeployUpdateTooltip = NULL;
static void* g_fnUpdateEntityTooltip = NULL;

/* Live customization stats refresh tracking */
static bool g_inRefreshStats = false;
static volatile bool g_pendingStatsRefresh = false;
static uint32_t g_mobHookCalls = 0;

/* Resolved field offsets */
static int32_t g_offEntityPool = -1;
static int32_t g_offEntityId = -1;
static int32_t g_offHumanServerType = -1;
static int32_t g_offMobModMove = -1;
static int32_t g_offMobModTurn = -1;
static int32_t g_offHumanServerInventory = -1;
static int32_t g_offHumanServerEquipped = -1;
static int32_t g_offHumanServerSpecs = -1;
static int32_t g_offHumanSpecsConcealment = -1;
static int32_t g_offHumanClientHumanId = -1;
static int32_t g_offHumanIdName = -1;
static int32_t g_offStaticStr48Buf = -1;
static int32_t g_offStaticStr48Hash = -1;
static int32_t g_offStaticStr32Buf = -1;
static uint32_t g_szStaticStr48 = 0;

static int32_t g_offInvEquipment = -1;
static int32_t g_offEqpTemplate = -1;
static int32_t g_offEqpState = -1;
static int32_t g_offEqpQuantity = -1;
static int32_t g_offEqpTmplType = -1;
static int32_t g_offEqpTmplName = -1;
static int32_t g_offEqpTmplCategory = -1;
static int32_t g_offEqpTmplQuantity = -1;
static int32_t g_offHashedStrPtr = -1;

static int32_t g_offModParamsList = -1;
static int32_t g_offListValPtr = -1;
static int32_t g_offListValElements = -1;
static int32_t g_offModValName = -1;
static int32_t g_offModValFloat = -1;
static uint32_t g_szModVal = 0;

static int32_t g_offFirearmClosedBolt = -1;
static int32_t g_offFirearmMagSize = -1;
static int32_t g_offFirearmMagSizeProj = -1;
static int32_t g_offFirearmTmplProjParams = -1;
static int32_t g_offFirearmTmplAtkProj = -1;
static int32_t g_offListAtkRefElements = -1;

static int32_t g_offGameGuiWaypointMenu = -1;
static int32_t g_offGameGuiHudProfiles = -1;
static int32_t g_offGameGuiProfiles = -1;
static int32_t g_offGameGuiProfileHumans = -1;
static int32_t g_offGameGuiCustScreen = -1;
static int32_t g_offGameGuiCustSel = -1;
static int32_t g_offGameGuiCustCopied = -1;
static int32_t g_offGameGuiHumanTooltip = -1;
static int32_t g_offGameGuiDeploySlots = -1;

static int32_t g_offActionWpAction = -1;
static int32_t g_offActionWpOwnerId = -1;
static int32_t g_offStaticTextText = -1;
static int32_t g_offListDeploySlotPtr = -1;
static int32_t g_offListDeploySlotElements = -1;

static int32_t g_offListGuiItemPtr = -1;
static int32_t g_offListGuiItemElements = -1;
static int32_t g_offListUintPtr = -1;
static int32_t g_offListUintElements = -1;

static int32_t g_offTrooperId = -1;
static int32_t g_offTrooperInventory = -1;

static int32_t g_offGuiItemParent = -1;
static int32_t g_offGuiItemSize = -1;
static int32_t g_offGuiItemLocalOrigin = -1;
static int32_t g_offGuiItemHidden = -1;
static int32_t g_offGuiItemAlignFlags = -1;
static int32_t g_offGuiItemEventProps = -1;
static int32_t g_offGuiItemUserData = -1;
static int32_t g_offGuiUserDataId = -1;
static uint32_t g_szItemEventProps = 0;
static int32_t g_offEventPropsActions = -1;
static int32_t g_offListActionPtr = -1;
static int32_t g_offListActionElements = -1;
static int32_t g_offGuiActionEventParams = -1;
static int32_t g_offEventParamsI1 = -1;
static uint32_t g_szEventParams = 0;

static int32_t g_offCheckboxButtons = -1;
static int32_t g_offButtonRenderObjs = -1;
static int32_t g_offRenderObjScale = -1;
static int32_t g_offRenderObjSize = -1;

/* Resolved enum values */
static int64_t g_gameStateRunning = -1;
static int64_t g_humanTypeGoodGuy = -1;
static int64_t g_eqpTypeFirearm = -1;
static int64_t g_eqpTypeGrenade = -1;
static int64_t g_eqpTypeExplosive = -1;
static int64_t g_slotPrimary = -1;
static int64_t g_slotSecondary = -1;
static int64_t g_slotUtility1 = -1;
static int64_t g_slotUtility2 = -1;
static int64_t g_slotSupport1 = -1;
static int64_t g_stateReloading = -1;
static int64_t g_guiEventClick = 2;
static int64_t g_guiEvHoverListEnd = 168;
static int64_t g_actionGrenadeLauncher = 15;
static int64_t g_actionRocketLauncher = 16;
static int64_t g_actionThrowGrenade = 23;
static int64_t g_actionPlantExplosives = 24;

/* --- Native GUI Handles (reset on GUI_LOADED) --- */
static bool g_guiAttached = false;
static void* g_uiPriRoot = NULL;
static void* g_uiPriVal = NULL;
static void* g_uiPriMinus = NULL;
static void* g_uiPriPlus = NULL;
static void* g_uiGlRoot = NULL;
static void* g_uiGlVal = NULL;
static void* g_uiGlMinus = NULL;
static void* g_uiGlPlus = NULL;
static void* g_uiSecRoot = NULL;
static void* g_uiSecVal = NULL;
static void* g_uiSecMinus = NULL;
static void* g_uiSecPlus = NULL;
static void* g_uiUp1Root = NULL;
static void* g_uiUp1Val = NULL;
static void* g_uiUp1Minus = NULL;
static void* g_uiUp1Plus = NULL;
static void* g_uiUp2Root = NULL;
static void* g_uiUp2Val = NULL;
static void* g_uiUp2Minus = NULL;
static void* g_uiUp2Plus = NULL;
static void* g_uiSg1Root = NULL;
static void* g_uiSg1Val = NULL;
static void* g_uiSg1Minus = NULL;
static void* g_uiSg1Plus = NULL;
static void* g_uiHudLabels[MAX_HUD_RESERVE_SLOTS] = {0};
static void* g_uiHudLabelParents[MAX_HUD_RESERVE_SLOTS] = {0};

static char g_lastPriValText[16] = "";
static char g_lastGlValText[16] = "";
static char g_lastSecValText[16] = "";
static char g_lastUp1ValText[16] = "";
static char g_lastUp2ValText[16] = "";
static char g_lastSg1ValText[16] = "";
static char g_lastHudText[MAX_HUD_RESERVE_SLOTS][24];

/* --- Per-Trooper Persistent Loadout Reserve Counts --- */
typedef struct TrooperReserveConfig {
    char name[48];
    int32_t primaryMags;     /* -1 = use default, else 0..12 */
    int32_t primaryShells;   /* -1 = use default, else 0..48 */
    int32_t secondaryMags;   /* -1 = use default, else 0..8 */
    int32_t secondaryShells; /* -1 = use default, else 0..48 */
    int32_t primaryGl;       /* -1 = use weapon native GL count, else 0..12 */
    int32_t utility1;        /* -1 = use item native count */
    int32_t utility2;        /* -1 = use item native count */
    int32_t support1;        /* -1 = use item native count */
} TrooperReserveConfig;

static TrooperReserveConfig g_trooperConfigs[MAX_TROOPER_PROFILES];
static int g_trooperConfigCount = 0;

/* Cached template info for the currently selected trooper on the customization screen */
typedef struct CustomizeGearCache {
    uint32_t hash;
    char name[48];
    GearItemKind kind;
    int32_t nativeCount;
} CustomizeGearCache;

typedef struct CustomizeWeaponCache {
    void* trooperPtr;
    uint32_t primaryHash;
    uint32_t secondaryHash;
    char primaryName[48];
    char secondaryName[48];
    bool primaryValid;
    bool primaryCyclic;
    int32_t primaryMagSize;
    bool primaryHasGl;
    int32_t primaryNativeGlMax;
    bool secondaryValid;
    bool secondaryCyclic;
    int32_t secondaryMagSize;
    CustomizeGearCache gear[3]; /* 0=UtilityPouch1, 1=UtilityPouch2, 2=SupportGear1 */
} CustomizeWeaponCache;

static CustomizeWeaponCache g_custCache = {0};

/* --- Per-Firearm Live In-Mission Reserve State --- */
typedef struct FirearmAmmoState {
    void* firearm;
    uint32_t ownerId;
    int32_t slot;               /* g_slotPrimary or g_slotSecondary */
    bool isCyclic;
    bool closedBolt;
    bool trooperNameResolved;   /* becomes true once Human_Client::m_humanId is available */
    bool hasBeenUsed;           /* true after first shot or reload */
    bool reloadConsumed;        /* prevents double-deducting during a single mag reload */
    int32_t magSize;
    int32_t prevBullets;        /* low 16 bits of m_quantity */
    int32_t prevState;
    int32_t bulletsAtReloadStart;

    /* Underbarrel Grenade Launcher (UBGL) state */
    bool hasGl;
    bool glApplied;
    int32_t nativeGlMax;
    int32_t glMax;              /* customized GL capacity (0..12) */

    /* Individual magazine simulation (Separate Mags ON, non-cyclic):
     * First cycle loads initial reserve mags #1..#N strictly in order;
     * once the initial cycle is complete, picks the reserve mag with the most ammo. */
    int32_t magCount;
    int32_t magRounds[MAX_PRIMARY_MAGS + 2];
    bool magFresh[MAX_PRIMARY_MAGS + 2];

    /* Total reserve rounds (Pooled mode, shell-by-shell, and HUD summary) */
    int32_t reserveRounds;
} FirearmAmmoState;

static FirearmAmmoState g_firearms[MAX_ACTIVE_FIREARMS];
static int g_firearmCount = 0;

/* --- Per-Gear Live In-Mission Tracking (UtilityPouch1, UtilityPouch2, SupportGear1) --- */
typedef struct GearSlotState {
    void* equipment;
    uint32_t ownerId;
    int32_t slot;               /* g_slotUtility1, g_slotUtility2, or g_slotSupport1 */
    int gearIdx;                /* 0=UP1, 1=UP2, 2=SG1 */
    GearItemKind kind;
    bool trooperNameResolved;
    bool hasBeenUsed;
    int32_t nativeMax;
    int32_t customMax;
} GearSlotState;

static GearSlotState g_gearItems[MAX_ACTIVE_GEAR];
static int g_gearItemCount = 0;

/* Rate-limited diagnostic log flags */
static bool g_loggedGuiAttachPri = false;
static bool g_loggedGuiAttachGl = false;
static bool g_loggedGuiAttachSec = false;
static bool g_loggedGuiAttachGear[3] = {false, false, false};
static int  g_custDetectLogCount = 0;
static bool g_loggedFirstFirearm = false;
static bool g_loggedFirstHud = false;
static bool g_loggedFirstReload = false;
static bool g_loggedFirstMobility = false;
static bool g_loggedFirstConceal = false;
static bool g_loggedCustMob = false;
static bool g_loggedCustMobApplied = false;
static bool g_loggedCustConceal = false;
static bool g_loggedCustConcealApplied = false;
static bool g_loggedStatsRefreshMethod = false;
static bool g_loggedGlWheel = false;
static bool g_loggedGlTooltip = false;

/* --- Utility Helpers --- */

static int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float clamp_float(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static uint16_t qty_get_bullets(int32_t rawQty) {
    return (uint16_t)((uint32_t)rawQty & 0xFFFFu);
}

static uint16_t qty_get_projectiles(int32_t rawQty) {
    return (uint16_t)(((uint32_t)rawQty >> 16) & 0xFFFFu);
}

static int32_t qty_pack(uint16_t bullets, uint16_t projectiles) {
    return (int32_t)(((uint32_t)projectiles << 16) | (uint32_t)bullets);
}

static void* entity_get_type(const void* entity) {
    if (!entity) return NULL;
    void* const* vtbl = *(void* const* const*)entity;
    if (!vtbl || !vtbl[1]) return NULL;
    FnGetType fn = (FnGetType)vtbl[1];
    return fn(entity);
}

static void* pool_lookup(void* gameCommon, uint32_t id, void* expectedType) {
    if (!gameCommon || id == 0 || id >= ENTITY_POOL_CAP) return NULL;
    void** pool = (void**)((uint8_t*)gameCommon + g_offEntityPool);
    void* ent = pool[id];
    if (!ent) return NULL;
    if (expectedType && entity_get_type(ent) != expectedType) return NULL;
    return ent;
}

static const char* read_static_str48(const void* addr) {
    if (!addr) return "";
    return (const char*)((const uint8_t*)addr + g_offStaticStr48Buf);
}

static bool modparams_get_float(const void* modParamsList, const char* paramName, float* outVal) {
    if (!modParamsList || !paramName || !outVal) return false;
    const uint8_t* listBase = (const uint8_t*)modParamsList + g_offModParamsList;
    int32_t count = *(const int32_t*)(listBase + g_offListValElements);
    const uint8_t* items = *(const uint8_t* const*)(listBase + g_offListValPtr);
    if (!items || count <= 0 || count > 256 || g_szModVal == 0) return false;
    for (int32_t i = 0; i < count; ++i) {
        const uint8_t* elem = items + (size_t)i * g_szModVal;
        const char* name = (const char*)(elem + g_offModValName + g_offStaticStr32Buf);
        if (_stricmp(name, paramName) == 0) {
            *outVal = *(const float*)(elem + g_offModValFloat);
            return true;
        }
    }
    return false;
}

static bool template_is_cyclic_reload(const void* eqpTemplate) {
    float v = 0.0f;
    if (modparams_get_float(eqpTemplate, "cyclicReload", &v)) {
        return v > 0.5f;
    }
    return false;
}

static int32_t template_get_mag_size(const void* eqpTemplate) {
    float v = 0.0f;
    if (modparams_get_float(eqpTemplate, "roundsPerMagazine", &v) && v >= 1.0f) {
        return (int32_t)(v + 0.5f);
    }
    return 0;
}

static int32_t template_get_gl_size(const void* eqpTemplate) {
    float v = 0.0f;
    if (modparams_get_float(eqpTemplate, "projectilesPerMagazine", &v) && v >= 1.0f) {
        return (int32_t)(v + 0.5f);
    }
    return 0;
}

static bool template_detect_ubgl(const void* eqpTemplate, int32_t* outNativeGlMax) {
    if (outNativeGlMax) *outNativeGlMax = 0;
    if (!eqpTemplate) return false;
    if (*(const int32_t*)((const uint8_t*)eqpTemplate + g_offEqpTmplType) != (int32_t)g_eqpTypeFirearm) {
        return false;
    }
    /* Must be a firearm with bullets (excludes standalone launchers like RPG / M320) */
    if (template_get_mag_size(eqpTemplate) <= 0) {
        return false;
    }
    int32_t glSz = template_get_gl_size(eqpTemplate);
    const void* projParams = *(const void* const*)((const uint8_t*)eqpTemplate + g_offFirearmTmplProjParams);
    const uint8_t* atkProjList = (const uint8_t*)eqpTemplate + g_offFirearmTmplAtkProj;
    int32_t atkProjCount = *(const int32_t*)(atkProjList + g_offListAtkRefElements);
    if (glSz > 0 || projParams != NULL || atkProjCount > 0) {
        if (outNativeGlMax) *outNativeGlMax = (glSz > 0) ? glSz : 5;
        return true;
    }
    return false;
}

static bool str_contains_ci(const char* haystack, const char* needle) {
    if (!haystack || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    for (const char* p = haystack; *p; ++p) {
        if (_strnicmp(p, needle, nlen) == 0) return true;
    }
    return false;
}

static const char* read_hashed_str(const void* hashedStrAddr) {
    if (!hashedStrAddr || g_offHashedStrPtr < 0) return "";
    const char* s = *(const char* const*)((const uint8_t*)hashedStrAddr + g_offHashedStrPtr);
    return s ? s : "";
}

static bool gear_is_launcher(GearItemKind kind) {
    return (kind == GEAR_STANDALONE_GL || kind == GEAR_ROCKET);
}

static int gear_max_for_kind(GearItemKind kind) {
    switch (kind) {
        case GEAR_EXPLOSIVE:     return MAX_EXPLOSIVES;
        case GEAR_HANDHELD:      return MAX_HANDHELDS;
        case GEAR_STANDALONE_GL: return MAX_STANDALONE_GL;
        case GEAR_ROCKET:        return MAX_ROCKETS;
        default:                 return 0;
    }
}

static float gear_mob_per_item(GearItemKind kind) {
    switch (kind) {
        case GEAR_EXPLOSIVE:     return g_optMobPerExplosive;
        case GEAR_HANDHELD:      return g_optMobPerHandheld;
        case GEAR_STANDALONE_GL: return g_optMobPerStdGl;
        case GEAR_ROCKET:        return g_optMobPerRocket;
        default:                 return 0.0f;
    }
}

static float gear_conceal_per_item(GearItemKind kind) {
    switch (kind) {
        case GEAR_EXPLOSIVE:     return g_optConcealPerExplosive;
        case GEAR_HANDHELD:      return g_optConcealPerHandheld;
        case GEAR_STANDALONE_GL: return g_optConcealPerStdGl;
        case GEAR_ROCKET:        return g_optConcealPerRocket;
        default:                 return 0.0f;
    }
}

static int64_t gear_slot_enum(int gearIdx) {
    if (gearIdx == 0) return g_slotUtility1;
    if (gearIdx == 1) return g_slotUtility2;
    return g_slotSupport1;
}

static const char* gear_slot_label(int gearIdx) {
    if (gearIdx == 0) return "UtilityPouch1";
    if (gearIdx == 1) return "UtilityPouch2";
    return "SupportGear1";
}

/* Classify an Equipment_Template in UtilityPouch1/2 or SupportGear1 into one of the
 * 4 supported categories (Explosives, Handhelds excluding glowsticks, Standalone GLs,
 * or Rocket Launchers), returning GEAR_NONE for tools / glowsticks / non-consumables. */
static GearItemKind classify_gear_template(const void* eqpTemplate, int32_t* outNativeCount) {
    if (outNativeCount) *outNativeCount = 0;
    if (!eqpTemplate) return GEAR_NONE;

    int32_t eqpType = *(const int32_t*)((const uint8_t*)eqpTemplate + g_offEqpTmplType);
    const char* name = read_hashed_str((const uint8_t*)eqpTemplate + g_offEqpTmplName);
    const char* cat  = read_hashed_str((const uint8_t*)eqpTemplate + g_offEqpTmplCategory);
    uint32_t tmplQty = *(const uint32_t*)((const uint8_t*)eqpTemplate + g_offEqpTmplQuantity);

    if (eqpType == (int32_t)g_eqpTypeExplosive) {
        if (outNativeCount) *outNativeCount = (tmplQty > 0) ? (int32_t)tmplQty : 1;
        return GEAR_EXPLOSIVE;
    }

    if (eqpType == (int32_t)g_eqpTypeGrenade) {
        /* Exclude glowsticks / chemlights */
        if (str_contains_ci(name, "glow") || str_contains_ci(name, "chemlight") ||
            str_contains_ci(name, "chem_light") || str_contains_ci(name, "chemstick") ||
            str_contains_ci(name, "chem_stick")) {
            return GEAR_NONE;
        }
        if (outNativeCount) *outNativeCount = (tmplQty > 0) ? (int32_t)tmplQty : 1;
        return GEAR_HANDHELD;
    }

    if (eqpType == (int32_t)g_eqpTypeFirearm) {
        /* Standalone grenade launchers & rocket launchers: firearm with 0 bullets and projectile ammo */
        if (template_get_mag_size(eqpTemplate) > 0) return GEAR_NONE;
        int32_t projSz = template_get_gl_size(eqpTemplate);
        const void* projParams = *(const void* const*)((const uint8_t*)eqpTemplate + g_offFirearmTmplProjParams);
        const uint8_t* atkProjList = (const uint8_t*)eqpTemplate + g_offFirearmTmplAtkProj;
        int32_t atkProjCount = *(const int32_t*)(atkProjList + g_offListAtkRefElements);
        if (projSz <= 0 && !projParams && atkProjCount <= 0) return GEAR_NONE;

        int32_t nativeCnt = (projSz > 0) ? projSz : ((tmplQty > 0) ? (int32_t)tmplQty : 1);
        if (outNativeCount) *outNativeCount = nativeCnt;

        /* Distinguish Standalone Grenade Launcher vs Rocket Launcher */
        bool looksLikeGl = str_contains_ci(name, "m320") || str_contains_ci(name, "m79") ||
                           str_contains_ci(name, "m203") || str_contains_ci(name, "mgl") ||
                           str_contains_ci(name, "milkor") || str_contains_ci(name, "gp25") ||
                           str_contains_ci(name, "gp-25") || str_contains_ci(name, "gl") ||
                           str_contains_ci(name, "grenade") || str_contains_ci(name, "40mm") ||
                           str_contains_ci(name, "china lake") || str_contains_ci(name, "gm94");
        bool looksLikeRocket = _stricmp(cat, "rpg") == 0 || str_contains_ci(name, "rocket") ||
                               str_contains_ci(name, "rpg") || str_contains_ci(name, "at4") ||
                               str_contains_ci(name, "at-4") || str_contains_ci(name, "law") ||
                               str_contains_ci(name, "carl") || str_contains_ci(name, "gustaf") ||
                               str_contains_ci(name, "gustav") || str_contains_ci(name, "m72") ||
                               str_contains_ci(name, "smaw") || str_contains_ci(name, "javelin") ||
                               str_contains_ci(name, "nlaw") || str_contains_ci(name, "panzer");
        if (looksLikeGl) return GEAR_STANDALONE_GL;
        if (looksLikeRocket) return GEAR_ROCKET;
        return GEAR_STANDALONE_GL;
    }

    return GEAR_NONE;
}

/* --- Per-Trooper Config Table & INI Persistence --- */

static void sanitize_ini_key(const char* name, wchar_t* out, size_t outCap) {
    size_t j = 0;
    if (!name || !name[0]) {
        wcsncpy(out, L"_default", outCap - 1);
        out[outCap - 1] = L'\0';
        return;
    }
    for (size_t i = 0; name[i] != '\0' && j + 1 < outCap; ++i) {
        unsigned char c = (unsigned char)name[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-') {
            out[j++] = (wchar_t)c;
        } else {
            out[j++] = L'_';
        }
    }
    out[j] = L'\0';
}

static TrooperReserveConfig* find_or_create_trooper_cfg(const char* name, bool create) {
    if (!name || !name[0]) return NULL;
    for (int i = 0; i < g_trooperConfigCount; ++i) {
        if (_stricmp(g_trooperConfigs[i].name, name) == 0) {
            return &g_trooperConfigs[i];
        }
    }
    if (!create || g_trooperConfigCount >= MAX_TROOPER_PROFILES) return NULL;
    TrooperReserveConfig* cfg = &g_trooperConfigs[g_trooperConfigCount++];
    memset(cfg, 0, sizeof(*cfg));
    strncpy(cfg->name, name, sizeof(cfg->name) - 1);
    cfg->name[sizeof(cfg->name) - 1] = '\0';
    cfg->primaryMags = -1;
    cfg->primaryShells = -1;
    cfg->secondaryMags = -1;
    cfg->secondaryShells = -1;
    cfg->primaryGl = -1;
    cfg->utility1 = -1;
    cfg->utility2 = -1;
    cfg->support1 = -1;
    return cfg;
}

/* Launchers (Standalone GL & Rocket Launchers) always have 1 round loaded + N reserve.
 * Explosives & Handhelds store total count directly. */
static int get_trooper_gear_ui_count(const char* trooperName, int gearIdx, GearItemKind kind, int nativeTotal) {
    int hi = gear_max_for_kind(kind);
    if (hi <= 0) return nativeTotal;
    TrooperReserveConfig* cfg = find_or_create_trooper_cfg(trooperName, false);
    int val = -1;
    if (cfg) {
        if (gearIdx == 0) val = cfg->utility1;
        else if (gearIdx == 1) val = cfg->utility2;
        else val = cfg->support1;
    }
    if (val < 0) {
        if (gear_is_launcher(kind)) {
            val = (nativeTotal > 1) ? (nativeTotal - 1) : 0;
        } else {
            val = (nativeTotal > 0) ? nativeTotal : 1;
        }
    }
    return clamp_int(val, 0, hi);
}

static int get_trooper_gear_total_count(const char* trooperName, int gearIdx, GearItemKind kind, int nativeTotal) {
    int uiVal = get_trooper_gear_ui_count(trooperName, gearIdx, kind, nativeTotal);
    return gear_is_launcher(kind) ? (1 + uiVal) : uiVal;
}

static int get_trooper_reserve_count(const char* trooperName, bool isPrimary, bool isCyclic) {
    TrooperReserveConfig* cfg = find_or_create_trooper_cfg(trooperName, false);
    if (isCyclic) {
        int val = cfg ? (isPrimary ? cfg->primaryShells : cfg->secondaryShells) : -1;
        if (val < 0) val = g_optDefaultShells;
        return clamp_int(val, 0, MAX_RESERVE_SHELLS);
    }
    if (isPrimary) {
        int val = cfg ? cfg->primaryMags : -1;
        if (val < 0) val = g_optDefaultPrimaryMags;
        return clamp_int(val, 0, MAX_PRIMARY_MAGS);
    } else {
        int val = cfg ? cfg->secondaryMags : -1;
        if (val < 0) val = g_optDefaultSecondaryMags;
        return clamp_int(val, 0, MAX_SECONDARY_MAGS);
    }
}

/* UBGL always has 1 round loaded + N reserve (0..12, default = nativeTotal - 1). */
static int get_trooper_gl_reserve(const char* trooperName, int nativeGlTotal) {
    TrooperReserveConfig* cfg = find_or_create_trooper_cfg(trooperName, false);
    int val = cfg ? cfg->primaryGl : -1;
    if (val < 0) {
        int nat = (nativeGlTotal > 0) ? nativeGlTotal : 5;
        val = (nat > 1) ? (nat - 1) : 0;
    }
    return clamp_int(val, 0, MAX_GL_ROUNDS);
}

static int get_trooper_gl_total(const char* trooperName, int nativeGlTotal) {
    return 1 + get_trooper_gl_reserve(trooperName, nativeGlTotal);
}

static void save_trooper_cfg(const TrooperReserveConfig* cfg) {
    if (!g_iniPath[0] || !cfg || !cfg->name[0]) return;
    wchar_t key[64];
    wchar_t val[128];
    sanitize_ini_key(cfg->name, key, 64);
    _snwprintf(val, 127, L"%d,%d,%d,%d,%d,%d,%d,%d",
               cfg->primaryMags, cfg->primaryShells,
               cfg->secondaryMags, cfg->secondaryShells,
               cfg->primaryGl, cfg->utility1, cfg->utility2, cfg->support1);
    val[127] = L'\0';
    WritePrivateProfileStringW(L"TrooperLoadouts", key, val, g_iniPath);
}

static void load_trooper_cfg_from_ini(const char* trooperName) {
    if (!g_iniPath[0] || !trooperName || !trooperName[0]) return;
    if (find_or_create_trooper_cfg(trooperName, false)) return;
    wchar_t key[64];
    wchar_t buf[128] = {0};
    sanitize_ini_key(trooperName, key, 64);
    DWORD n = GetPrivateProfileStringW(L"TrooperLoadouts", key, L"", buf, 127, g_iniPath);
    if (n == 0) return;
    int pm = -1, ps = -1, sm = -1, ss = -1, gl = -1, u1 = -1, u2 = -1, sg1 = -1;
    int parsed = swscanf(buf, L"%d,%d,%d,%d,%d,%d,%d,%d", &pm, &ps, &sm, &ss, &gl, &u1, &u2, &sg1);
    if (parsed >= 4) {
        TrooperReserveConfig* cfg = find_or_create_trooper_cfg(trooperName, true);
        if (cfg) {
            cfg->primaryMags = (pm >= 0) ? clamp_int(pm, 0, MAX_PRIMARY_MAGS) : -1;
            cfg->primaryShells = (ps >= 0) ? clamp_int(ps, 0, MAX_RESERVE_SHELLS) : -1;
            cfg->secondaryMags = (sm >= 0) ? clamp_int(sm, 0, MAX_SECONDARY_MAGS) : -1;
            cfg->secondaryShells = (ss >= 0) ? clamp_int(ss, 0, MAX_RESERVE_SHELLS) : -1;
            cfg->primaryGl = (parsed >= 5 && gl >= 0) ? clamp_int(gl, 0, MAX_GL_ROUNDS) : -1;
            cfg->utility1  = (parsed >= 6 && u1 >= 0) ? clamp_int(u1, 0, MAX_HANDHELDS) : -1;
            cfg->utility2  = (parsed >= 7 && u2 >= 0) ? clamp_int(u2, 0, MAX_HANDHELDS) : -1;
            cfg->support1  = (parsed >= 8 && sg1 >= 0) ? clamp_int(sg1, 0, MAX_STANDALONE_GL) : -1;
        }
    }
}

/* --- Global Settings Persistence --- */

static float read_ini_float(const wchar_t* key, float defVal, float lo, float hi) {
    wchar_t buf[64] = {0};
    wchar_t defBuf[32];
    _snwprintf(defBuf, 31, L"%.3f", defVal);
    defBuf[31] = L'\0';
    GetPrivateProfileStringW(L"General", key, defBuf, buf, 63, g_iniPath);
    float v = (float)wcstod(buf, NULL);
    return clamp_float(v, lo, hi);
}

static void write_ini_float(const wchar_t* key, float val) {
    wchar_t buf[32];
    _snwprintf(buf, 31, L"%.3f", val);
    buf[31] = L'\0';
    WritePrivateProfileStringW(L"General", key, buf, g_iniPath);
}

static void load_settings(void) {
    if (!g_iniPath[0]) return;
    g_optEnabled = GetPrivateProfileIntW(L"General", L"enabled", 1, g_iniPath) != 0;
    g_optSeparateMags = GetPrivateProfileIntW(L"General", L"separate_mags", 1, g_iniPath) != 0;
    g_optDefaultPrimaryMags = clamp_int((int)GetPrivateProfileIntW(L"General", L"default_primary_mags", 5, g_iniPath), 0, MAX_PRIMARY_MAGS);
    g_optDefaultSecondaryMags = clamp_int((int)GetPrivateProfileIntW(L"General", L"default_secondary_mags", 3, g_iniPath), 0, MAX_SECONDARY_MAGS);
    g_optDefaultShells = clamp_int((int)GetPrivateProfileIntW(L"General", L"default_shells", 16, g_iniPath), 0, MAX_RESERVE_SHELLS);
    g_optShellShiftStep = clamp_int((int)GetPrivateProfileIntW(L"General", L"shell_shift_step", 4, g_iniPath), 2, 12);
    g_optShowHudReserve = GetPrivateProfileIntW(L"General", L"show_hud_reserve", 1, g_iniPath) != 0;
    g_optMobImpact      = GetPrivateProfileIntW(L"General", L"enable_mobility_impact", 0, g_iniPath) != 0;
    g_optConcealImpact  = GetPrivateProfileIntW(L"General", L"enable_concealment_impact", 0, g_iniPath) != 0;

    g_optMobPerPriMag        = read_ini_float(L"mob_per_pri_mag",   1.0f,  0.0f, 5.0f);
    g_optMobPerSecMag        = read_ini_float(L"mob_per_sec_mag",   0.5f,  0.0f, 3.0f);
    g_optMobPerShell         = read_ini_float(L"mob_per_shell",     0.25f, 0.0f, 2.0f);
    g_optMobPerGl            = read_ini_float(L"mob_per_gl",        0.5f,  0.0f, 5.0f);
    g_optMobPerExplosive     = read_ini_float(L"mob_per_explosive", 1.5f,  0.0f, 5.0f);
    g_optMobPerHandheld      = read_ini_float(L"mob_per_handheld",  0.75f, 0.0f, 5.0f);
    g_optMobPerStdGl         = read_ini_float(L"mob_per_std_gl",    0.5f,  0.0f, 5.0f);
    g_optMobPerRocket        = read_ini_float(L"mob_per_rocket",    3.0f,  0.0f, 10.0f);
    g_optConcealPerPriMag    = read_ini_float(L"conceal_per_pri_mag",   0.35f, 0.0f, 2.0f);
    g_optConcealPerSecMag    = read_ini_float(L"conceal_per_sec_mag",   0.15f, 0.0f, 1.5f);
    g_optConcealPerShell     = read_ini_float(L"conceal_per_shell",     0.10f, 0.0f, 1.0f);
    g_optConcealPerGl        = read_ini_float(L"conceal_per_gl",        0.25f, 0.0f, 2.0f);
    g_optConcealPerExplosive = read_ini_float(L"conceal_per_explosive", 0.60f, 0.0f, 3.0f);
    g_optConcealPerHandheld  = read_ini_float(L"conceal_per_handheld",  0.30f, 0.0f, 2.0f);
    g_optConcealPerStdGl     = read_ini_float(L"conceal_per_std_gl",    0.25f, 0.0f, 2.0f);
    g_optConcealPerRocket    = read_ini_float(L"conceal_per_rocket",    1.50f, 0.0f, 5.0f);
}

static void save_settings(void) {
    if (!g_iniPath[0]) return;
    wchar_t numBuf[32];
    g_optDefaultPrimaryMags = clamp_int(g_optDefaultPrimaryMags, 0, MAX_PRIMARY_MAGS);
    g_optDefaultSecondaryMags = clamp_int(g_optDefaultSecondaryMags, 0, MAX_SECONDARY_MAGS);
    g_optDefaultShells = clamp_int(g_optDefaultShells, 0, MAX_RESERVE_SHELLS);
    g_optShellShiftStep = clamp_int(g_optShellShiftStep, 2, 12);

    g_optMobPerPriMag        = clamp_float(g_optMobPerPriMag,        0.0f, 5.0f);
    g_optMobPerSecMag        = clamp_float(g_optMobPerSecMag,        0.0f, 3.0f);
    g_optMobPerShell         = clamp_float(g_optMobPerShell,         0.0f, 2.0f);
    g_optMobPerGl            = clamp_float(g_optMobPerGl,            0.0f, 5.0f);
    g_optMobPerExplosive     = clamp_float(g_optMobPerExplosive,     0.0f, 5.0f);
    g_optMobPerHandheld      = clamp_float(g_optMobPerHandheld,      0.0f, 5.0f);
    g_optMobPerStdGl         = clamp_float(g_optMobPerStdGl,         0.0f, 5.0f);
    g_optMobPerRocket        = clamp_float(g_optMobPerRocket,        0.0f, 10.0f);
    g_optConcealPerPriMag    = clamp_float(g_optConcealPerPriMag,    0.0f, 2.0f);
    g_optConcealPerSecMag    = clamp_float(g_optConcealPerSecMag,    0.0f, 1.5f);
    g_optConcealPerShell     = clamp_float(g_optConcealPerShell,     0.0f, 1.0f);
    g_optConcealPerGl        = clamp_float(g_optConcealPerGl,        0.0f, 2.0f);
    g_optConcealPerExplosive = clamp_float(g_optConcealPerExplosive, 0.0f, 3.0f);
    g_optConcealPerHandheld  = clamp_float(g_optConcealPerHandheld,  0.0f, 2.0f);
    g_optConcealPerStdGl     = clamp_float(g_optConcealPerStdGl,     0.0f, 2.0f);
    g_optConcealPerRocket    = clamp_float(g_optConcealPerRocket,    0.0f, 5.0f);

    WritePrivateProfileStringW(L"General", L"enabled", g_optEnabled ? L"1" : L"0", g_iniPath);
    WritePrivateProfileStringW(L"General", L"separate_mags", g_optSeparateMags ? L"1" : L"0", g_iniPath);

    _snwprintf(numBuf, 31, L"%d", g_optDefaultPrimaryMags); numBuf[31] = L'\0';
    WritePrivateProfileStringW(L"General", L"default_primary_mags", numBuf, g_iniPath);

    _snwprintf(numBuf, 31, L"%d", g_optDefaultSecondaryMags); numBuf[31] = L'\0';
    WritePrivateProfileStringW(L"General", L"default_secondary_mags", numBuf, g_iniPath);

    _snwprintf(numBuf, 31, L"%d", g_optDefaultShells); numBuf[31] = L'\0';
    WritePrivateProfileStringW(L"General", L"default_shells", numBuf, g_iniPath);

    _snwprintf(numBuf, 31, L"%d", g_optShellShiftStep); numBuf[31] = L'\0';
    WritePrivateProfileStringW(L"General", L"shell_shift_step", numBuf, g_iniPath);

    WritePrivateProfileStringW(L"General", L"show_hud_reserve", g_optShowHudReserve ? L"1" : L"0", g_iniPath);
    WritePrivateProfileStringW(L"General", L"enable_mobility_impact", g_optMobImpact ? L"1" : L"0", g_iniPath);
    WritePrivateProfileStringW(L"General", L"enable_concealment_impact", g_optConcealImpact ? L"1" : L"0", g_iniPath);

    write_ini_float(L"mob_per_pri_mag",   g_optMobPerPriMag);
    write_ini_float(L"mob_per_sec_mag",   g_optMobPerSecMag);
    write_ini_float(L"mob_per_shell",     g_optMobPerShell);
    write_ini_float(L"mob_per_gl",        g_optMobPerGl);
    write_ini_float(L"mob_per_explosive", g_optMobPerExplosive);
    write_ini_float(L"mob_per_handheld",  g_optMobPerHandheld);
    write_ini_float(L"mob_per_std_gl",    g_optMobPerStdGl);
    write_ini_float(L"mob_per_rocket",    g_optMobPerRocket);
    write_ini_float(L"conceal_per_pri_mag",   g_optConcealPerPriMag);
    write_ini_float(L"conceal_per_sec_mag",   g_optConcealPerSecMag);
    write_ini_float(L"conceal_per_shell",     g_optConcealPerShell);
    write_ini_float(L"conceal_per_gl",        g_optConcealPerGl);
    write_ini_float(L"conceal_per_explosive", g_optConcealPerExplosive);
    write_ini_float(L"conceal_per_handheld",  g_optConcealPerHandheld);
    write_ini_float(L"conceal_per_std_gl",    g_optConcealPerStdGl);
    write_ini_float(L"conceal_per_rocket",    g_optConcealPerRocket);
}

static void on_option_changed(const DK2ML_Option* option, void* user) {
    (void)option;
    (void)user;
    save_settings();
    g_pendingStatsRefresh = true;
}

typedef enum SliderResetId {
    RESET_ALL_SLIDERS = 0,
    RESET_DEF_PRI_MAGS = 1,
    RESET_DEF_SEC_MAGS = 2,
    RESET_DEF_SHELLS = 3,
    RESET_SHELL_STEP = 4,
    RESET_MOB_PRI_MAG = 5,
    RESET_MOB_SEC_MAG = 6,
    RESET_MOB_SHELL = 7,
    RESET_MOB_UBGL = 8,
    RESET_MOB_EXPLOSIVE = 9,
    RESET_MOB_HANDHELD = 10,
    RESET_MOB_STD_GL = 11,
    RESET_MOB_ROCKET = 12,
    RESET_CONCEAL_PRI_MAG = 13,
    RESET_CONCEAL_SEC_MAG = 14,
    RESET_CONCEAL_SHELL = 15,
    RESET_CONCEAL_UBGL = 16,
    RESET_CONCEAL_EXPLOSIVE = 17,
    RESET_CONCEAL_HANDHELD = 18,
    RESET_CONCEAL_STD_GL = 19,
    RESET_CONCEAL_ROCKET = 20,
} SliderResetId;

static void on_reset_slider_default(const DK2ML_Option* option, void* user) {
    (void)option;
    SliderResetId id = (SliderResetId)(uintptr_t)user;
    switch (id) {
        case RESET_ALL_SLIDERS:
            g_optDefaultPrimaryMags   = 5;
            g_optDefaultSecondaryMags = 3;
            g_optDefaultShells        = 16;
            g_optShellShiftStep       = 4;
            g_optMobPerPriMag         = 1.0f;
            g_optMobPerSecMag         = 0.5f;
            g_optMobPerShell          = 0.25f;
            g_optMobPerGl             = 0.5f;
            g_optMobPerExplosive      = 1.5f;
            g_optMobPerHandheld       = 0.75f;
            g_optMobPerStdGl          = 0.5f;
            g_optMobPerRocket         = 3.0f;
            g_optConcealPerPriMag     = 0.35f;
            g_optConcealPerSecMag     = 0.15f;
            g_optConcealPerShell      = 0.10f;
            g_optConcealPerGl         = 0.25f;
            g_optConcealPerExplosive  = 0.60f;
            g_optConcealPerHandheld   = 0.30f;
            g_optConcealPerStdGl      = 0.25f;
            g_optConcealPerRocket     = 1.50f;
            break;
        case RESET_DEF_PRI_MAGS:      g_optDefaultPrimaryMags   = 5;     break;
        case RESET_DEF_SEC_MAGS:      g_optDefaultSecondaryMags = 3;     break;
        case RESET_DEF_SHELLS:        g_optDefaultShells        = 16;    break;
        case RESET_SHELL_STEP:        g_optShellShiftStep       = 4;     break;
        case RESET_MOB_PRI_MAG:       g_optMobPerPriMag         = 1.0f;  break;
        case RESET_MOB_SEC_MAG:       g_optMobPerSecMag         = 0.5f;  break;
        case RESET_MOB_SHELL:         g_optMobPerShell          = 0.25f; break;
        case RESET_MOB_UBGL:          g_optMobPerGl             = 0.5f;  break;
        case RESET_MOB_EXPLOSIVE:     g_optMobPerExplosive      = 1.5f;  break;
        case RESET_MOB_HANDHELD:      g_optMobPerHandheld       = 0.75f; break;
        case RESET_MOB_STD_GL:        g_optMobPerStdGl          = 0.5f;  break;
        case RESET_MOB_ROCKET:        g_optMobPerRocket         = 3.0f;  break;
        case RESET_CONCEAL_PRI_MAG:   g_optConcealPerPriMag     = 0.35f; break;
        case RESET_CONCEAL_SEC_MAG:   g_optConcealPerSecMag     = 0.15f; break;
        case RESET_CONCEAL_SHELL:     g_optConcealPerShell      = 0.10f; break;
        case RESET_CONCEAL_UBGL:      g_optConcealPerGl         = 0.25f; break;
        case RESET_CONCEAL_EXPLOSIVE: g_optConcealPerExplosive  = 0.60f; break;
        case RESET_CONCEAL_HANDHELD:  g_optConcealPerHandheld   = 0.30f; break;
        case RESET_CONCEAL_STD_GL:    g_optConcealPerStdGl      = 0.25f; break;
        case RESET_CONCEAL_ROCKET:    g_optConcealPerRocket     = 1.50f; break;
    }
    save_settings();
    g_pendingStatsRefresh = true;
}

/* --- Mobility & Concealment Delta Formulas (Per-Mag / Per-Shell / Per-GL Sliders) --- */

static int compute_mobility_delta_for_loadout(bool hasPri, bool priCyclic, int priCount, int priMagSize,
                                              bool hasGl, int nativeGlMax, int glCount,
                                              bool hasSec, bool secCyclic, int secCount, int secMagSize,
                                              const GearItemKind gearKinds[3],
                                              const int gearNative[3],
                                              const int gearCounts[3]) {
    if (!g_optEnabled || !g_optMobImpact) return 0;
    float delta = 0.0f;
    if (hasPri) {
        if (priCyclic) {
            delta -= (float)(priCount - BASELINE_SHELLS) * g_optMobPerShell;
        } else {
            int ms = (priMagSize > 0) ? priMagSize : BASELINE_PRIMARY_REF_MAG;
            float eqMags = (float)(priCount * ms - BASELINE_PRIMARY_ROUNDS) / (float)BASELINE_PRIMARY_REF_MAG;
            delta -= eqMags * g_optMobPerPriMag;
        }
    }
    if (hasGl && nativeGlMax > 0) {
        delta -= (float)(glCount - nativeGlMax) * g_optMobPerGl;
    }
    if (hasSec) {
        if (secCyclic) {
            delta -= (float)(secCount - BASELINE_SHELLS) * g_optMobPerShell;
        } else {
            int ms = (secMagSize > 0) ? secMagSize : BASELINE_SECONDARY_REF_MAG;
            float eqMags = (float)(secCount * ms - BASELINE_SECONDARY_ROUNDS) / (float)BASELINE_SECONDARY_REF_MAG;
            delta -= eqMags * g_optMobPerSecMag;
        }
    }
    if (gearKinds && gearNative && gearCounts) {
        for (int i = 0; i < 3; ++i) {
            if (gearKinds[i] != GEAR_NONE && gearNative[i] > 0) {
                delta -= (float)(gearCounts[i] - gearNative[i]) * gear_mob_per_item(gearKinds[i]);
            }
        }
    }
    return (delta >= 0.0f) ? (int)(delta + 0.5f) : (int)(delta - 0.5f);
}

static float compute_concealment_delta_for_loadout(bool hasPri, bool priCyclic, int priCount, int priMagSize,
                                                   bool hasGl, int nativeGlMax, int glCount,
                                                   bool hasSec, bool secCyclic, int secCount, int secMagSize,
                                                   const GearItemKind gearKinds[3],
                                                   const int gearNative[3],
                                                   const int gearCounts[3]) {
    if (!g_optEnabled || !g_optConcealImpact) return 0.0f;
    float delta = 0.0f;
    if (hasPri) {
        if (priCyclic) {
            delta -= (float)(priCount - BASELINE_SHELLS) * g_optConcealPerShell;
        } else {
            int ms = (priMagSize > 0) ? priMagSize : BASELINE_PRIMARY_REF_MAG;
            float eqMags = (float)(priCount * ms - BASELINE_PRIMARY_ROUNDS) / (float)BASELINE_PRIMARY_REF_MAG;
            delta -= eqMags * g_optConcealPerPriMag;
        }
    }
    if (hasGl && nativeGlMax > 0) {
        delta -= (float)(glCount - nativeGlMax) * g_optConcealPerGl;
    }
    if (hasSec) {
        if (secCyclic) {
            delta -= (float)(secCount - BASELINE_SHELLS) * g_optConcealPerShell;
        } else {
            int ms = (secMagSize > 0) ? secMagSize : BASELINE_SECONDARY_REF_MAG;
            float eqMags = (float)(secCount * ms - BASELINE_SECONDARY_ROUNDS) / (float)BASELINE_SECONDARY_REF_MAG;
            delta -= eqMags * g_optConcealPerSecMag;
        }
    }
    if (gearKinds && gearNative && gearCounts) {
        for (int i = 0; i < 3; ++i) {
            if (gearKinds[i] != GEAR_NONE && gearNative[i] > 0) {
                delta -= (float)(gearCounts[i] - gearNative[i]) * gear_conceal_per_item(gearKinds[i]);
            }
        }
    }
    return delta;
}

/* --- Trooper Name Lookup Helpers --- */

static const char* get_trooper_name_from_roster(const void* rosterTrooper) {
    if (!rosterTrooper) return "";
    return read_static_str48((const uint8_t*)rosterTrooper + g_offTrooperId + g_offHumanIdName);
}

static const char* get_trooper_name_from_entity_id(uint32_t entityId) {
    void* gameClient = g_ppGameClient ? *g_ppGameClient : NULL;
    if (!gameClient || entityId == 0) return "";
    void* hc = pool_lookup(gameClient, entityId, g_ppHumanClientType ? *g_ppHumanClientType : NULL);
    if (!hc) return "";
    return read_static_str48((const uint8_t*)hc + g_offHumanClientHumanId + g_offHumanIdName);
}

/* --- Active In-Mission Firearm Tracking (Direct from Human_Server::m_inventory) --- */

static void apply_gl_count_to_firearm(FirearmAmmoState* st, const char* trooperName) {
    if (!st || !st->hasGl || !st->firearm) return;
    int glTotal = get_trooper_gl_total(trooperName, st->nativeGlMax);
    st->glMax = glTotal;
    st->glApplied = true;

    *(uint16_t*)((uint8_t*)st->firearm + g_offFirearmMagSizeProj) = (uint16_t)glTotal;
    int32_t* pQty = (int32_t*)((uint8_t*)st->firearm + g_offEqpQuantity);
    uint16_t curBullets = qty_get_bullets(*pQty);
    *pQty = qty_pack(curBullets, (uint16_t)glTotal);
}

static void apply_initial_reserve_to_state(FirearmAmmoState* st, const char* trooperName) {
    if (!st) return;
    bool isPrimary = (st->slot == (int32_t)g_slotPrimary);
    if (trooperName && trooperName[0]) {
        load_trooper_cfg_from_ini(trooperName);
        st->trooperNameResolved = true;
    }
    int count = get_trooper_reserve_count(trooperName, isPrimary, st->isCyclic);
    if (st->isCyclic) {
        st->magCount = 0;
        st->reserveRounds = count;
    } else {
        st->magCount = clamp_int(count, 0, MAX_PRIMARY_MAGS);
        st->reserveRounds = st->magCount * st->magSize;
        for (int i = 0; i < st->magCount; ++i) {
            st->magRounds[i] = st->magSize;
            st->magFresh[i] = true;
        }
    }
    if (st->hasGl && !st->hasBeenUsed) {
        apply_gl_count_to_firearm(st, trooperName);
    }
}

static void refresh_human_server_mobility_and_concealment(void* humanServer) {
    if (!humanServer || !g_optEnabled) return;
    /* Do NOT write Inventory_Server::GetMobilityModifiers into Human_Server::m_mobilityModifers:
     * m_mobilityModifers is the additive sprint/buff slot (added on top of GetMobilityModifiers
     * inside Human_Server::GetDefaultMoveSpeed), so writing inventory penalties there doubles
     * gear weight penalties on spawn until sprinting resets it. hook_inv_get_mobility_post
     * already applies our mobility delta live on every GetMobilityModifiers query. */
    if (g_fnHumanUpdateConcealmentCall) {
        g_fnHumanUpdateConcealmentCall(humanServer);
    }
}

static GearSlotState* find_gear_state(const void* equipment) {
    if (!equipment) return NULL;
    for (int i = 0; i < g_gearItemCount; ++i) {
        if (g_gearItems[i].equipment == equipment) {
            return &g_gearItems[i];
        }
    }
    return NULL;
}

static int gear_read_cur_count(const GearSlotState* gs) {
    if (!gs || !gs->equipment) return 0;
    int32_t rawQty = *(const int32_t*)((const uint8_t*)gs->equipment + g_offEqpQuantity);
    if (gs->kind == GEAR_STANDALONE_GL || gs->kind == GEAR_ROCKET) {
        return (int)qty_get_projectiles(rawQty);
    }
    return (int)rawQty;
}

static void apply_initial_gear_count(GearSlotState* gs, const char* trooperName) {
    if (!gs || !gs->equipment) return;
    if (trooperName && trooperName[0]) {
        load_trooper_cfg_from_ini(trooperName);
        gs->trooperNameResolved = true;
    }
    int customTotal = get_trooper_gear_total_count(trooperName, gs->gearIdx, gs->kind, gs->nativeMax);
    gs->customMax = customTotal;
    int32_t* pQty = (int32_t*)((uint8_t*)gs->equipment + g_offEqpQuantity);
    if (gs->kind == GEAR_STANDALONE_GL || gs->kind == GEAR_ROCKET) {
        *(uint16_t*)((uint8_t*)gs->equipment + g_offFirearmMagSizeProj) = (uint16_t)customTotal;
        uint16_t curBullets = qty_get_bullets(*pQty);
        *pQty = qty_pack(curBullets, (uint16_t)customTotal);
    } else {
        *pQty = (int32_t)customTotal;
    }
}

static void refresh_unused_firearms_for_trooper(const char* trooperName) {
    if (!trooperName || !trooperName[0]) return;
    void* gameServer = g_ppGameServer ? *g_ppGameServer : NULL;
    for (int i = 0; i < g_firearmCount; ++i) {
        FirearmAmmoState* st = &g_firearms[i];
        if (st->hasBeenUsed) continue;
        const char* curName = get_trooper_name_from_entity_id(st->ownerId);
        if (curName[0] && _stricmp(curName, trooperName) == 0) {
            apply_initial_reserve_to_state(st, curName);
            if (gameServer) {
                void* h = pool_lookup(gameServer, st->ownerId, g_ppHumanServerType ? *g_ppHumanServerType : NULL);
                if (h) refresh_human_server_mobility_and_concealment(h);
            }
        }
    }
    for (int i = 0; i < g_gearItemCount; ++i) {
        GearSlotState* gs = &g_gearItems[i];
        if (gs->hasBeenUsed) continue;
        const char* curName = get_trooper_name_from_entity_id(gs->ownerId);
        if (curName[0] && _stricmp(curName, trooperName) == 0) {
            apply_initial_gear_count(gs, curName);
            if (gameServer) {
                void* h = pool_lookup(gameServer, gs->ownerId, g_ppHumanServerType ? *g_ppHumanServerType : NULL);
                if (h) refresh_human_server_mobility_and_concealment(h);
            }
        }
    }
}

static void set_trooper_reserve_count(const char* trooperName, bool isPrimary, bool isCyclic, int newVal) {
    TrooperReserveConfig* cfg = find_or_create_trooper_cfg(trooperName, true);
    if (!cfg) return;
    if (isCyclic) {
        int c = clamp_int(newVal, 0, MAX_RESERVE_SHELLS);
        if (isPrimary) cfg->primaryShells = c;
        else cfg->secondaryShells = c;
    } else if (isPrimary) {
        cfg->primaryMags = clamp_int(newVal, 0, MAX_PRIMARY_MAGS);
    } else {
        cfg->secondaryMags = clamp_int(newVal, 0, MAX_SECONDARY_MAGS);
    }
    save_trooper_cfg(cfg);
    refresh_unused_firearms_for_trooper(trooperName);
}

static void set_trooper_gl_count(const char* trooperName, int newVal) {
    TrooperReserveConfig* cfg = find_or_create_trooper_cfg(trooperName, true);
    if (!cfg) return;
    cfg->primaryGl = clamp_int(newVal, 0, MAX_GL_ROUNDS);
    save_trooper_cfg(cfg);
    refresh_unused_firearms_for_trooper(trooperName);
}

static void set_trooper_gear_count(const char* trooperName, int gearIdx, GearItemKind kind, int newVal) {
    int hi = gear_max_for_kind(kind);
    if (hi <= 0) return;
    TrooperReserveConfig* cfg = find_or_create_trooper_cfg(trooperName, true);
    if (!cfg) return;
    int c = clamp_int(newVal, 0, hi);
    if (gearIdx == 0) cfg->utility1 = c;
    else if (gearIdx == 1) cfg->utility2 = c;
    else cfg->support1 = c;
    save_trooper_cfg(cfg);
    refresh_unused_firearms_for_trooper(trooperName);
}

static void clear_active_firearms(void) {
    memset(g_firearms, 0, sizeof(g_firearms));
    g_firearmCount = 0;
    memset(g_gearItems, 0, sizeof(g_gearItems));
    g_gearItemCount = 0;
}

static FirearmAmmoState* find_firearm_state(const void* firearm) {
    if (!firearm) return NULL;
    for (int i = 0; i < g_firearmCount; ++i) {
        if (g_firearms[i].firearm == firearm) {
            return &g_firearms[i];
        }
    }
    return NULL;
}

static FirearmAmmoState* register_firearm_for_human(void* humanServer, void* firearm, uint32_t ownerId, int32_t slot) {
    if (!firearm || ownerId == 0) return NULL;

    FirearmAmmoState* existing = find_firearm_state(firearm);
    if (existing) {
        if (!existing->trooperNameResolved && !existing->hasBeenUsed) {
            const char* name = get_trooper_name_from_entity_id(ownerId);
            if (name[0]) {
                apply_initial_reserve_to_state(existing, name);
                /* Now that trooperName is known, push their customized mobility &
                 * concealment deltas onto Human_Server immediately! */
                refresh_human_server_mobility_and_concealment(humanServer);
            }
        }
        return existing;
    }

    const void* tmpl = *(const void* const*)((const uint8_t*)firearm + g_offEqpTemplate);
    if (!tmpl || *(const int32_t*)((const uint8_t*)tmpl + g_offEqpTmplType) != (int32_t)g_eqpTypeFirearm) {
        return NULL;
    }

    int32_t magSize = (int32_t)(*(const uint16_t*)((const uint8_t*)firearm + g_offFirearmMagSize));
    if (magSize <= 0) magSize = template_get_mag_size(tmpl);
    if (magSize <= 0) return NULL; /* exclude pure projectile launchers (RPG/M320 standalone) */

    if (g_firearmCount >= MAX_ACTIVE_FIREARMS) return NULL;

    bool isCyclic = template_is_cyclic_reload(firearm) || template_is_cyclic_reload(tmpl);
    bool closedBolt = (*(const uint8_t*)((const uint8_t*)firearm + g_offFirearmClosedBolt)) != 0;

    int32_t nativeGl = (int32_t)(*(const uint16_t*)((const uint8_t*)firearm + g_offFirearmMagSizeProj));
    int32_t tmplGl = 0;
    bool tmplHasGl = template_detect_ubgl(tmpl, &tmplGl);
    if (nativeGl <= 0) nativeGl = tmplGl;
    bool hasGl = (slot == (int32_t)g_slotPrimary) && (nativeGl > 0 || tmplHasGl);
    if (hasGl && nativeGl <= 0) nativeGl = 5;

    int32_t rawQty = *(const int32_t*)((const uint8_t*)firearm + g_offEqpQuantity);

    FirearmAmmoState* st = &g_firearms[g_firearmCount++];
    memset(st, 0, sizeof(*st));
    st->firearm = firearm;
    st->ownerId = ownerId;
    st->slot = slot;
    st->isCyclic = isCyclic;
    st->closedBolt = closedBolt;
    st->magSize = magSize;
    st->hasGl = hasGl;
    st->nativeGlMax = nativeGl;
    st->glMax = nativeGl;
    st->prevBullets = (int32_t)qty_get_bullets(rawQty);
    st->prevState = *(const int32_t*)((const uint8_t*)firearm + g_offEqpState);
    st->bulletsAtReloadStart = st->prevBullets;

    const char* trooperName = get_trooper_name_from_entity_id(ownerId);
    apply_initial_reserve_to_state(st, trooperName);
    if (st->trooperNameResolved) {
        refresh_human_server_mobility_and_concealment(humanServer);
    }

    if (!g_loggedFirstFirearm) {
        g_loggedFirstFirearm = true;
        g_api->Log("Tracked friendly firearm (owner=%u '%s', slot=%d, cyclic=%d, closedBolt=%d, magSize=%d, gl=%d/%d, mags=%d, rounds=%d)",
                   ownerId, trooperName[0] ? trooperName : "<pending>", slot,
                   isCyclic ? 1 : 0, closedBolt ? 1 : 0, magSize,
                   hasGl ? st->glMax : 0, nativeGl, st->magCount, st->reserveRounds);
    }
    return st;
}

static GearSlotState* register_gear_for_human(void* humanServer, void* equipment, uint32_t ownerId, int gearIdx) {
    if (!equipment || ownerId == 0 || gearIdx < 0 || gearIdx > 2) return NULL;

    GearSlotState* existing = find_gear_state(equipment);
    if (existing) {
        if (!existing->hasBeenUsed) {
            int cur = gear_read_cur_count(existing);
            if (existing->trooperNameResolved && cur < existing->customMax) {
                existing->hasBeenUsed = true;
            } else if (!existing->trooperNameResolved) {
                const char* name = get_trooper_name_from_entity_id(ownerId);
                if (name[0]) {
                    apply_initial_gear_count(existing, name);
                    refresh_human_server_mobility_and_concealment(humanServer);
                }
            }
        }
        return existing;
    }

    const void* tmpl = *(const void* const*)((const uint8_t*)equipment + g_offEqpTemplate);
    int32_t nativeMax = 0;
    GearItemKind kind = classify_gear_template(tmpl, &nativeMax);
    if (kind == GEAR_NONE || nativeMax <= 0) return NULL;
    if (g_gearItemCount >= MAX_ACTIVE_GEAR) return NULL;

    GearSlotState* gs = &g_gearItems[g_gearItemCount++];
    memset(gs, 0, sizeof(*gs));
    gs->equipment = equipment;
    gs->ownerId = ownerId;
    gs->slot = (int32_t)gear_slot_enum(gearIdx);
    gs->gearIdx = gearIdx;
    gs->kind = kind;
    gs->nativeMax = nativeMax;
    gs->customMax = nativeMax;

    const char* trooperName = get_trooper_name_from_entity_id(ownerId);
    apply_initial_gear_count(gs, trooperName);
    if (gs->trooperNameResolved) {
        refresh_human_server_mobility_and_concealment(humanServer);
    }
    return gs;
}

static void ensure_human_firearms_tracked(void* humanServer) {
    if (!humanServer) return;
    int32_t hType = *(const int32_t*)((const uint8_t*)humanServer + g_offHumanServerType);
    if (hType != (int32_t)g_humanTypeGoodGuy) return;

    uint32_t hid = *(const uint32_t*)((const uint8_t*)humanServer + g_offEntityId);
    void** eqpSlots = (void**)((uint8_t*)humanServer + g_offHumanServerInventory + g_offInvEquipment);

    /* Strictly Primary (1) and Secondary (5) ONLY — MOUNTED_GUN (17 / DShK) is never registered */
    if (eqpSlots[g_slotPrimary]) {
        register_firearm_for_human(humanServer, eqpSlots[g_slotPrimary], hid, (int32_t)g_slotPrimary);
    }
    if (eqpSlots[g_slotSecondary]) {
        register_firearm_for_human(humanServer, eqpSlots[g_slotSecondary], hid, (int32_t)g_slotSecondary);
    }
    /* UtilityPouch1, UtilityPouch2, SupportGear1 */
    for (int g = 0; g < 3; ++g) {
        void* eqp = eqpSlots[gear_slot_enum(g)];
        if (eqp) register_gear_for_human(humanServer, eqp, hid, g);
    }
}

static int find_next_mag_index(const FirearmAmmoState* st) {
    if (!st || st->magCount <= 0) return -1;
    for (int i = 0; i < st->magCount; ++i) {
        if (st->magFresh[i] && st->magRounds[i] > 0) return i;
    }
    int bestIdx = -1;
    int bestRounds = 0;
    for (int i = 0; i < st->magCount; ++i) {
        if (st->magRounds[i] > bestRounds) {
            bestRounds = st->magRounds[i];
            bestIdx = i;
        }
    }
    return bestIdx;
}

static void remove_mag_at_ordered(FirearmAmmoState* st, int idx) {
    if (!st || idx < 0 || idx >= st->magCount) return;
    for (int i = idx; i + 1 < st->magCount; ++i) {
        st->magRounds[i] = st->magRounds[i + 1];
        st->magFresh[i] = st->magFresh[i + 1];
    }
    st->magCount--;
}

static bool firearm_can_reload(const FirearmAmmoState* st, int32_t curBullets) {
    if (!st) return true;
    if (st->isCyclic) return st->reserveRounds > 0;
    if (!g_optSeparateMags) return st->reserveRounds > 0;
    int nextIdx = find_next_mag_index(st);
    if (nextIdx < 0) return false;
    int nextRounds = st->magRounds[nextIdx];
    if (nextRounds <= 0) return false;
    if (curBullets <= 0) return true;
    int magInGun = (st->closedBolt && curBullets > 0) ? (curBullets - 1) : curBullets;
    return nextRounds > magInGun;
}

static void recompute_reserve_sum(FirearmAmmoState* st) {
    int sum = 0;
    for (int i = 0; i < st->magCount; ++i) {
        if (st->magRounds[i] > 0) sum += st->magRounds[i];
    }
    st->reserveRounds = sum;
}

static void compute_human_server_loadout_deltas(void* humanServer, int* outMobDelta, float* outConcealDelta) {
    if (outMobDelta) *outMobDelta = 0;
    if (outConcealDelta) *outConcealDelta = 0.0f;
    if (!humanServer || !g_optEnabled) return;

    int32_t hType = *(const int32_t*)((const uint8_t*)humanServer + g_offHumanServerType);
    if (hType != (int32_t)g_humanTypeGoodGuy) return;

    uint32_t hid = *(const uint32_t*)((const uint8_t*)humanServer + g_offEntityId);
    const char* name = get_trooper_name_from_entity_id(hid);
    load_trooper_cfg_from_ini(name);

    void** eqpSlots = (void**)((uint8_t*)humanServer + g_offHumanServerInventory + g_offInvEquipment);
    void* pri = eqpSlots[g_slotPrimary];
    void* sec = eqpSlots[g_slotSecondary];

    bool hasPri = false, priCyclic = false, hasGl = false;
    int priCount = 0, priMagSize = 0, nativeGlMax = 0, glCount = 0;
    if (pri) {
        const void* tmpl = *(const void* const*)((const uint8_t*)pri + g_offEqpTemplate);
        int32_t magSz = (int32_t)(*(const uint16_t*)((const uint8_t*)pri + g_offFirearmMagSize));
        if (magSz <= 0 && tmpl) magSz = template_get_mag_size(tmpl);
        if (tmpl && *(const int32_t*)((const uint8_t*)tmpl + g_offEqpTmplType) == (int32_t)g_eqpTypeFirearm && magSz > 0) {
            hasPri = true;
            priMagSize = magSz;
            priCyclic = template_is_cyclic_reload(pri) || template_is_cyclic_reload(tmpl);
            priCount = get_trooper_reserve_count(name, true, priCyclic);
            int32_t glDef = 0;
            if (template_detect_ubgl(tmpl, &glDef)) {
                hasGl = true;
                nativeGlMax = (glDef > 0) ? glDef : 5;
                glCount = get_trooper_gl_total(name, nativeGlMax);
            }
        }
    }

    bool hasSec = false, secCyclic = false;
    int secCount = 0, secMagSize = 0;
    if (sec) {
        const void* tmpl = *(const void* const*)((const uint8_t*)sec + g_offEqpTemplate);
        int32_t magSz = (int32_t)(*(const uint16_t*)((const uint8_t*)sec + g_offFirearmMagSize));
        if (magSz <= 0 && tmpl) magSz = template_get_mag_size(tmpl);
        if (tmpl && *(const int32_t*)((const uint8_t*)tmpl + g_offEqpTmplType) == (int32_t)g_eqpTypeFirearm && magSz > 0) {
            hasSec = true;
            secMagSize = magSz;
            secCyclic = template_is_cyclic_reload(sec) || template_is_cyclic_reload(tmpl);
            secCount = get_trooper_reserve_count(name, false, secCyclic);
        }
    }

    GearItemKind gearKinds[3] = {GEAR_NONE, GEAR_NONE, GEAR_NONE};
    int gearNative[3] = {0, 0, 0};
    int gearCounts[3] = {0, 0, 0};
    for (int g = 0; g < 3; ++g) {
        void* eqp = eqpSlots[gear_slot_enum(g)];
        if (!eqp) continue;
        const void* tmpl = *(const void* const*)((const uint8_t*)eqp + g_offEqpTemplate);
        int32_t nat = 0;
        GearItemKind k = classify_gear_template(tmpl, &nat);
        if (k != GEAR_NONE && nat > 0) {
            gearKinds[g] = k;
            gearNative[g] = nat;
            gearCounts[g] = get_trooper_gear_total_count(name, g, k, nat);
        }
    }

    if (outMobDelta) {
        *outMobDelta = compute_mobility_delta_for_loadout(hasPri, priCyclic, priCount, priMagSize, hasGl, nativeGlMax, glCount, hasSec, secCyclic, secCount, secMagSize, gearKinds, gearNative, gearCounts);
    }
    if (outConcealDelta) {
        *outConcealDelta = compute_concealment_delta_for_loadout(hasPri, priCyclic, priCount, priMagSize, hasGl, nativeGlMax, glCount, hasSec, secCyclic, secCount, secMagSize, gearKinds, gearNative, gearCounts);
    }
}

/* --- Hook: Human_Server::Update (direct registration of friendly Primary & Secondary) --- */

static int hook_human_server_update_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    if (g_optEnabled) {
        void* human = (void*)DK2ML_Arg(regs, 0);
        if (human) ensure_human_firearms_tracked(human);
    }
    return DK2ML_CALL_ORIGINAL;
}

/* --- Hooks: Firearm Reload, Update, IsMagazineFull (Preserving UBGL High-16 Bits!) --- */

static int hook_firearm_is_mag_full_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = g_optEnabled ? DK2ML_Arg(regs, 0) : 0;
    return DK2ML_CALL_ORIGINAL;
}

static void hook_firearm_is_mag_full_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* firearm = (void*)(uintptr_t)regs->scratch[0];
    if (!firearm || !g_optEnabled) return;
    if ((regs->rax & 0xFFu) != 0) return;

    FirearmAmmoState* st = find_firearm_state(firearm);
    if (!st) return;

    int32_t rawQty = *(const int32_t*)((const uint8_t*)firearm + g_offEqpQuantity);
    int32_t curBullets = (int32_t)qty_get_bullets(rawQty);
    if (!firearm_can_reload(st, curBullets)) {
        DK2ML_SetResult(regs, 1);
    }
}

static int hook_firearm_reload_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    if (!g_optEnabled) return DK2ML_CALL_ORIGINAL;
    void* firearm = (void*)DK2ML_Arg(regs, 0);
    if (!firearm) return DK2ML_CALL_ORIGINAL;

    FirearmAmmoState* st = find_firearm_state(firearm);
    if (!st) return DK2ML_CALL_ORIGINAL; /* DShK / enemy / launcher */

    int32_t rawQty = *(const int32_t*)((const uint8_t*)firearm + g_offEqpQuantity);
    int32_t curBullets = (int32_t)qty_get_bullets(rawQty);
    if (!firearm_can_reload(st, curBullets)) {
        return DK2ML_SKIP_ORIGINAL;
    }
    st->bulletsAtReloadStart = curBullets;
    st->reloadConsumed = false;
    st->hasBeenUsed = true;
    return DK2ML_CALL_ORIGINAL;
}

static int hook_firearm_update_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = 0;
    if (!g_optEnabled) return DK2ML_CALL_ORIGINAL;
    void* firearm = (void*)DK2ML_Arg(regs, 0);
    if (!firearm) return DK2ML_CALL_ORIGINAL;

    FirearmAmmoState* st = find_firearm_state(firearm);
    if (!st) return DK2ML_CALL_ORIGINAL;

    int32_t rawQty = *(const int32_t*)((const uint8_t*)firearm + g_offEqpQuantity);
    st->prevBullets = (int32_t)qty_get_bullets(rawQty);
    st->prevState = *(const int32_t*)((const uint8_t*)firearm + g_offEqpState);
    regs->scratch[0] = (uint64_t)(uintptr_t)firearm;
    return DK2ML_CALL_ORIGINAL;
}

static void hook_firearm_update_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* firearm = (void*)(uintptr_t)regs->scratch[0];
    if (!firearm || !g_optEnabled) return;

    FirearmAmmoState* st = find_firearm_state(firearm);
    if (!st) return;

    int32_t* pQty = (int32_t*)((uint8_t*)firearm + g_offEqpQuantity);
    int32_t rawQty = *pQty;
    int32_t newBullets = (int32_t)qty_get_bullets(rawQty);
    uint16_t curProjs = qty_get_projectiles(rawQty);
    int32_t newState = *(const int32_t*)((const uint8_t*)firearm + g_offEqpState);

    if (newBullets < st->prevBullets) {
        st->hasBeenUsed = true;
    }

    if (st->isCyclic) {
        if (newBullets > st->prevBullets) {
            st->hasBeenUsed = true;
            int32_t delta = newBullets - st->prevBullets;
            int32_t take = (delta <= st->reserveRounds) ? delta : st->reserveRounds;
            if (take < 0) take = 0;
            st->reserveRounds -= take;
            *pQty = qty_pack((uint16_t)(st->prevBullets + take), curProjs);
            if (st->reserveRounds <= 0 && newState == (int32_t)g_stateReloading && g_fnFirearmCancelReload) {
                g_fnFirearmCancelReload(firearm);
            }
        }
        return;
    }

    if (st->prevState == (int32_t)g_stateReloading && !st->reloadConsumed && newBullets > st->prevBullets) {
        st->reloadConsumed = true;
        st->hasBeenUsed = true;
        int32_t startBullets = st->prevBullets;
        int32_t finalBullets = newBullets;

        if (g_optSeparateMags) {
            int nextIdx = find_next_mag_index(st);
            if (nextIdx >= 0) {
                int32_t loadedFromMag = st->magRounds[nextIdx];
                remove_mag_at_ordered(st, nextIdx);

                if (st->closedBolt && startBullets > 0) {
                    int32_t returnedMag = startBullets - 1;
                    if (returnedMag > 0 && st->magCount < MAX_PRIMARY_MAGS + 1) {
                        st->magRounds[st->magCount] = returnedMag;
                        st->magFresh[st->magCount] = false;
                        st->magCount++;
                    }
                    finalBullets = loadedFromMag + 1;
                } else {
                    if (startBullets > 0 && st->magCount < MAX_PRIMARY_MAGS + 1) {
                        st->magRounds[st->magCount] = startBullets;
                        st->magFresh[st->magCount] = false;
                        st->magCount++;
                    }
                    finalBullets = loadedFromMag;
                }
                recompute_reserve_sum(st);
            } else {
                finalBullets = startBullets;
            }
        } else {
            int32_t needed = newBullets - startBullets;
            int32_t take = (needed <= st->reserveRounds) ? needed : st->reserveRounds;
            if (take < 0) take = 0;
            st->reserveRounds -= take;
            finalBullets = startBullets + take;
            st->magCount = (st->magSize > 0) ? ((st->reserveRounds + st->magSize - 1) / st->magSize) : 0;
        }

        *pQty = qty_pack((uint16_t)finalBullets, curProjs);

        if (!g_loggedFirstReload) {
            g_loggedFirstReload = true;
            g_api->Log("Reload processed (slot=%d, mode=%s, start=%d, dk2Refill=%d -> final=%d, gl=%u, remMags=%d, remRounds=%d)",
                       st->slot, g_optSeparateMags ? "separate_mags" : "pooled_cod",
                       startBullets, newBullets, finalBullets, (unsigned)curProjs, st->magCount, st->reserveRounds);
        }
    }

    if (newState != (int32_t)g_stateReloading) {
        st->reloadConsumed = false;
    }
}

/* --- Hooks: Mobility & Concealment (In-Mission + Live Loadout Screen) --- */

static int hook_inv_get_mobility_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    if (!g_optEnabled) {
        regs->scratch[0] = 0;
        regs->scratch[1] = 0;
        return DK2ML_CALL_ORIGINAL;
    }
    /* Exact PDB signature: void Inventory_Server::GetMobilityModifiers(sMobilityModifiers& out) const */
    regs->scratch[0] = DK2ML_Arg(regs, 0);
    regs->scratch[1] = DK2ML_Arg(regs, 1);
    return DK2ML_CALL_ORIGINAL;
}

static void hook_inv_get_mobility_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* inv = (void*)(uintptr_t)regs->scratch[0];
    uint8_t* mobOut = (uint8_t*)(uintptr_t)regs->scratch[1];
    if (!inv || !mobOut || !g_optEnabled) return;

    void* human = (uint8_t*)inv - g_offHumanServerInventory;
    int mobDelta = 0;
    compute_human_server_loadout_deltas(human, &mobDelta, NULL);
    if (mobDelta == 0) return;

    int32_t* pMove = (int32_t*)(mobOut + g_offMobModMove);
    int32_t* pTurn = (int32_t*)(mobOut + g_offMobModTurn);
    *pMove += mobDelta;
    *pTurn += mobDelta / 2;

    if (!g_loggedFirstMobility) {
        g_loggedFirstMobility = true;
        g_api->Log("Applied in-mission mobility delta=%+d%% (move=%d%%, turn=%d%%)", mobDelta, *pMove, *pTurn);
    }
}

static int hook_human_update_concealment_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = g_optEnabled ? DK2ML_Arg(regs, 0) : 0;
    return DK2ML_CALL_ORIGINAL;
}

static void hook_human_update_concealment_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* human = (void*)(uintptr_t)regs->scratch[0];
    if (!human || !g_optEnabled) return;

    float concealDelta = 0.0f;
    compute_human_server_loadout_deltas(human, NULL, &concealDelta);
    if (concealDelta == 0.0f) return;

    float* pConceal = (float*)((uint8_t*)human + g_offHumanServerSpecs + g_offHumanSpecsConcealment);
    if (*pConceal > 0.001f || concealDelta < 0.0f) {
        *pConceal = clamp_float(*pConceal + concealDelta, 0.0f, 10.0f);
    }

    if (!g_loggedFirstConceal) {
        g_loggedFirstConceal = true;
        g_api->Log("Applied in-mission concealment delta=%+.2f (result=%.2f)", concealDelta, *pConceal);
    }
}

static bool is_gui_item_visible(const void* item) {
    const void* cur = item;
    int depth = 0;
    while (cur && depth < 32) {
        if (*(const uint8_t*)((const uint8_t*)cur + g_offGuiItemHidden) != 0) {
            return false;
        }
        cur = *(const void* const*)((const uint8_t*)cur + g_offGuiItemParent);
        depth++;
    }
    return item != NULL;
}

static void* get_active_customize_trooper(void) {
    void* gameGui = g_ppGameGUI ? *g_ppGameGUI : NULL;
    if (!gameGui) return NULL;
    void* custScreen = *(void**)((uint8_t*)gameGui + g_offGameGuiCustScreen);
    if (!custScreen || !is_gui_item_visible(custScreen)) return NULL;
    return *(void**)((uint8_t*)gameGui + g_offGameGuiCustSel);
}

static const void* lookup_equipment_template(uint32_t hash, const char* name) {
    void* objLib = g_ppObjectLibrary ? *g_ppObjectLibrary : NULL;
    if (!objLib || !name || !name[0]) return NULL;
    const void* tmpl = NULL;
    if (hash != 0 && g_fnObjLibGetEqpByHash) {
        tmpl = g_fnObjLibGetEqpByHash(objLib, hash);
    }
    if (!tmpl && g_fnObjLibGetEqpByName) {
        tmpl = g_fnObjLibGetEqpByName(objLib, name);
    }
    return tmpl;
}

static void update_customize_weapon_cache(const void* rosterTrooper) {
    if (!rosterTrooper) return;

    const uint8_t* invBase = (const uint8_t*)rosterTrooper + g_offTrooperInventory;
    const uint8_t* priEntry = invBase + (size_t)g_slotPrimary * g_szStaticStr48;
    const uint8_t* secEntry = invBase + (size_t)g_slotSecondary * g_szStaticStr48;
    const char* priName = (const char*)(priEntry + g_offStaticStr48Buf);
    const char* secName = (const char*)(secEntry + g_offStaticStr48Buf);
    uint32_t priHash = *(const uint32_t*)(priEntry + g_offStaticStr48Hash);
    uint32_t secHash = *(const uint32_t*)(secEntry + g_offStaticStr48Hash);

    const char* gearNames[3];
    uint32_t gearHashes[3];
    bool gearChanged = false;
    for (int g = 0; g < 3; ++g) {
        const uint8_t* ge = invBase + (size_t)gear_slot_enum(g) * g_szStaticStr48;
        gearNames[g] = (const char*)(ge + g_offStaticStr48Buf);
        gearHashes[g] = *(const uint32_t*)(ge + g_offStaticStr48Hash);
        if (g_custCache.gear[g].hash != gearHashes[g] ||
            strcmp(g_custCache.gear[g].name, gearNames[g]) != 0) {
            gearChanged = true;
        }
    }

    if (g_custCache.trooperPtr == rosterTrooper &&
        g_custCache.primaryHash == priHash &&
        g_custCache.secondaryHash == secHash &&
        strcmp(g_custCache.primaryName, priName) == 0 &&
        strcmp(g_custCache.secondaryName, secName) == 0 &&
        !gearChanged) {
        return;
    }

    bool newPriValid = false, newPriCyclic = false, newPriHasGl = false;
    int32_t newPriMag = 0, newPriGlMax = 0;
    const void* priTmpl = lookup_equipment_template(priHash, priName);
    if (priTmpl && *(const int32_t*)((const uint8_t*)priTmpl + g_offEqpTmplType) == (int32_t)g_eqpTypeFirearm) {
        newPriMag = template_get_mag_size(priTmpl);
        if (newPriMag > 0) {
            newPriValid = true;
            newPriCyclic = template_is_cyclic_reload(priTmpl);
            newPriHasGl = template_detect_ubgl(priTmpl, &newPriGlMax);
        }
    }

    bool newSecValid = false, newSecCyclic = false;
    int32_t newSecMag = 0;
    const void* secTmpl = lookup_equipment_template(secHash, secName);
    if (secTmpl && *(const int32_t*)((const uint8_t*)secTmpl + g_offEqpTmplType) == (int32_t)g_eqpTypeFirearm) {
        newSecMag = template_get_mag_size(secTmpl);
        if (newSecMag > 0) {
            newSecValid = true;
            newSecCyclic = template_is_cyclic_reload(secTmpl);
        }
    }

    g_custCache.trooperPtr = (void*)rosterTrooper;
    g_custCache.primaryHash = priHash;
    g_custCache.secondaryHash = secHash;
    strncpy(g_custCache.primaryName, priName, sizeof(g_custCache.primaryName) - 1);
    g_custCache.primaryName[sizeof(g_custCache.primaryName) - 1] = '\0';
    strncpy(g_custCache.secondaryName, secName, sizeof(g_custCache.secondaryName) - 1);
    g_custCache.secondaryName[sizeof(g_custCache.secondaryName) - 1] = '\0';
    g_custCache.primaryValid = newPriValid;
    g_custCache.primaryCyclic = newPriCyclic;
    g_custCache.primaryMagSize = newPriMag;
    g_custCache.primaryHasGl = newPriHasGl;
    g_custCache.primaryNativeGlMax = newPriGlMax;
    g_custCache.secondaryValid = newSecValid;
    g_custCache.secondaryCyclic = newSecCyclic;
    g_custCache.secondaryMagSize = newSecMag;

    for (int g = 0; g < 3; ++g) {
        g_custCache.gear[g].hash = gearHashes[g];
        strncpy(g_custCache.gear[g].name, gearNames[g], sizeof(g_custCache.gear[g].name) - 1);
        g_custCache.gear[g].name[sizeof(g_custCache.gear[g].name) - 1] = '\0';
        const void* gt = lookup_equipment_template(gearHashes[g], gearNames[g]);
        int32_t nat = 0;
        g_custCache.gear[g].kind = classify_gear_template(gt, &nat);
        g_custCache.gear[g].nativeCount = nat;
    }

    if (g_custDetectLogCount < 12) {
        g_custDetectLogCount++;
        g_api->Log("Customize loadout detected: trooper='%s' pri='%s'(gl=%d/%d) sec='%s' up1='%s'(k=%d/%d) up2='%s'(k=%d/%d) sg1='%s'(k=%d/%d)",
                   get_trooper_name_from_roster(rosterTrooper),
                   priName[0] ? priName : "<empty>", newPriHasGl ? 1 : 0, newPriGlMax,
                   secName[0] ? secName : "<empty>",
                   gearNames[0][0] ? gearNames[0] : "<empty>", (int)g_custCache.gear[0].kind, g_custCache.gear[0].nativeCount,
                   gearNames[1][0] ? gearNames[1] : "<empty>", (int)g_custCache.gear[1].kind, g_custCache.gear[1].nativeCount,
                   gearNames[2][0] ? gearNames[2] : "<empty>", (int)g_custCache.gear[2].kind, g_custCache.gear[2].nativeCount);
    }
}

static void compute_customize_trooper_deltas(const void* rosterTrooper, int* outMobDelta, float* outConcealDelta) {
    if (outMobDelta) *outMobDelta = 0;
    if (outConcealDelta) *outConcealDelta = 0.0f;
    if (!rosterTrooper || !g_optEnabled) return;

    update_customize_weapon_cache(rosterTrooper);

    const char* name = get_trooper_name_from_roster(rosterTrooper);
    load_trooper_cfg_from_ini(name);

    bool hasPri = g_custCache.primaryValid;
    bool priCyclic = hasPri && g_custCache.primaryCyclic;
    int priCount = hasPri ? get_trooper_reserve_count(name, true, priCyclic) : 0;

    bool hasGl = hasPri && g_custCache.primaryHasGl;
    int nativeGlMax = hasGl ? g_custCache.primaryNativeGlMax : 0;
    int glCount = hasGl ? get_trooper_gl_total(name, nativeGlMax) : 0;

    bool hasSec = g_custCache.secondaryValid;
    bool secCyclic = hasSec && g_custCache.secondaryCyclic;
    int secCount = hasSec ? get_trooper_reserve_count(name, false, secCyclic) : 0;

    GearItemKind gearKinds[3] = {GEAR_NONE, GEAR_NONE, GEAR_NONE};
    int gearNative[3] = {0, 0, 0};
    int gearCounts[3] = {0, 0, 0};
    for (int g = 0; g < 3; ++g) {
        if (g_custCache.gear[g].kind != GEAR_NONE && g_custCache.gear[g].nativeCount > 0) {
            gearKinds[g] = g_custCache.gear[g].kind;
            gearNative[g] = g_custCache.gear[g].nativeCount;
            gearCounts[g] = get_trooper_gear_total_count(name, g, gearKinds[g], gearNative[g]);
        }
    }

    if (outMobDelta) {
        *outMobDelta = compute_mobility_delta_for_loadout(hasPri, priCyclic, priCount, g_custCache.primaryMagSize, hasGl, nativeGlMax, glCount, hasSec, secCyclic, secCount, g_custCache.secondaryMagSize, gearKinds, gearNative, gearCounts);
    }
    if (outConcealDelta) {
        *outConcealDelta = compute_concealment_delta_for_loadout(hasPri, priCyclic, priCount, g_custCache.primaryMagSize, hasGl, nativeGlMax, glCount, hasSec, secCyclic, secCount, g_custCache.secondaryMagSize, gearKinds, gearNative, gearCounts);
    }
}

static int hook_eqp_get_total_mobility_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = g_optEnabled ? (uint64_t)(uintptr_t)get_active_customize_trooper() : 0;
    return DK2ML_CALL_ORIGINAL;
}

static void hook_eqp_get_total_mobility_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    g_mobHookCalls++;
    void* tr = (void*)(uintptr_t)regs->scratch[0];
    if (!tr || !g_optEnabled) return;

    int mobDelta = 0;
    compute_customize_trooper_deltas(tr, &mobDelta, NULL);

    /* Exact PDB return type: int EquipmentHelpers::GetTotalMobilityPercent(...) -> RAX */
    int32_t rawInt = (int32_t)(regs->rax & 0xFFFFFFFFu);

    if (!g_loggedCustMob) {
        g_loggedCustMob = true;
        g_api->Log("Customize GetTotalMobilityPercent observed (rax=%d%%, delta=%+d%%)", rawInt, mobDelta);
    }

    if (mobDelta == 0) return;

    int32_t adj = clamp_int(rawInt + mobDelta, 1, 200);
    DK2ML_SetResult(regs, (uint64_t)(uint32_t)adj);

    if (!g_loggedCustMobApplied) {
        g_loggedCustMobApplied = true;
        g_api->Log("Customize Mobility bar updated: %d%% -> %d%% (delta=%+d%%)", rawInt, adj, mobDelta);
    }
}

static int hook_eqp_workout_concealment_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = g_optEnabled ? (uint64_t)(uintptr_t)get_active_customize_trooper() : 0;
    return DK2ML_CALL_ORIGINAL;
}

static void hook_eqp_workout_concealment_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* tr = (void*)(uintptr_t)regs->scratch[0];
    if (!tr || !g_optEnabled) return;

    float concealDelta = 0.0f;
    compute_customize_trooper_deltas(tr, NULL, &concealDelta);

    /* Exact PDB return type: float EquipmentHelpers::WorkOutConcealmentFactor(...) -> XMM0 */
    float cur = DK2ML_ResultFloat(regs);
    if (!g_loggedCustConceal) {
        g_loggedCustConceal = true;
        g_api->Log("Customize WorkOutConcealmentFactor observed (xmm0=%.3f, delta=%+.3f)", cur, concealDelta);
    }
    if (concealDelta == 0.0f || !isfinite(cur)) return;

    /* Preserve overt units (cur == 0.0f) when removing mags; shift covert/suspicious units freely */
    if (cur > 0.001f || concealDelta < 0.0f) {
        float adj = clamp_float(cur + concealDelta, 0.0f, 10.0f);
        DK2ML_SetResultFloat(regs, adj);
        if (!g_loggedCustConcealApplied) {
            g_loggedCustConcealApplied = true;
            g_api->Log("Customize Concealment bar updated: %.2f -> %.2f (delta=%+.2f)", cur, adj, concealDelta);
        }
    }
}

static void trigger_customize_stats_refresh(const void* rosterTrooper) {
    if (g_inRefreshStats) return;
    void* gameGui = g_ppGameGUI ? *g_ppGameGUI : NULL;
    if (!gameGui) return;
    g_inRefreshStats = true;

    uint32_t before = g_mobHookCalls;
    if (g_fnCustomizeOnEventCall) {
        uint8_t zeroParams[64];
        memset(zeroParams, 0, sizeof(zeroParams));
        g_fnCustomizeOnEventCall(gameGui, (uint32_t)g_guiEvHoverListEnd, zeroParams);
    }

    bool usedFallback = false;
    if (g_mobHookCalls == before && g_fnCustomizeOnTrooperSelectedCall && rosterTrooper) {
        g_fnCustomizeOnTrooperSelectedCall(gameGui, rosterTrooper);
        usedFallback = true;
    }

    if (!g_loggedStatsRefreshMethod) {
        g_loggedStatsRefreshMethod = true;
        g_api->Log("Live stats refresh triggered (method=%s, mobCallsDelta=%u)",
                   usedFallback ? "Customize_OnTrooperSelected" : "Customize_OnEvent(HOVER_END)",
                   g_mobHookCalls - before);
    }

    g_inRefreshStats = false;
}

static int hook_customize_on_paste_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = DK2ML_Arg(regs, 0);
    return DK2ML_CALL_ORIGINAL;
}

static void hook_customize_on_paste_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* gameGui = (void*)(uintptr_t)regs->scratch[0];
    if (!gameGui || !g_optEnabled) return;

    void* dstTr = *(void**)((uint8_t*)gameGui + g_offGameGuiCustSel);
    void* srcTr = *(void**)((uint8_t*)gameGui + g_offGameGuiCustCopied);
    if (!dstTr || !srcTr || dstTr == srcTr) return;

    const char* srcName = get_trooper_name_from_roster(srcTr);
    const char* dstName = get_trooper_name_from_roster(dstTr);
    if (!srcName[0] || !dstName[0]) return;

    load_trooper_cfg_from_ini(srcName);
    TrooperReserveConfig* srcCfg = find_or_create_trooper_cfg(srcName, false);
    if (!srcCfg) return;

    TrooperReserveConfig* dstCfg = find_or_create_trooper_cfg(dstName, true);
    if (dstCfg) {
        dstCfg->primaryMags = srcCfg->primaryMags;
        dstCfg->primaryShells = srcCfg->primaryShells;
        dstCfg->secondaryMags = srcCfg->secondaryMags;
        dstCfg->secondaryShells = srcCfg->secondaryShells;
        dstCfg->primaryGl = srcCfg->primaryGl;
        dstCfg->utility1 = srcCfg->utility1;
        dstCfg->utility2 = srcCfg->utility2;
        dstCfg->support1 = srcCfg->support1;
        save_trooper_cfg(dstCfg);
        refresh_unused_firearms_for_trooper(dstName);
        trigger_customize_stats_refresh(dstTr);
    }
}

/* --- Hook: GameGUI::OpenWaypointMenu (Update Radial Action Wheel Counters X/Y) --- */

static const char* read_static_text_str(const void* staticText) {
    if (!staticText || g_offStaticTextText < 0) return "";
    const char* s = *(const char* const*)((const uint8_t*)staticText + g_offStaticTextText);
    return s ? s : "";
}

static int hook_open_waypoint_menu_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    if (!g_optEnabled) {
        regs->scratch[0] = 0;
        regs->scratch[1] = 0;
        return DK2ML_CALL_ORIGINAL;
    }
    /* Exact PDB signature: void GameGUI::OpenWaypointMenu(const ActionWP_Client* wp, eOpenWaypointsType) */
    regs->scratch[0] = DK2ML_Arg(regs, 0);
    regs->scratch[1] = DK2ML_Arg(regs, 1);
    return DK2ML_CALL_ORIGINAL;
}

static bool button_matches_action_type(const void* btnItem, int32_t expectedAction) {
    if (!btnItem || g_szItemEventProps == 0) return false;
    uint32_t btnUserId = *(const uint32_t*)((const uint8_t*)btnItem + g_offGuiItemUserData + g_offGuiUserDataId);
    if (btnUserId == (uint32_t)expectedAction) return true;
    const uint8_t* evProp = (const uint8_t*)btnItem + g_offGuiItemEventProps + (size_t)g_guiEventClick * g_szItemEventProps;
    const uint8_t* listBase = evProp + g_offEventPropsActions;
    int32_t count = *(const int32_t*)(listBase + g_offListActionElements);
    void* const* actions = *(void* const* const*)(listBase + g_offListActionPtr);
    if (!actions || count <= 0 || count > 32) return false;
    for (int32_t i = 0; i < count; ++i) {
        const uint8_t* act = (const uint8_t*)actions[i];
        if (!act) continue;
        int32_t ip1 = *(const int32_t*)(act + g_offGuiActionEventParams + g_offEventParamsI1);
        if (ip1 == expectedAction) return true;
    }
    return false;
}

static int32_t gear_kind_action_type(GearItemKind kind) {
    switch (kind) {
        case GEAR_EXPLOSIVE:     return (int32_t)g_actionPlantExplosives;
        case GEAR_HANDHELD:      return (int32_t)g_actionThrowGrenade;
        case GEAR_STANDALONE_GL: return (int32_t)g_actionGrenadeLauncher;
        case GEAR_ROCKET:        return (int32_t)g_actionRocketLauncher;
        default:                 return -1;
    }
}

static void patch_waypoint_menu_button_for_item(void* const* btns, bool* btnClaimed, int nBtns,
                                                int32_t expectedAction, int curVal, int nativeMax, int customMax,
                                                uint32_t ownerId) {
    if (customMax == nativeMax) return;
    char expectedVanilla[24];
    char newText[24];
    snprintf(expectedVanilla, sizeof(expectedVanilla), "%d/%d", curVal, nativeMax);
    snprintf(newText, sizeof(newText), "%d/%d", curVal, customMax);

    /* Pass 1: exact text match (curVal/nativeMax) + action type match */
    for (int i = 0; i < nBtns; ++i) {
        if (!btns[i] || btnClaimed[i]) continue;
        void* qtyItem = g_api->GuiFind(btns[i], "#quantity");
        if (!qtyItem || !is_gui_item_visible(qtyItem)) continue;
        const char* curTxt = read_static_text_str(qtyItem);
        if (strcmp(curTxt, expectedVanilla) == 0 && button_matches_action_type(btns[i], expectedAction)) {
            g_fnStaticTextChangeText(qtyItem, newText);
            btnClaimed[i] = true;
            if (!g_loggedGlWheel) {
                g_loggedGlWheel = true;
                g_api->Log("Updated radial wheel counter (trooper=%u, old='%s' -> '%s')", ownerId, curTxt, newText);
            }
            return;
        }
    }

    /* Pass 2: exact text match (curVal/nativeMax) on any unclaimed visible #quantity button */
    for (int i = 0; i < nBtns; ++i) {
        if (!btns[i] || btnClaimed[i]) continue;
        void* qtyItem = g_api->GuiFind(btns[i], "#quantity");
        if (!qtyItem || !is_gui_item_visible(qtyItem)) continue;
        const char* curTxt = read_static_text_str(qtyItem);
        if (strcmp(curTxt, expectedVanilla) == 0) {
            g_fnStaticTextChangeText(qtyItem, newText);
            btnClaimed[i] = true;
            if (!g_loggedGlWheel) {
                g_loggedGlWheel = true;
                g_api->Log("Updated radial wheel counter (trooper=%u, old='%s' -> '%s')", ownerId, curTxt, newText);
            }
            return;
        }
    }
}

static void hook_open_waypoint_menu_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* gameGui = (void*)(uintptr_t)regs->scratch[0];
    const void* wp = (const void*)(uintptr_t)regs->scratch[1];
    if (!gameGui || !g_optEnabled || !g_fnStaticTextChangeText) return;

    void* wpMenu = *(void**)((uint8_t*)gameGui + g_offGameGuiWaypointMenu);
    if (!wpMenu) return;

    uint32_t ownerId = 0;
    if (wp) {
        ownerId = *(const uint32_t*)((const uint8_t*)wp + g_offActionWpAction + g_offActionWpOwnerId);
    }
    if (ownerId == 0) {
        ownerId = *(const uint32_t*)((const uint8_t*)wpMenu + g_offGuiItemUserData + g_offGuiUserDataId);
    }
    if (ownerId == 0) return;

    void* gameServer = g_ppGameServer ? *g_ppGameServer : NULL;
    if (!gameServer) return;
    void* human = pool_lookup(gameServer, ownerId, g_ppHumanServerType ? *g_ppHumanServerType : NULL);
    if (!human) return;

    ensure_human_firearms_tracked(human);
    void* menuParent = g_api->GuiFind(wpMenu, "#menu_parent");
    if (!menuParent) return;

    void* btns[32];
    bool btnClaimed[32];
    memset(btnClaimed, 0, sizeof(btnClaimed));
    int nBtns = g_api->GuiChildren(menuParent, btns, 32);
    if (nBtns > 32) nBtns = 32;
    if (nBtns <= 0) return;

    void** eqpSlots = (void**)((uint8_t*)human + g_offHumanServerInventory + g_offInvEquipment);

    /* 1. Primary UBGL */
    if (eqpSlots[g_slotPrimary]) {
        FirearmAmmoState* st = find_firearm_state(eqpSlots[g_slotPrimary]);
        if (st && st->hasGl) {
            int32_t rawQty = *(const int32_t*)((const uint8_t*)st->firearm + g_offEqpQuantity);
            int curGl = (int)qty_get_projectiles(rawQty);
            patch_waypoint_menu_button_for_item(btns, btnClaimed, nBtns,
                                                (int32_t)g_actionGrenadeLauncher,
                                                curGl, st->nativeGlMax, st->glMax, ownerId);
        }
    }

    /* 2. UtilityPouch1, UtilityPouch2, SupportGear1 */
    for (int g = 0; g < 3; ++g) {
        void* eqp = eqpSlots[gear_slot_enum(g)];
        if (!eqp) continue;
        GearSlotState* gs = find_gear_state(eqp);
        if (!gs) continue;
        int curVal = gear_read_cur_count(gs);
        patch_waypoint_menu_button_for_item(btns, btnClaimed, nBtns,
                                            gear_kind_action_type(gs->kind),
                                            curVal, gs->nativeMax, gs->customMax, ownerId);
    }
}

/* --- Hooks: Deployment & In-Mission Human Tooltip Card (HUD_Human_Tooltip Utility Counts) --- */

typedef struct TooltipUtilEntry {
    bool isCustom;
    int count;
} TooltipUtilEntry;

/* Collect the ordered utility icons that DK2 places into #Inv_Utility0..3:
 *   1. Primary UBGL (if primary has UBGL)
 *   2. UtilityPouch1 (if equipped)
 *   3. UtilityPouch2 (if equipped)
 *   4. SupportGear1  (if equipped and has a consumable quantity / launcher) */
static int collect_tooltip_utility_entries(void* gameGui, const char* trooperName, TooltipUtilEntry out[4]) {
    if (!trooperName || !trooperName[0] || !out) return 0;

    /* Path A: Deployed / active in-mission trooper (live remaining counts!) */
    void* gameServer = g_ppGameServer ? *g_ppGameServer : NULL;
    void* activeHuman = NULL;
    if (gameServer) {
        for (int i = 0; i < g_firearmCount && !activeHuman; ++i) {
            const char* name = get_trooper_name_from_entity_id(g_firearms[i].ownerId);
            if (name[0] && _stricmp(name, trooperName) == 0) {
                activeHuman = pool_lookup(gameServer, g_firearms[i].ownerId, g_ppHumanServerType ? *g_ppHumanServerType : NULL);
            }
        }
        for (int i = 0; i < g_gearItemCount && !activeHuman; ++i) {
            const char* name = get_trooper_name_from_entity_id(g_gearItems[i].ownerId);
            if (name[0] && _stricmp(name, trooperName) == 0) {
                activeHuman = pool_lookup(gameServer, g_gearItems[i].ownerId, g_ppHumanServerType ? *g_ppHumanServerType : NULL);
            }
        }
    }

    if (activeHuman) {
        ensure_human_firearms_tracked(activeHuman);
        void** eqpSlots = (void**)((uint8_t*)activeHuman + g_offHumanServerInventory + g_offInvEquipment);
        int n = 0;
        if (eqpSlots[g_slotPrimary]) {
            FirearmAmmoState* st = find_firearm_state(eqpSlots[g_slotPrimary]);
            if (st && st->hasGl && n < 4) {
                int32_t rawQty = *(const int32_t*)((const uint8_t*)st->firearm + g_offEqpQuantity);
                out[n].isCustom = true;
                out[n].count = (int)qty_get_projectiles(rawQty);
                n++;
            }
        }
        for (int g = 0; g < 3 && n < 4; ++g) {
            void* eqp = eqpSlots[gear_slot_enum(g)];
            if (!eqp) continue;
            GearSlotState* gs = find_gear_state(eqp);
            if (gs) {
                out[n].isCustom = true;
                out[n].count = gear_read_cur_count(gs);
                n++;
            } else {
                const void* tmpl = *(const void* const*)((const uint8_t*)eqp + g_offEqpTemplate);
                if (tmpl) {
                    int32_t eqpType = *(const int32_t*)((const uint8_t*)tmpl + g_offEqpTmplType);
                    if (eqpType == (int32_t)g_eqpTypeGrenade || eqpType == (int32_t)g_eqpTypeExplosive) {
                        out[n].isCustom = false;
                        out[n].count = 0;
                        n++;
                    }
                }
            }
        }
        return n;
    }

    /* Path B: Roster trooper hovered on Deployment screen before placing on map */
    if (gameGui && g_fnDeploySlotGetTrooper && g_offGameGuiDeploySlots >= 0) {
        const uint8_t* listBase = (const uint8_t*)gameGui + g_offGameGuiDeploySlots;
        int32_t count = *(const int32_t*)(listBase + g_offListDeploySlotElements);
        void* const* slots = *(void* const* const*)(listBase + g_offListDeploySlotPtr);
        if (slots && count > 0 && count <= 128) {
            for (int32_t i = 0; i < count; ++i) {
                if (!slots[i]) continue;
                const void* tr = g_fnDeploySlotGetTrooper(slots[i]);
                if (!tr) continue;
                const char* rName = get_trooper_name_from_roster(tr);
                if (!rName[0] || _stricmp(rName, trooperName) != 0) continue;

                load_trooper_cfg_from_ini(rName);
                const uint8_t* invBase = (const uint8_t*)tr + g_offTrooperInventory;
                int n = 0;

                const uint8_t* priEntry = invBase + (size_t)g_slotPrimary * g_szStaticStr48;
                const void* priTmpl = lookup_equipment_template(
                    *(const uint32_t*)(priEntry + g_offStaticStr48Hash),
                    (const char*)(priEntry + g_offStaticStr48Buf));
                int32_t nativeGlMax = 0;
                if (template_detect_ubgl(priTmpl, &nativeGlMax) && n < 4) {
                    out[n].isCustom = true;
                    out[n].count = get_trooper_gl_total(rName, nativeGlMax);
                    n++;
                }

                for (int g = 0; g < 3 && n < 4; ++g) {
                    const uint8_t* ge = invBase + (size_t)gear_slot_enum(g) * g_szStaticStr48;
                    const char* gName = (const char*)(ge + g_offStaticStr48Buf);
                    if (!gName[0]) continue;
                    const void* gt = lookup_equipment_template(
                        *(const uint32_t*)(ge + g_offStaticStr48Hash), gName);
                    if (!gt) continue;
                    int32_t nat = 0;
                    GearItemKind k = classify_gear_template(gt, &nat);
                    if (k != GEAR_NONE && nat > 0) {
                        out[n].isCustom = true;
                        out[n].count = get_trooper_gear_total_count(rName, g, k, nat);
                        n++;
                    } else {
                        int32_t eqpType = *(const int32_t*)((const uint8_t*)gt + g_offEqpTmplType);
                        if (eqpType == (int32_t)g_eqpTypeGrenade || eqpType == (int32_t)g_eqpTypeExplosive) {
                            out[n].isCustom = false;
                            out[n].count = 0;
                            n++;
                        }
                    }
                }
                return n;
            }
        }
    }
    return 0;
}

static void patch_human_tooltip_counts(void* gameGui) {
    if (!gameGui || !g_optEnabled || !g_fnStaticTextChangeText) return;
    void* tooltip = *(void**)((uint8_t*)gameGui + g_offGameGuiHumanTooltip);
    if (!tooltip || !is_gui_item_visible(tooltip)) return;

    void* nameItem = g_api->GuiFind(tooltip, "#Name");
    if (!nameItem) return;
    const char* trooperName = read_static_text_str(nameItem);
    if (!trooperName[0]) return;

    TooltipUtilEntry entries[4];
    int nEntries = collect_tooltip_utility_entries(gameGui, trooperName, entries);
    if (nEntries <= 0) return;

    static const char* kUtilNames[4] = { "#Inv_Utility0", "#Inv_Utility1", "#Inv_Utility2", "#Inv_Utility3" };
    for (int i = 0; i < nEntries && i < 4; ++i) {
        if (!entries[i].isCustom) continue;
        void* utilItem = g_api->GuiFind(tooltip, kUtilNames[i]);
        if (!utilItem || !is_gui_item_visible(utilItem)) continue;
        void* qtyItem = g_api->GuiFind(utilItem, "#Quantity");
        if (!qtyItem) continue;

        char buf[16];
        snprintf(buf, sizeof(buf), "%d", entries[i].count);
        const char* curTxt = read_static_text_str(qtyItem);
        if (strcmp(curTxt, buf) != 0) {
            g_fnStaticTextChangeText(qtyItem, buf);
            if (!g_loggedGlTooltip) {
                g_loggedGlTooltip = true;
                g_api->Log("Updated HumanTooltip utility counter (trooper='%s', slot=%s, old='%s' -> '%s')",
                           trooperName, kUtilNames[i], curTxt, buf);
            }
        }
    }
}

static int hook_human_tooltip_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = g_optEnabled ? DK2ML_Arg(regs, 0) : 0;
    return DK2ML_CALL_ORIGINAL;
}

static void hook_human_tooltip_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* gameGui = (void*)(uintptr_t)regs->scratch[0];
    if (gameGui) patch_human_tooltip_counts(gameGui);
}

/* --- Native Black & White Loadout Widget Placement (Inside Weapon Card Bottom-Right) --- */

static void measure_weapon_card_size(const void* weaponCheckbox, float* outW, float* outH) {
    *outW = 340.0f;
    *outH = 160.0f;
    if (!weaponCheckbox) return;

    Vec2i sz = *(const Vec2i*)((const uint8_t*)weaponCheckbox + g_offGuiItemSize);
    if (sz.x >= 80 && sz.y >= 60) {
        *outW = (float)sz.x;
        *outH = (float)sz.y;
        return;
    }

    void* const* btns = (void* const*)((const uint8_t*)weaponCheckbox + g_offCheckboxButtons);
    if (btns && btns[0]) {
        Vec2i bsz = *(const Vec2i*)((const uint8_t*)btns[0] + g_offGuiItemSize);
        if (bsz.x >= 80 && bsz.y >= 60) {
            *outW = (float)bsz.x;
            *outH = (float)bsz.y;
            return;
        }
        const uint8_t* ro0 = (const uint8_t*)btns[0] + g_offButtonRenderObjs;
        Vec2 rsz = *(const Vec2*)(ro0 + g_offRenderObjSize);
        Vec2 rsc = *(const Vec2*)(ro0 + g_offRenderObjScale);
        float sx = (rsc.x > 0.05f && rsc.x < 10.0f) ? rsc.x : 1.0f;
        float sy = (rsc.y > 0.05f && rsc.y < 10.0f) ? rsc.y : 1.0f;
        float w = rsz.x * sx;
        float h = rsz.y * sy;
        if (w >= 80.0f && h >= 60.0f) {
            *outW = w;
            *outH = h;
            return;
        }
    }
}

static void position_widget_in_weapon_card(void* widgetItem, void* weaponCard, bool alignLeft,
                                           bool* loggedFlag, const char* tag) {
    if (!widgetItem || !weaponCard) return;

    void* cardParent = g_api->GuiParent(weaponCard);
    if (!cardParent) return;
    if (g_api->GuiParent(widgetItem) != cardParent) {
        g_api->GuiAddChild(cardParent, widgetItem);
    }

    *(uint32_t*)((uint8_t*)widgetItem + g_offGuiItemAlignFlags) = 0u;

    Vec2 cardCenter = *(const Vec2*)((const uint8_t*)weaponCard + g_offGuiItemLocalOrigin);
    float cardW = 340.0f, cardH = 160.0f;
    measure_weapon_card_size(weaponCard, &cardW, &cardH);

    float targetX = alignLeft
        ? (cardCenter.x - cardW * 0.5f + RAC_WIDGET_W * 0.5f + 12.0f)
        : (cardCenter.x + cardW * 0.5f - RAC_WIDGET_W * 0.5f - 12.0f);
    float targetY = cardCenter.y - cardH * 0.5f + RAC_WIDGET_H * 0.5f + 36.0f;
    g_api->GuiSetOrigin(widgetItem, targetX, targetY);

    if (loggedFlag && !*loggedFlag) {
        *loggedFlag = true;
        g_api->Log("Placed %s reserve control inside weapon card (side=%s, cardCenter=(%.1f,%.1f), cardSize=(%.1f,%.1f) -> widget=(%.1f,%.1f))",
                   tag, alignLeft ? "bottom-left" : "bottom-right", cardCenter.x, cardCenter.y, cardW, cardH, targetX, targetY);
    }
}

static void position_gear_widget_in_card(void* widgetItem, void* gearCard, int gearIdx) {
    if (!widgetItem || !gearCard || gearIdx < 0 || gearIdx > 2) return;

    void* cardParent = g_api->GuiParent(gearCard);
    if (!cardParent) return;
    if (g_api->GuiParent(widgetItem) != cardParent) {
        g_api->GuiAddChild(cardParent, widgetItem);
    }

    *(uint32_t*)((uint8_t*)widgetItem + g_offGuiItemAlignFlags) = 0u;

    Vec2 cardCenter = *(const Vec2*)((const uint8_t*)gearCard + g_offGuiItemLocalOrigin);
    float cardW = 148.0f, cardH = 165.0f;
    measure_weapon_card_size(gearCard, &cardW, &cardH);

    float targetX = cardCenter.x;
    float targetY = cardCenter.y - cardH * 0.5f + RAC_GEAR_WIDGET_H * 0.5f + 30.0f;
    g_api->GuiSetOrigin(widgetItem, targetX, targetY);

    if (!g_loggedGuiAttachGear[gearIdx]) {
        g_loggedGuiAttachGear[gearIdx] = true;
        g_api->Log("Placed %s control inside card (cardCenter=(%.1f,%.1f), cardSize=(%.1f,%.1f) -> widget=(%.1f,%.1f))",
                   gear_slot_label(gearIdx), cardCenter.x, cardCenter.y, cardW, cardH, targetX, targetY);
    }
}

static void refresh_loadout_value_texts(void* tr) {
    if (!tr) return;
    update_customize_weapon_cache(tr);
    const char* name = get_trooper_name_from_roster(tr);
    load_trooper_cfg_from_ini(name);

    bool priCyclic = g_custCache.primaryCyclic;
    bool secCyclic = g_custCache.secondaryCyclic;

    if (g_uiPriVal) {
        int v = get_trooper_reserve_count(name, true, priCyclic);
        char buf[16];
        snprintf(buf, sizeof(buf), priCyclic ? "%dS" : "%d", v);
        if (strcmp(buf, g_lastPriValText) != 0) {
            strncpy(g_lastPriValText, buf, sizeof(g_lastPriValText) - 1);
            g_lastPriValText[sizeof(g_lastPriValText) - 1] = '\0';
            g_api->GuiSetText(g_uiPriVal, buf);
        }
    }
    if (g_uiGlVal && g_custCache.primaryHasGl) {
        int v = get_trooper_gl_reserve(name, g_custCache.primaryNativeGlMax);
        char buf[16];
        snprintf(buf, sizeof(buf), "%dG", v);
        if (strcmp(buf, g_lastGlValText) != 0) {
            strncpy(g_lastGlValText, buf, sizeof(g_lastGlValText) - 1);
            g_lastGlValText[sizeof(g_lastGlValText) - 1] = '\0';
            g_api->GuiSetText(g_uiGlVal, buf);
        }
    }
    if (g_uiSecVal) {
        int v = get_trooper_reserve_count(name, false, secCyclic);
        char buf[16];
        snprintf(buf, sizeof(buf), secCyclic ? "%dS" : "%d", v);
        if (strcmp(buf, g_lastSecValText) != 0) {
            strncpy(g_lastSecValText, buf, sizeof(g_lastSecValText) - 1);
            g_lastSecValText[sizeof(g_lastSecValText) - 1] = '\0';
            g_api->GuiSetText(g_uiSecVal, buf);
        }
    }

    void* gearVals[3] = { g_uiUp1Val, g_uiUp2Val, g_uiSg1Val };
    char* gearLast[3] = { g_lastUp1ValText, g_lastUp2ValText, g_lastSg1ValText };
    for (int g = 0; g < 3; ++g) {
        if (!gearVals[g] || g_custCache.gear[g].kind == GEAR_NONE) continue;
        int v = get_trooper_gear_ui_count(name, g, g_custCache.gear[g].kind, g_custCache.gear[g].nativeCount);
        char buf[16];
        snprintf(buf, sizeof(buf), "%d", v);
        if (strcmp(buf, gearLast[g]) != 0) {
            strncpy(gearLast[g], buf, 15);
            gearLast[g][15] = '\0';
            g_api->GuiSetText(gearVals[g], buf);
        }
    }
}

/* user tags:
 *   0=Sec-, 1=Sec+, 2=Pri-, 3=Pri+, 4=GL-, 5=GL+,
 *   6=UP1-, 7=UP1+, 8=UP2-, 9=UP2+, 10=SG1-, 11=SG1+ */
static void on_reserve_button_click(void* item, float cursorX, float cursorY, void* user) {
    (void)item;
    (void)cursorX;
    (void)cursorY;
    if (!g_optEnabled) return;

    void* tr = get_active_customize_trooper();
    if (!tr) return;
    update_customize_weapon_cache(tr);

    uintptr_t tag = (uintptr_t)user;
    bool isPlus = (tag & 1u) != 0;

    const char* name = get_trooper_name_from_roster(tr);
    load_trooper_cfg_from_ini(name);

    if (tag >= 6u && tag <= 11u) {
        int gearIdx = (int)((tag - 6u) / 2u);
        GearItemKind kind = g_custCache.gear[gearIdx].kind;
        if (kind == GEAR_NONE) return;
        int nativeMax = g_custCache.gear[gearIdx].nativeCount;
        int cur = get_trooper_gear_ui_count(name, gearIdx, kind, nativeMax);
        int next = isPlus ? (cur + 1) : (cur - 1);
        set_trooper_gear_count(name, gearIdx, kind, next);
        refresh_loadout_value_texts(tr);
        trigger_customize_stats_refresh(tr);
        int afterUi = get_trooper_gear_ui_count(name, gearIdx, kind, nativeMax);
        int afterTotal = get_trooper_gear_total_count(name, gearIdx, kind, nativeMax);
        g_api->Log("Reserve updated: trooper='%s' %s %s -> %d%s",
                   name, gear_slot_label(gearIdx), isPlus ? "+" : "-",
                   afterUi, gear_is_launcher(kind) ? " reserve (1 loaded)" : "");
        (void)afterTotal;
        return;
    }

    if (tag >= 4u) {
        int nativeMax = g_custCache.primaryHasGl ? g_custCache.primaryNativeGlMax : 5;
        int cur = get_trooper_gl_reserve(name, nativeMax);
        int next = isPlus ? (cur + 1) : (cur - 1);
        set_trooper_gl_count(name, next);
        refresh_loadout_value_texts(tr);
        trigger_customize_stats_refresh(tr);
        g_api->Log("Reserve updated: trooper='%s' UBGL %s -> %d reserve (%d total)",
                   name, isPlus ? "+" : "-",
                   get_trooper_gl_reserve(name, nativeMax),
                   get_trooper_gl_total(name, nativeMax));
        return;
    }

    bool isPrimary = (tag == 2u || tag == 3u);
    bool isCyclic = isPrimary ? g_custCache.primaryCyclic : g_custCache.secondaryCyclic;
    bool shiftDown = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    int step = (isCyclic && shiftDown) ? clamp_int(g_optShellShiftStep, 2, 12) : 1;
    int cur = get_trooper_reserve_count(name, isPrimary, isCyclic);
    int next = isPlus ? (cur + step) : (cur - step);
    set_trooper_reserve_count(name, isPrimary, isCyclic, next);
    refresh_loadout_value_texts(tr);
    trigger_customize_stats_refresh(tr);

    int after = get_trooper_reserve_count(name, isPrimary, isCyclic);
    g_api->Log("Reserve updated: trooper='%s' %s %s -> %d%s",
               name, isPrimary ? "Primary" : "Secondary", isPlus ? "+" : "-", after, isCyclic ? " shells" : " mags");
}

static void reset_gui_handles(void) {
    g_guiAttached = false;
    g_loggedGuiAttachPri = false;
    g_loggedGuiAttachGl = false;
    g_loggedGuiAttachSec = false;
    g_loggedGuiAttachGear[0] = g_loggedGuiAttachGear[1] = g_loggedGuiAttachGear[2] = false;
    g_uiPriRoot = g_uiPriVal = g_uiPriMinus = g_uiPriPlus = NULL;
    g_uiGlRoot  = g_uiGlVal  = g_uiGlMinus  = g_uiGlPlus  = NULL;
    g_uiSecRoot = g_uiSecVal = g_uiSecMinus = g_uiSecPlus = NULL;
    g_uiUp1Root = g_uiUp1Val = g_uiUp1Minus = g_uiUp1Plus = NULL;
    g_uiUp2Root = g_uiUp2Val = g_uiUp2Minus = g_uiUp2Plus = NULL;
    g_uiSg1Root = g_uiSg1Val = g_uiSg1Minus = g_uiSg1Plus = NULL;
    memset(g_uiHudLabels, 0, sizeof(g_uiHudLabels));
    memset(g_uiHudLabelParents, 0, sizeof(g_uiHudLabelParents));
    g_lastPriValText[0] = '\0';
    g_lastGlValText[0] = '\0';
    g_lastSecValText[0] = '\0';
    g_lastUp1ValText[0] = '\0';
    g_lastUp2ValText[0] = '\0';
    g_lastSg1ValText[0] = '\0';
    memset(g_lastHudText, 0, sizeof(g_lastHudText));
}

static void ensure_gui_widgets_bound(void) {
    if (g_guiAttached) return;

    g_uiPriRoot  = g_api->GuiFind(NULL, "#rac_pri_reserve");
    g_uiPriVal   = g_api->GuiFind(g_uiPriRoot, "#rac_pri_val");
    g_uiPriMinus = g_api->GuiFind(g_uiPriRoot, "#rac_pri_minus");
    g_uiPriPlus  = g_api->GuiFind(g_uiPriRoot, "#rac_pri_plus");

    g_uiGlRoot   = g_api->GuiFind(NULL, "#rac_gl_reserve");
    g_uiGlVal    = g_api->GuiFind(g_uiGlRoot, "#rac_gl_val");
    g_uiGlMinus  = g_api->GuiFind(g_uiGlRoot, "#rac_gl_minus");
    g_uiGlPlus   = g_api->GuiFind(g_uiGlRoot, "#rac_gl_plus");

    g_uiSecRoot  = g_api->GuiFind(NULL, "#rac_sec_reserve");
    g_uiSecVal   = g_api->GuiFind(g_uiSecRoot, "#rac_sec_val");
    g_uiSecMinus = g_api->GuiFind(g_uiSecRoot, "#rac_sec_minus");
    g_uiSecPlus  = g_api->GuiFind(g_uiSecRoot, "#rac_sec_plus");

    g_uiUp1Root  = g_api->GuiFind(NULL, "#rac_up1_reserve");
    g_uiUp1Val   = g_api->GuiFind(g_uiUp1Root, "#rac_up1_val");
    g_uiUp1Minus = g_api->GuiFind(g_uiUp1Root, "#rac_up1_minus");
    g_uiUp1Plus  = g_api->GuiFind(g_uiUp1Root, "#rac_up1_plus");

    g_uiUp2Root  = g_api->GuiFind(NULL, "#rac_up2_reserve");
    g_uiUp2Val   = g_api->GuiFind(g_uiUp2Root, "#rac_up2_val");
    g_uiUp2Minus = g_api->GuiFind(g_uiUp2Root, "#rac_up2_minus");
    g_uiUp2Plus  = g_api->GuiFind(g_uiUp2Root, "#rac_up2_plus");

    g_uiSg1Root  = g_api->GuiFind(NULL, "#rac_sg1_reserve");
    g_uiSg1Val   = g_api->GuiFind(g_uiSg1Root, "#rac_sg1_val");
    g_uiSg1Minus = g_api->GuiFind(g_uiSg1Root, "#rac_sg1_minus");
    g_uiSg1Plus  = g_api->GuiFind(g_uiSg1Root, "#rac_sg1_plus");

    for (int i = 0; i < MAX_HUD_RESERVE_SLOTS; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "#rac_hud_res_%d", i);
        g_uiHudLabels[i] = g_api->GuiFind(NULL, name);
        g_uiHudLabelParents[i] = NULL;
    }

    if (!g_uiPriRoot || !g_uiSecRoot) {
        return;
    }

    if (g_uiSecMinus) g_api->GuiSetCallback(g_uiSecMinus, (int)g_guiEventClick, on_reserve_button_click, (void*)(uintptr_t)0u);
    if (g_uiSecPlus)  g_api->GuiSetCallback(g_uiSecPlus,  (int)g_guiEventClick, on_reserve_button_click, (void*)(uintptr_t)1u);
    if (g_uiPriMinus) g_api->GuiSetCallback(g_uiPriMinus, (int)g_guiEventClick, on_reserve_button_click, (void*)(uintptr_t)2u);
    if (g_uiPriPlus)  g_api->GuiSetCallback(g_uiPriPlus,  (int)g_guiEventClick, on_reserve_button_click, (void*)(uintptr_t)3u);
    if (g_uiGlMinus)  g_api->GuiSetCallback(g_uiGlMinus,  (int)g_guiEventClick, on_reserve_button_click, (void*)(uintptr_t)4u);
    if (g_uiGlPlus)   g_api->GuiSetCallback(g_uiGlPlus,   (int)g_guiEventClick, on_reserve_button_click, (void*)(uintptr_t)5u);
    if (g_uiUp1Minus) g_api->GuiSetCallback(g_uiUp1Minus, (int)g_guiEventClick, on_reserve_button_click, (void*)(uintptr_t)6u);
    if (g_uiUp1Plus)  g_api->GuiSetCallback(g_uiUp1Plus,  (int)g_guiEventClick, on_reserve_button_click, (void*)(uintptr_t)7u);
    if (g_uiUp2Minus) g_api->GuiSetCallback(g_uiUp2Minus, (int)g_guiEventClick, on_reserve_button_click, (void*)(uintptr_t)8u);
    if (g_uiUp2Plus)  g_api->GuiSetCallback(g_uiUp2Plus,  (int)g_guiEventClick, on_reserve_button_click, (void*)(uintptr_t)9u);
    if (g_uiSg1Minus) g_api->GuiSetCallback(g_uiSg1Minus, (int)g_guiEventClick, on_reserve_button_click, (void*)(uintptr_t)10u);
    if (g_uiSg1Plus)  g_api->GuiSetCallback(g_uiSg1Plus,  (int)g_guiEventClick, on_reserve_button_click, (void*)(uintptr_t)11u);

    g_guiAttached = true;
}

/* --- Hook: In-Mission HUD Trooper Profiles (via GameGUI::m_profiles + m_profileHumans) --- */

static int hook_update_trooper_profiles_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = DK2ML_Arg(regs, 0);
    return DK2ML_CALL_ORIGINAL;
}

static void hook_update_trooper_profiles_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* gameGui = (void*)(uintptr_t)regs->scratch[0];
    if (!gameGui) return;

    ensure_gui_widgets_bound();
    if (!g_guiAttached) return;

    if (!g_optEnabled || !g_optShowHudReserve) {
        for (int i = 0; i < MAX_HUD_RESERVE_SLOTS; ++i) {
            if (g_uiHudLabels[i]) g_api->GuiShow(g_uiHudLabels[i], 0);
        }
        return;
    }

    void* profilesRoot = *(void**)((uint8_t*)gameGui + g_offGameGuiHudProfiles);
    void* gameServer = g_ppGameServer ? *g_ppGameServer : NULL;
    if (!profilesRoot || !gameServer || !is_gui_item_visible(profilesRoot)) {
        for (int i = 0; i < MAX_HUD_RESERVE_SLOTS; ++i) {
            if (g_uiHudLabels[i]) g_api->GuiShow(g_uiHudLabels[i], 0);
        }
        return;
    }

    const uint8_t* profListBase = (const uint8_t*)gameGui + g_offGameGuiProfiles;
    const uint8_t* humListBase  = (const uint8_t*)gameGui + g_offGameGuiProfileHumans;
    int32_t profCount = *(const int32_t*)(profListBase + g_offListGuiItemElements);
    int32_t humCount  = *(const int32_t*)(humListBase  + g_offListUintElements);
    void* const* profItems = *(void* const* const*)(profListBase + g_offListGuiItemPtr);
    const uint32_t* humIds = *(const uint32_t* const*)(humListBase + g_offListUintPtr);

    int count = (profCount < humCount) ? profCount : humCount;
    if (!profItems || !humIds || count <= 0) {
        for (int i = 0; i < MAX_HUD_RESERVE_SLOTS; ++i) {
            if (g_uiHudLabels[i]) g_api->GuiShow(g_uiHudLabels[i], 0);
        }
        return;
    }
    if (count > MAX_HUD_RESERVE_SLOTS) count = MAX_HUD_RESERVE_SLOTS;

    int usedSlot = 0;
    for (int i = 0; i < count && usedSlot < MAX_HUD_RESERVE_SLOTS; ++i) {
        void* profileItem = profItems[i];
        uint32_t entId = humIds[i];
        if (!profileItem || entId == 0 || !g_api->GuiIsShown(profileItem)) continue;

        void* human = pool_lookup(gameServer, entId, g_ppHumanServerType ? *g_ppHumanServerType : NULL);
        if (!human) continue;

        ensure_human_firearms_tracked(human);
        void* equipped = *(void**)((uint8_t*)human + g_offHumanServerEquipped);
        if (!equipped) continue;

        FirearmAmmoState* st = find_firearm_state(equipped);
        if (!st) continue;

        void* weaponPanel = g_api->GuiFind(profileItem, "#Weapon");
        if (!weaponPanel) continue;

        void* label = g_uiHudLabels[usedSlot];
        if (!label) { usedSlot++; continue; }

        if (g_uiHudLabelParents[usedSlot] != weaponPanel) {
            g_api->GuiAddChild(weaponPanel, label);
            g_api->GuiSetOrigin(label, -4.0f, 24.0f);
            g_uiHudLabelParents[usedSlot] = weaponPanel;
        }

        char buf[24];
        if (!st->isCyclic && g_optSeparateMags) {
            snprintf(buf, sizeof(buf), "[%d]", st->magCount);
        } else {
            snprintf(buf, sizeof(buf), "(%d)", st->reserveRounds);
        }

        if (strcmp(buf, g_lastHudText[usedSlot]) != 0) {
            strncpy(g_lastHudText[usedSlot], buf, sizeof(g_lastHudText[usedSlot]) - 1);
            g_lastHudText[usedSlot][sizeof(g_lastHudText[usedSlot]) - 1] = '\0';
            g_api->GuiSetText(label, buf);
        }
        g_api->GuiShow(label, 1);

        if (!g_loggedFirstHud) {
            g_loggedFirstHud = true;
            g_api->Log("HUD reserve label shown (trooper=%u, slot=%d, text='%s')", entId, st->slot, buf);
        }
        usedSlot++;
    }

    for (int i = usedSlot; i < MAX_HUD_RESERVE_SLOTS; ++i) {
        if (g_uiHudLabels[i]) g_api->GuiShow(g_uiHudLabels[i], 0);
    }
}

/* --- Frame Event: Keep Native Loadout Widgets Positioned & Synced --- */

static void on_frame(const DK2ML_Event* ev, void* user) {
    (void)ev;
    (void)user;
    ensure_gui_widgets_bound();
    if (!g_guiAttached) return;

    void* tr = g_optEnabled ? get_active_customize_trooper() : NULL;
    if (!tr) {
        if (g_uiPriRoot) g_api->GuiShow(g_uiPriRoot, 0);
        if (g_uiGlRoot)  g_api->GuiShow(g_uiGlRoot,  0);
        if (g_uiSecRoot) g_api->GuiShow(g_uiSecRoot, 0);
        if (g_uiUp1Root) g_api->GuiShow(g_uiUp1Root, 0);
        if (g_uiUp2Root) g_api->GuiShow(g_uiUp2Root, 0);
        if (g_uiSg1Root) g_api->GuiShow(g_uiSg1Root, 0);
        return;
    }

    update_customize_weapon_cache(tr);

    if (g_pendingStatsRefresh) {
        g_pendingStatsRefresh = false;
        trigger_customize_stats_refresh(tr);
    }

    void* gameGui = g_ppGameGUI ? *g_ppGameGUI : NULL;
    void* custScreen = gameGui ? *(void**)((uint8_t*)gameGui + g_offGameGuiCustScreen) : NULL;
    if (!custScreen) return;

    void* priWeapon = g_api->GuiFind(custScreen, "PrimaryWeapon");
    void* secWeapon = g_api->GuiFind(custScreen, "SecondaryWeapon");
    void* priAmmo   = g_api->GuiFind(custScreen, "PrimaryWeaponAmmo");
    void* secAmmo   = g_api->GuiFind(custScreen, "SecondaryWeaponAmmo");

    bool showPri = priWeapon && is_gui_item_visible(priWeapon) &&
                   (!priAmmo || is_gui_item_visible(priAmmo)) &&
                   g_custCache.primaryValid;
    bool showGl  = showPri && g_custCache.primaryHasGl;
    bool showSec = secWeapon && is_gui_item_visible(secWeapon) &&
                   (!secAmmo || is_gui_item_visible(secAmmo)) &&
                   g_custCache.secondaryValid;

    if (showPri && g_uiPriRoot) {
        position_widget_in_weapon_card(g_uiPriRoot, priWeapon, false, &g_loggedGuiAttachPri, "Primary");
        g_api->GuiShow(g_uiPriRoot, 1);
    } else if (g_uiPriRoot) {
        g_api->GuiShow(g_uiPriRoot, 0);
    }

    if (showGl && g_uiGlRoot) {
        /* Placed symmetrically in the bottom-left corner of the Primary weapon card */
        position_widget_in_weapon_card(g_uiGlRoot, priWeapon, true, &g_loggedGuiAttachGl, "UBGL");
        g_api->GuiShow(g_uiGlRoot, 1);
    } else if (g_uiGlRoot) {
        g_api->GuiShow(g_uiGlRoot, 0);
    }

    if (showSec && g_uiSecRoot) {
        position_widget_in_weapon_card(g_uiSecRoot, secWeapon, false, &g_loggedGuiAttachSec, "Secondary");
        g_api->GuiShow(g_uiSecRoot, 1);
    } else if (g_uiSecRoot) {
        g_api->GuiShow(g_uiSecRoot, 0);
    }

    static const char* kGearCardNames[3] = { "UtilityPouch1", "UtilityPouch2", "SupportGear1" };
    void* gearRoots[3] = { g_uiUp1Root, g_uiUp2Root, g_uiSg1Root };
    for (int g = 0; g < 3; ++g) {
        if (!gearRoots[g]) continue;
        void* card = g_api->GuiFind(custScreen, kGearCardNames[g]);
        bool showGear = card && is_gui_item_visible(card) && (g_custCache.gear[g].kind != GEAR_NONE);
        if (showGear) {
            position_gear_widget_in_card(gearRoots[g], card, g);
            g_api->GuiShow(gearRoots[g], 1);
        } else {
            g_api->GuiShow(gearRoots[g], 0);
        }
    }

    refresh_loadout_value_texts(tr);
}

/* --- Loader Lifecycle Events --- */

static void on_gui_loaded(const DK2ML_Event* ev, void* user) {
    (void)ev;
    (void)user;
    reset_gui_handles();
    ensure_gui_widgets_bound();
}

static void on_state_changed(const DK2ML_Event* ev, void* user) {
    (void)user;
    if (!ev) return;
    if (ev->newState != g_gameStateRunning) {
        clear_active_firearms();
        for (int i = 0; i < MAX_HUD_RESERVE_SLOTS; ++i) {
            if (g_uiHudLabels[i]) g_api->GuiShow(g_uiHudLabels[i], 0);
            g_uiHudLabelParents[i] = NULL;
        }
    }
}

static void on_map_loaded(const DK2ML_Event* ev, void* user) {
    (void)ev;
    (void)user;
    clear_active_firearms();
    for (int i = 0; i < MAX_HUD_RESERVE_SLOTS; ++i) {
        if (g_uiHudLabels[i]) g_api->GuiShow(g_uiHudLabels[i], 0);
        g_uiHudLabelParents[i] = NULL;
    }
}

/* --- Symbol Resolution Helpers (R1/R2: zero hardcoded addresses/offsets/enums) --- */

static bool req_sym(const char* name, void** out) {
    void* p = g_api->ResolveSymbol(name);
    if (!p) {
        g_api->Log("missing symbol: %s", name);
        return false;
    }
    *out = p;
    return true;
}

static bool req_field(const char* typeName, const char* fieldName, int32_t* out) {
    int32_t off = g_api->GetFieldOffset(typeName, fieldName);
    if (off < 0) {
        g_api->Log("missing field offset: %s::%s", typeName, fieldName);
        return false;
    }
    *out = off;
    return true;
}

static bool req_size(const char* typeName, uint32_t* out) {
    uint32_t sz = g_api->GetTypeSize(typeName);
    if (sz == 0) {
        g_api->Log("missing type size: %s", typeName);
        return false;
    }
    *out = sz;
    return true;
}

static bool req_enum(const char* enumName, const char* valueName, int64_t* out) {
    if (g_api->GetEnumValue(enumName, valueName, out) != DK2ML_OK) {
        g_api->Log("missing enum value: %s::%s", enumName, valueName);
        return false;
    }
    return true;
}

static bool resolve_all_bindings(void) {
    void* tmp = NULL;

    /* Globals */
    if (!req_sym("g_pGameClient", &tmp)) return false;
    g_ppGameClient = (void**)tmp;
    if (!req_sym("g_pGameServer", &tmp)) return false;
    g_ppGameServer = (void**)tmp;
    if (!req_sym("g_pGameGUI", &tmp)) return false;
    g_ppGameGUI = (void**)tmp;
    if (!req_sym("g_pObjectLibrary", &tmp)) return false;
    g_ppObjectLibrary = (void**)tmp;
    if (!req_sym("Human_Server::Type", &tmp)) return false;
    g_ppHumanServerType = (void**)tmp;
    if (!req_sym("Human_Client::Type", &tmp)) return false;
    g_ppHumanClientType = (void**)tmp;

    /* Functions (exact PDB-verified signatures) */
    if (!req_sym("Firearm::CancelReload", &tmp)) return false;
    g_fnFirearmCancelReload = (FnFirearmCancelReload)tmp;
    if (!req_sym("GUI::StaticText::ChangeText", &tmp)) return false;
    g_fnStaticTextChangeText = (FnStaticTextChangeText)tmp;
    if (!req_sym("?GetEquipment_NoError@ObjectLibrary@@QEBAPEBVEquipment_Template@@I@Z", &tmp)) return false;
    g_fnObjLibGetEqpByHash = (FnObjLibGetEqpByHash)tmp;
    if (!req_sym("?GetEquipment@ObjectLibrary@@QEBAPEBVEquipment_Template@@PEBD@Z", &tmp)) return false;
    g_fnObjLibGetEqpByName = (FnObjLibGetEqpByName)tmp;
    if (!req_sym("?Customize_OnEvent@GameGUI@@AEAA_NIPEBUsEventParams@GUI@@@Z", &tmp)) return false;
    g_fnCustomizeOnEventCall = (FnCustomizeOnEvent)tmp;
    if (!req_sym("?Customize_OnTrooperSelected@GameGUI@@AEAAXPEBUTrooper@Roster@@@Z", &tmp)) return false;
    g_fnCustomizeOnTrooperSelectedCall = (FnCustomizeOnTrooperSelected)tmp;
    if (!req_sym("?GetTrooper@sDeploySlot@GameGUI@@QEBAPEBUTrooper@Roster@@XZ", &tmp)) return false;
    g_fnDeploySlotGetTrooper = (FnDeploySlotGetTrooper)tmp;

    /* Hook targets */
    if (!req_sym("Human_Server::Update", &g_fnHumanServerUpdate)) return false;
    if (!req_sym("Firearm::Reload", &g_fnFirearmReload)) return false;
    if (!req_sym("Firearm::Update", &g_fnFirearmUpdate)) return false;
    if (!req_sym("Firearm::IsMagazineFull", &g_fnFirearmIsMagazineFull)) return false;
    if (!req_sym("Inventory_Server::GetMobilityModifiers", &g_fnInvGetMobilityModifiers)) return false;
    if (!req_sym("Human_Server::UpdateConcealmentFactor", &g_fnHumanUpdateConcealment)) return false;
    g_fnHumanUpdateConcealmentCall = (FnHumanUpdateConcealment)g_fnHumanUpdateConcealment;
    if (!req_sym("EquipmentHelpers::GetTotalMobilityPercent", &g_fnEqpGetTotalMobilityPct)) return false;
    if (!req_sym("EquipmentHelpers::WorkOutConcealmentFactor", &g_fnEqpWorkOutConcealment)) return false;
    if (!req_sym("GameGUI::UpdateTrooperProfiles", &g_fnUpdateTrooperProfiles)) return false;
    if (!req_sym("GameGUI::Customize_OnPasteLoadout", &g_fnCustomizeOnPaste)) return false;
    if (!req_sym("GameGUI::OpenWaypointMenu", &g_fnOpenWaypointMenu)) return false;
    if (!req_sym("GameGUI::Deploy_UpdateTooltip", &g_fnDeployUpdateTooltip)) return false;
    if (!req_sym("GameGUI::UpdateEntityTooltip", &g_fnUpdateEntityTooltip)) return false;

    /* Sizes */
    if (!req_size("StaticString<48>", &g_szStaticStr48)) return false;
    if (!req_size("ModifiableParamsList::sValue", &g_szModVal)) return false;
    if (!req_size("GUI::Item::sItemEventProperties", &g_szItemEventProps)) return false;
    if (!req_size("GUI::sEventParams", &g_szEventParams)) return false;

    /* Field offsets */
    if (!req_field("GameCommon", "m_entityPool", &g_offEntityPool)) return false;
    if (!req_field("Entity_Common", "m_id", &g_offEntityId)) return false;

    if (!req_field("Human_Server", "m_humanType", &g_offHumanServerType)) return false;
    if (!req_field("sMobilityModifiers", "moveSpeedModifierPercent", &g_offMobModMove)) return false;
    if (!req_field("sMobilityModifiers", "turnSpeedModifierPercent", &g_offMobModTurn)) return false;
    if (!req_field("Human_Server", "m_inventory", &g_offHumanServerInventory)) return false;
    if (!req_field("Human_Server", "m_pEquippedItem", &g_offHumanServerEquipped)) return false;
    if (!req_field("Human_Server", "m_specs", &g_offHumanServerSpecs)) return false;
    if (!req_field("HumanSpecs", "concealmentFactor", &g_offHumanSpecsConcealment)) return false;

    if (!req_field("Human_Client", "m_humanId", &g_offHumanClientHumanId)) return false;
    if (!req_field("sHumanId", "name", &g_offHumanIdName)) return false;
    if (!req_field("StaticString<48>", "m_szString", &g_offStaticStr48Buf)) return false;
    if (!req_field("StaticString<48>", "m_hash", &g_offStaticStr48Hash)) return false;
    if (!req_field("StaticString<32>", "m_szString", &g_offStaticStr32Buf)) return false;

    if (!req_field("Inventory_Server", "m_equipment", &g_offInvEquipment)) return false;
    if (!req_field("Equipment", "m_pTemplate", &g_offEqpTemplate)) return false;
    if (!req_field("Equipment", "m_state", &g_offEqpState)) return false;
    if (!req_field("Equipment", "m_quantity", &g_offEqpQuantity)) return false;
    if (!req_field("Equipment_Template", "type", &g_offEqpTmplType)) return false;
    if (!req_field("Equipment_Template", "name", &g_offEqpTmplName)) return false;
    if (!req_field("Equipment_Template", "category", &g_offEqpTmplCategory)) return false;
    if (!req_field("Equipment_Template", "quantity", &g_offEqpTmplQuantity)) return false;
    if (!req_field("HashedString", "m_pString", &g_offHashedStrPtr)) return false;

    if (!req_field("ModifiableParamsList", "params", &g_offModParamsList)) return false;
    if (!req_field("List<ModifiableParamsList::sValue>", "m_list", &g_offListValPtr)) return false;
    if (!req_field("List<ModifiableParamsList::sValue>", "m_elements", &g_offListValElements)) return false;
    if (!req_field("ModifiableParamsList::sValue", "name", &g_offModValName)) return false;
    if (!req_field("ModifiableParamsList::sValue", "val", &g_offModValFloat)) return false;

    if (!req_field("Firearm", "m_closedBolt", &g_offFirearmClosedBolt)) return false;
    if (!req_field("Firearm", "m_magSizeBullets", &g_offFirearmMagSize)) return false;
    if (!req_field("Firearm", "m_magSizeProjectiles", &g_offFirearmMagSizeProj)) return false;
    if (!req_field("EqpFirearm_Template", "pProjectileParams", &g_offFirearmTmplProjParams)) return false;
    if (!req_field("EqpFirearm_Template", "attackTypesProjectile", &g_offFirearmTmplAtkProj)) return false;
    if (!req_field("List<EqpFirearm_Template::AttackTypeRef>", "m_elements", &g_offListAtkRefElements)) return false;

    if (!req_field("GameGUI", "m_pWaypointMenu", &g_offGameGuiWaypointMenu)) return false;
    if (!req_field("GameGUI", "m_pHUD_Profiles", &g_offGameGuiHudProfiles)) return false;
    if (!req_field("GameGUI", "m_profiles", &g_offGameGuiProfiles)) return false;
    if (!req_field("GameGUI", "m_profileHumans", &g_offGameGuiProfileHumans)) return false;
    if (!req_field("GameGUI", "m_pCustomizationScreen", &g_offGameGuiCustScreen)) return false;
    if (!req_field("GameGUI", "m_pCustomizeSelection", &g_offGameGuiCustSel)) return false;
    if (!req_field("GameGUI", "m_pCustomizeCopiedTrooper", &g_offGameGuiCustCopied)) return false;
    if (!req_field("GameGUI", "m_pHumanTooltip", &g_offGameGuiHumanTooltip)) return false;
    if (!req_field("GameGUI", "m_deploySlots", &g_offGameGuiDeploySlots)) return false;

    if (!req_field("ActionWP_Client", "m_action", &g_offActionWpAction)) return false;
    if (!req_field("sActionWP", "ownerId", &g_offActionWpOwnerId)) return false;
    if (!req_field("GUI::StaticText", "m_text", &g_offStaticTextText)) return false;
    if (!req_field("List<GameGUI::sDeploySlot *>", "m_list", &g_offListDeploySlotPtr)) return false;
    if (!req_field("List<GameGUI::sDeploySlot *>", "m_elements", &g_offListDeploySlotElements)) return false;

    if (!req_field("List<GUI::Item *>", "m_list", &g_offListGuiItemPtr)) return false;
    if (!req_field("List<GUI::Item *>", "m_elements", &g_offListGuiItemElements)) return false;
    if (!req_field("List<unsigned int>", "m_list", &g_offListUintPtr)) return false;
    if (!req_field("List<unsigned int>", "m_elements", &g_offListUintElements)) return false;

    if (!req_field("Roster::Trooper", "id", &g_offTrooperId)) return false;
    if (!req_field("Roster::Trooper", "inventory", &g_offTrooperInventory)) return false;

    if (!req_field("GUI::Item", "m_parent", &g_offGuiItemParent)) return false;
    if (!req_field("GUI::Item", "m_size", &g_offGuiItemSize)) return false;
    if (!req_field("GUI::Item", "m_localOrigin", &g_offGuiItemLocalOrigin)) return false;
    if (!req_field("GUI::Item", "m_hidden", &g_offGuiItemHidden)) return false;
    if (!req_field("GUI::Item", "m_alignFlags", &g_offGuiItemAlignFlags)) return false;
    if (!req_field("GUI::Item", "m_eventProperties", &g_offGuiItemEventProps)) return false;
    if (!req_field("GUI::Item", "m_userData", &g_offGuiItemUserData)) return false;
    if (!req_field("GUI::sUserData", "id", &g_offGuiUserDataId)) return false;
    if (!req_field("GUI::Item::sItemEventProperties", "actions", &g_offEventPropsActions)) return false;
    if (!req_field("List<GUI::sAction *>", "m_list", &g_offListActionPtr)) return false;
    if (!req_field("List<GUI::sAction *>", "m_elements", &g_offListActionElements)) return false;
    if (!req_field("GUI::sAction", "eventParams", &g_offGuiActionEventParams)) return false;
    if (!req_field("GUI::sEventParams", "iParam1", &g_offEventParamsI1)) return false;

    if (!req_field("GUI::Checkbox", "m_pButtons", &g_offCheckboxButtons)) return false;
    if (!req_field("GUI::Button", "m_renderObjects", &g_offButtonRenderObjs)) return false;
    if (!req_field("RenderObject2D", "scale", &g_offRenderObjScale)) return false;
    if (!req_field("RenderObject2D", "size", &g_offRenderObjSize)) return false;

    /* Enums */
    if (!req_enum("GameClient::eCGameState", "CGAMESTATE_RUNNING", &g_gameStateRunning)) return false;
    if (!req_enum("eHumanType", "HUMAN_GOODGUY", &g_humanTypeGoodGuy)) return false;
    if (!req_enum("EquipmentType::eType", "FIREARM", &g_eqpTypeFirearm)) return false;
    if (!req_enum("EquipmentType::eType", "GRENADE", &g_eqpTypeGrenade)) return false;
    if (!req_enum("EquipmentType::eType", "EXPLOSIVE_CHARGE", &g_eqpTypeExplosive)) return false;
    if (!req_enum("Inventory::eType", "PRIMARY_WEAPON", &g_slotPrimary)) return false;
    if (!req_enum("Inventory::eType", "SECONDARY_WEAPON", &g_slotSecondary)) return false;
    if (!req_enum("Inventory::eType", "UTILITY_POUCH1", &g_slotUtility1)) return false;
    if (!req_enum("Inventory::eType", "UTILITY_POUCH2", &g_slotUtility2)) return false;
    if (!req_enum("Inventory::eType", "SUPPORT_GEAR1", &g_slotSupport1)) return false;
    if (!req_enum("eEquipmentState", "FIREARM_STATE_RELOADING", &g_stateReloading)) return false;
    if (!req_enum("GUI::Item::eItemEventType", "EVENT_CLICK", &g_guiEventClick)) return false;
    if (!req_enum("GUI::Events::eEventType", "GUI_GAME_CUSTOMIZE_HOVER_LIST_ITEM_END", &g_guiEvHoverListEnd)) return false;
    if (!req_enum("eActionType", "ACTION_GRENADE_LAUNCHER", &g_actionGrenadeLauncher)) return false;
    if (!req_enum("eActionType", "ACTION_ROCKET_LAUNCHER", &g_actionRocketLauncher)) return false;
    if (!req_enum("eActionType", "ACTION_THROW_GRENADE", &g_actionThrowGrenade)) return false;
    if (!req_enum("eActionType", "ACTION_PLANT_EXPLOSIVES", &g_actionPlantExplosives)) return false;

    return true;
}

static bool install_hook(void* target, DK2ML_PreFn pre, DK2ML_PostFn post, const char* label) {
    if (g_api->CreateSafeHook(target, pre, post, NULL) != DK2ML_OK) {
        g_api->Log("CreateSafeHook failed for %s", label);
        return false;
    }
    if (g_api->EnableHook(target) != DK2ML_OK) {
        g_api->Log("EnableHook failed for %s", label);
        return false;
    }
    return true;
}

static bool register_options(void) {
    DK2ML_Option opts[] = {
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_HEADER,
            .label = "General",
        },
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_BOOL,
            .label = "Enable Realistic Ammo Count",
            .tooltip = "Enforces finite reserve magazines/shells on Primary and Secondary firearms and customizable 40mm UBGL counts (DShK/mounted weapons excluded).",
            .value = &g_optEnabled,
            .onChange = on_option_changed,
        },
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_BOOL,
            .label = "Simulated Separate Magazine Tracking",
            .tooltip = "ON (Realistic): first cycle loads initial reserve mags #1..#N in order and retains partial mags; after initial cycle, loads the fullest remaining mag. OFF (CoD Style): pooled reserve ammo.",
            .value = &g_optSeparateMags,
            .onChange = on_option_changed,
        },
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_BOOL,
            .label = "Show reserve ammo on in-mission HUD",
            .tooltip = "Displays remaining reserve magazines [mags] (or rounds/shells (N) in pooled/cyclic mode) above each trooper's ammo counter.",
            .value = &g_optShowHudReserve,
            .onChange = on_option_changed,
        },
#define RAC_RESET_BTN(id, tip) \
        { \
            .structSize = sizeof(DK2ML_Option), \
            .type = DK2ML_OPTION_BUTTON, \
            .label = "Set to Default", \
            .tooltip = (tip), \
            .onChange = on_reset_slider_default, \
            .user = (void*)(uintptr_t)(id), \
        }

        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_HEADER,
            .label = "Default Reserve Counts & Controls",
        },
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_INT,
            .label = "Default Primary Reserve Mags",
            .tooltip = "Default reserve magazines carried for magazine-fed Primary weapons (0-12, in addition to 1 loaded in the gun).",
            .value = &g_optDefaultPrimaryMags,
            .min = 0.0f,
            .max = (float)MAX_PRIMARY_MAGS,
            .format = "%d mags",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_DEF_PRI_MAGS, "Reset Default Primary Reserve Mags to 5 mags."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_INT,
            .label = "Default Secondary Reserve Mags",
            .tooltip = "Default reserve magazines carried for magazine-fed Secondary weapons (0-8, in addition to 1 loaded in the gun).",
            .value = &g_optDefaultSecondaryMags,
            .min = 0.0f,
            .max = (float)MAX_SECONDARY_MAGS,
            .format = "%d mags",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_DEF_SEC_MAGS, "Reset Default Secondary Reserve Mags to 3 mags."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_INT,
            .label = "Default Reserve Shells (Shotguns / Revolvers)",
            .tooltip = "Default loose reserve shells carried for shell-by-shell (cyclic reload) weapons (0-48, in addition to loaded tube/cylinder).",
            .value = &g_optDefaultShells,
            .min = 0.0f,
            .max = (float)MAX_RESERVE_SHELLS,
            .format = "%d shells",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_DEF_SHELLS, "Reset Default Reserve Shells to 16 shells."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_INT,
            .label = "Shell Shift+Click Step",
            .tooltip = "Number of shells added or removed when Shift+clicking +/- on shell-by-shell weapons in the loadout screen (2-12, default 4).",
            .value = &g_optShellShiftStep,
            .min = 2.0f,
            .max = 12.0f,
            .format = "+/- %d",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_SHELL_STEP, "Reset Shell Shift+Click Step to +/- 4."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_HEADER,
            .label = "Mobility Impact (Per Mag / Shell / GL / Gear)",
        },
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_BOOL,
            .label = "Enable Mobility Impact (Penalties & Bonuses)",
            .tooltip = "OFF (default): mod does not modify Mobility (vanilla only). ON: applies the mod's per-item mobility penalties and bonuses.",
            .value = &g_optMobImpact,
            .onChange = on_option_changed,
        },
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_FLOAT,
            .label = "Mobility per Primary Round",
            .tooltip = "Move speed % penalty/bonus based on total reserve Primary rounds (e.g. 6x30rd = 3x60rd). Specifically, you can modify per 30 reserve rounds impact relative to the 150-round baseline. 0.00% disables.",
            .value = &g_optMobPerPriMag,
            .min = 0.0f,
            .max = 5.0f,
            .format = "%.2f%%",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_MOB_PRI_MAG, "Reset Mobility per Primary Round to 1.00% (per 30 rounds)."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_FLOAT,
            .label = "Mobility per Secondary Round",
            .tooltip = "Move speed % penalty/bonus based on total reserve Secondary rounds (e.g. 6x15rd = 3x30rd). Specifically, you can modify per 15 reserve rounds impact relative to the 45-round baseline. 0.00% disables.",
            .value = &g_optMobPerSecMag,
            .min = 0.0f,
            .max = 3.0f,
            .format = "%.2f%%",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_MOB_SEC_MAG, "Reset Mobility per Secondary Round to 0.50% (per 15 rounds)."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_FLOAT,
            .label = "Mobility per Shotgun Shell",
            .tooltip = "Move speed % penalty per extra shell-by-shell round above baseline (and bonus below baseline). 0.00% disables.",
            .value = &g_optMobPerShell,
            .min = 0.0f,
            .max = 2.0f,
            .format = "%.2f%%",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_MOB_SHELL, "Reset Mobility per Shotgun Shell to 0.25%."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_FLOAT,
            .label = "Mobility per 40mm UBGL Round",
            .tooltip = "Move speed % penalty per extra underbarrel grenade launcher round above weapon default (and bonus below). 0.00% disables.",
            .value = &g_optMobPerGl,
            .min = 0.0f,
            .max = 5.0f,
            .format = "%.2f%%",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_MOB_UBGL, "Reset Mobility per 40mm UBGL Round to 0.50%."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_FLOAT,
            .label = "Mobility per Explosive",
            .tooltip = "Move speed % penalty per extra explosive charge (breaching/slap/C4) above item default (and bonus below). 0.00% disables.",
            .value = &g_optMobPerExplosive,
            .min = 0.0f,
            .max = 5.0f,
            .format = "%.2f%%",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_MOB_EXPLOSIVE, "Reset Mobility per Explosive to 1.50%."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_FLOAT,
            .label = "Mobility per Handheld",
            .tooltip = "Move speed % penalty per extra handheld grenade (frag/flash/smoke/stinger, excluding glowsticks) above item default. 0.00% disables.",
            .value = &g_optMobPerHandheld,
            .min = 0.0f,
            .max = 5.0f,
            .format = "%.2f%%",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_MOB_HANDHELD, "Reset Mobility per Handheld to 0.75%."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_FLOAT,
            .label = "Mobility per Standalone GL Round",
            .tooltip = "Move speed % penalty per extra standalone grenade launcher round (M320/M79/MGL) above item default. 0.00% disables.",
            .value = &g_optMobPerStdGl,
            .min = 0.0f,
            .max = 5.0f,
            .format = "%.2f%%",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_MOB_STD_GL, "Reset Mobility per Standalone GL Round to 0.50%."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_FLOAT,
            .label = "Mobility per Rocket",
            .tooltip = "Move speed % penalty per extra rocket launcher round (AT4/RPG/Carl Gustaf) above item default. 0.00% disables.",
            .value = &g_optMobPerRocket,
            .min = 0.0f,
            .max = 10.0f,
            .format = "%.2f%%",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_MOB_ROCKET, "Reset Mobility per Rocket to 3.00%."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_HEADER,
            .label = "Concealment Impact (Per Mag / Shell / GL / Gear)",
        },
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_BOOL,
            .label = "Enable Concealment Impact (Penalties & Bonuses)",
            .tooltip = "OFF (default): mod does not modify Concealment (vanilla only). ON: applies the mod's per-item concealment penalties and bonuses.",
            .value = &g_optConcealImpact,
            .onChange = on_option_changed,
        },
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_FLOAT,
            .label = "Concealment per Primary Round",
            .tooltip = "Concealment penalty/bonus based on total reserve Primary rounds (e.g. 6x30rd = 3x60rd). Specifically, you can modify per 30 reserve rounds impact relative to the 150-round baseline. 0.00 disables.",
            .value = &g_optConcealPerPriMag,
            .min = 0.0f,
            .max = 2.0f,
            .format = "%.2f",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_CONCEAL_PRI_MAG, "Reset Concealment per Primary Round to 0.35 (per 30 rounds)."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_FLOAT,
            .label = "Concealment per Secondary Round",
            .tooltip = "Concealment penalty/bonus based on total reserve Secondary rounds (e.g. 6x15rd = 3x30rd). Specifically, you can modify per 15 reserve rounds impact relative to the 45-round baseline. 0.00 disables.",
            .value = &g_optConcealPerSecMag,
            .min = 0.0f,
            .max = 1.5f,
            .format = "%.2f",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_CONCEAL_SEC_MAG, "Reset Concealment per Secondary Round to 0.15 (per 15 rounds)."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_FLOAT,
            .label = "Concealment per Shotgun Shell",
            .tooltip = "Concealment penalty per extra shell-by-shell round above baseline (and bonus below baseline). 0.00 disables.",
            .value = &g_optConcealPerShell,
            .min = 0.0f,
            .max = 1.0f,
            .format = "%.2f",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_CONCEAL_SHELL, "Reset Concealment per Shotgun Shell to 0.10."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_FLOAT,
            .label = "Concealment per 40mm UBGL Round",
            .tooltip = "Concealment penalty per extra underbarrel grenade launcher round above weapon default (and bonus below). 0.00 disables.",
            .value = &g_optConcealPerGl,
            .min = 0.0f,
            .max = 2.0f,
            .format = "%.2f",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_CONCEAL_UBGL, "Reset Concealment per 40mm UBGL Round to 0.25."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_FLOAT,
            .label = "Concealment per Explosive",
            .tooltip = "Concealment penalty per extra explosive charge above item default (and bonus below). 0.00 disables.",
            .value = &g_optConcealPerExplosive,
            .min = 0.0f,
            .max = 3.0f,
            .format = "%.2f",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_CONCEAL_EXPLOSIVE, "Reset Concealment per Explosive to 0.60."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_FLOAT,
            .label = "Concealment per Handheld",
            .tooltip = "Concealment penalty per extra handheld grenade (excluding glowsticks) above item default. 0.00 disables.",
            .value = &g_optConcealPerHandheld,
            .min = 0.0f,
            .max = 2.0f,
            .format = "%.2f",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_CONCEAL_HANDHELD, "Reset Concealment per Handheld to 0.30."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_FLOAT,
            .label = "Concealment per Standalone GL Round",
            .tooltip = "Concealment penalty per extra standalone grenade launcher round above item default. 0.00 disables.",
            .value = &g_optConcealPerStdGl,
            .min = 0.0f,
            .max = 2.0f,
            .format = "%.2f",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_CONCEAL_STD_GL, "Reset Concealment per Standalone GL Round to 0.25."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_FLOAT,
            .label = "Concealment per Rocket",
            .tooltip = "Concealment penalty per extra rocket launcher round above item default. 0.00 disables.",
            .value = &g_optConcealPerRocket,
            .min = 0.0f,
            .max = 5.0f,
            .format = "%.2f",
            .onChange = on_option_changed,
        },
        RAC_RESET_BTN(RESET_CONCEAL_ROCKET, "Reset Concealment per Rocket to 1.50."),
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_HEADER,
            .label = "Reset All",
        },
        {
            .structSize = sizeof(DK2ML_Option),
            .type = DK2ML_OPTION_BUTTON,
            .label = "Reset All Sliders to Default",
            .tooltip = "Resets every reserve count, mobility, and concealment slider back to its default value.",
            .onChange = on_reset_slider_default,
            .user = (void*)(uintptr_t)RESET_ALL_SLIDERS,
        },
#undef RAC_RESET_BTN
    };
    for (size_t i = 0; i < sizeof(opts) / sizeof(opts[0]); ++i) {
        if (g_api->AddOption(&opts[i]) != DK2ML_OK) {
            g_api->Log("AddOption failed for '%s'", opts[i].label);
            return false;
        }
    }
    return true;
}

DK2ML_EXPORT int DK2ML_PluginInit(const DK2ML_API* api, const DK2ML_PluginInfo* info) {
    (void)info;
    if (!api || api->apiVersion < 1 || api->structSize < offsetof(DK2ML_API, GuiSetCallback) + sizeof(api->GuiSetCallback)) {
        return 1;
    }
    g_api = api;

    const wchar_t* cfgDir = api->GetConfigDir();
    if (cfgDir && cfgDir[0] != L'\0') {
        _snwprintf(g_iniPath, sizeof(g_iniPath) / sizeof(g_iniPath[0]) - 1, L"%lssettings.ini", cfgDir);
        g_iniPath[sizeof(g_iniPath) / sizeof(g_iniPath[0]) - 1] = L'\0';
        load_settings();
    }

    if (!resolve_all_bindings()) {
        api->Log("initialization aborted: incompatible game build or missing PDB symbols.");
        return 1;
    }

    if (!register_options()) {
        return 1;
    }

    api->Subscribe(DK2ML_EVENT_GUI_LOADED, on_gui_loaded, NULL);
    api->Subscribe(DK2ML_EVENT_STATE_CHANGED, on_state_changed, NULL);
    api->Subscribe(DK2ML_EVENT_MAP_LOADED, on_map_loaded, NULL);
    api->Subscribe(DK2ML_EVENT_FRAME, on_frame, NULL);

    if (!install_hook(g_fnHumanServerUpdate, hook_human_server_update_pre, NULL, "Human_Server::Update")) return 1;
    if (!install_hook(g_fnFirearmIsMagazineFull, hook_firearm_is_mag_full_pre, hook_firearm_is_mag_full_post, "Firearm::IsMagazineFull")) return 1;
    if (!install_hook(g_fnFirearmReload, hook_firearm_reload_pre, NULL, "Firearm::Reload")) return 1;
    if (!install_hook(g_fnFirearmUpdate, hook_firearm_update_pre, hook_firearm_update_post, "Firearm::Update")) return 1;
    if (!install_hook(g_fnInvGetMobilityModifiers, hook_inv_get_mobility_pre, hook_inv_get_mobility_post, "Inventory_Server::GetMobilityModifiers")) return 1;
    if (!install_hook(g_fnHumanUpdateConcealment, hook_human_update_concealment_pre, hook_human_update_concealment_post, "Human_Server::UpdateConcealmentFactor")) return 1;
    if (!install_hook(g_fnEqpGetTotalMobilityPct, hook_eqp_get_total_mobility_pre, hook_eqp_get_total_mobility_post, "EquipmentHelpers::GetTotalMobilityPercent")) return 1;
    if (!install_hook(g_fnEqpWorkOutConcealment, hook_eqp_workout_concealment_pre, hook_eqp_workout_concealment_post, "EquipmentHelpers::WorkOutConcealmentFactor")) return 1;
    if (!install_hook(g_fnUpdateTrooperProfiles, hook_update_trooper_profiles_pre, hook_update_trooper_profiles_post, "GameGUI::UpdateTrooperProfiles")) return 1;
    if (!install_hook(g_fnCustomizeOnPaste, hook_customize_on_paste_pre, hook_customize_on_paste_post, "GameGUI::Customize_OnPasteLoadout")) return 1;
    if (!install_hook(g_fnOpenWaypointMenu, hook_open_waypoint_menu_pre, hook_open_waypoint_menu_post, "GameGUI::OpenWaypointMenu")) return 1;
    if (!install_hook(g_fnDeployUpdateTooltip, hook_human_tooltip_pre, hook_human_tooltip_post, "GameGUI::Deploy_UpdateTooltip")) return 1;
    if (!install_hook(g_fnUpdateEntityTooltip, hook_human_tooltip_pre, hook_human_tooltip_post, "GameGUI::UpdateEntityTooltip")) return 1;

    api->Log("%s %s ready (game v%u, enabled=%d, separateMags=%d, defPri=%d, defSec=%d, defShells=%d[step=%d], mob[p=%.2f,s=%.2f,sh=%.2f,gl=%.2f], conceal[p=%.2f,s=%.2f,sh=%.2f,gl=%.2f], hud=%d)",
             MOD_NAME, MOD_VERSION, api->GetGameVersion(),
             g_optEnabled ? 1 : 0,
             g_optSeparateMags ? 1 : 0,
             g_optDefaultPrimaryMags,
             g_optDefaultSecondaryMags,
             g_optDefaultShells,
             g_optShellShiftStep,
             g_optMobPerPriMag, g_optMobPerSecMag, g_optMobPerShell, g_optMobPerGl,
             g_optConcealPerPriMag, g_optConcealPerSecMag, g_optConcealPerShell, g_optConcealPerGl,
             g_optShowHudReserve ? 1 : 0);
    return 0;
}
