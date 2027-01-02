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
#include "rac_loadout_counts_api.h"

#define MOD_NAME "Realistic Ammo Count"
#define MOD_VERSION "1.2.6"
#define MOD_AUTHOR "Local"
#define MOD_GAME_VERSION 116u

DK2ML_PLUGIN_MANIFEST(DK2ML_API_VERSION, MOD_NAME, MOD_VERSION, MOD_AUTHOR, "", MOD_GAME_VERSION);

#define ENTITY_POOL_CAP 12000u
#define MAX_PRIMARY_MAGS 30
#define MAX_SECONDARY_MAGS 30
#define MAX_RESERVE_SHELLS 48
#define MAX_GL_ROUNDS 12
#define MAX_EXPLOSIVES 12
#define MAX_HANDHELDS 12
#define MAX_STANDALONE_GL 12
#define MAX_ROCKETS 6
#define MAX_DRONES 6
#define MAX_GLOWSTICKS 24
#define DEFAULT_GLOWSTICKS 8
#define MAX_GEAR_SLOT_STORAGE MAX_GLOWSTICKS
#define MAX_TROOPER_PROFILES 1024
#define MAX_ACTIVE_FIREARMS 256
#define MAX_ACTIVE_GEAR 512
#define MAX_HUD_RESERVE_SLOTS 16
#define NUM_GEAR_SLOTS 5

#define BASELINE_PRIMARY_MAGS 5
#define BASELINE_SECONDARY_MAGS 3
#define BASELINE_PRIMARY_REF_MAG 30
#define BASELINE_SECONDARY_REF_MAG 15
#define BASELINE_PRIMARY_ROUNDS (BASELINE_PRIMARY_MAGS * BASELINE_PRIMARY_REF_MAG)
#define BASELINE_SECONDARY_ROUNDS (BASELINE_SECONDARY_MAGS * BASELINE_SECONDARY_REF_MAG)
#define BASELINE_SHELLS 16
#define BASELINE_SUPPORT_SHELLS 8

#define RAC_WIDGET_W 108.0f
#define RAC_WIDGET_H 34.0f
#define RAC_GEAR_WIDGET_W 100.0f
#define RAC_GEAR_WIDGET_H 30.0f

typedef enum GearItemKind {
    GEAR_NONE = 0,
    GEAR_EXPLOSIVE = 1,
    GEAR_HANDHELD = 2,
    GEAR_STANDALONE_GL = 3,
    GEAR_ROCKET = 4,
    GEAR_DRONE = 5,
    GEAR_GLOWSTICK = 6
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
typedef const void* (*FnObjLibGetEntityByName)(void* objLib, const char* name);
typedef bool (*FnCustomizeOnEvent)(void* gameGui, uint32_t eventId, const void* params);
typedef void (*FnCustomizeOnTrooperSelected)(void* gameGui, const void* rosterTrooper);
typedef void (*FnCustomizeUpdateEqpStats)(const void* rosterTrooper, const void* rosterSquad, const void* newInventory);
typedef void* (*FnEquipmentNew)(const char* eqpName);
typedef void (*FnInvEquip)(void* inv, void* eqp, int32_t slot, void* humanServer);
typedef void (*FnHumanSetEquippedItem)(void* humanServer, int32_t slot);
typedef const void* (*FnDeploySlotGetTrooper)(const void* deploySlot);
typedef void (*FnNetSendChatMessage)(void* gameClient, const char* msg);
typedef bool (*FnCanLocalClientControl)(const void* humanClient);

/* --- Loader API & Modloader Options --- */
static const DK2ML_API* g_api = NULL;
static wchar_t g_iniPath[4096] = {0};

static bool g_optEnabled = true;
static bool g_optSeparateMags = true;       /* ON = Realistic individual mags, OFF = CoD pooled */
static int g_optDefaultPrimaryMags = 5;     /* 0..12 */
static int g_optDefaultSecondaryMags = 3;   /* 0..8 */
static int g_optDefaultShells = 16;         /* 0..48 */
static int g_optShellShiftStep = 4;         /* 2..12 */
static bool g_optHideHudCurrentAmmo = false; /* opt-in: hide native #Weapon/#Quantity & in-mission tooltip #InvWeapon0..1/#Quantity */
static bool g_optHideHudReserve = false;     /* opt-in: hide RAC reserve [mags]/(rounds) HUD label */
static bool g_hidHudCurrentAmmo = false;     /* tracks whether we hid native #Quantity so toggle OFF restores it cleanly */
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
static void* g_vtHumanTemplate = NULL;
static void* g_pRosterSquads = NULL;

static FnFirearmCancelReload g_fnFirearmCancelReload = NULL;
static FnStaticTextChangeText g_fnStaticTextChangeText = NULL;
static FnHumanUpdateConcealment g_fnHumanUpdateConcealmentCall = NULL;
static FnObjLibGetEqpByHash g_fnObjLibGetEqpByHash = NULL;
static FnObjLibGetEqpByName g_fnObjLibGetEqpByName = NULL;
static FnObjLibGetEntityByName g_fnObjLibGetEntityByName = NULL;
static FnCustomizeOnEvent g_fnCustomizeOnEventCall = NULL;
static FnCustomizeOnTrooperSelected g_fnCustomizeOnTrooperSelectedCall = NULL;
static FnCustomizeUpdateEqpStats g_fnCustomizeUpdateEqpStats = NULL;
static FnEquipmentNew g_fnEquipmentNew = NULL;
static FnInvEquip g_fnInvEquip = NULL;
static FnHumanSetEquippedItem g_fnHumanSetEquippedItem = NULL;
static FnDeploySlotGetTrooper g_fnDeploySlotGetTrooper = NULL;
static FnNetSendChatMessage g_fnNetSendChatMessage = NULL;
static FnCanLocalClientControl g_fnCanLocalClientControl = NULL;

/* Hook target addresses */
static void* g_fnHumanServerUpdate = NULL;
static void* g_fnFirearmReload = NULL;
static void* g_fnFirearmUpdate = NULL;
static void* g_fnFirearmIsMagazineFull = NULL;
static void* g_fnInvGetMobilityModifiers = NULL;
static void* g_fnHumanGetDefaultMoveSpeed = NULL;
static void* g_fnHumanGetTurnSpeed = NULL;
static void* g_fnHumanUpdateConcealment = NULL;
static void* g_fnEqpGetTotalMobilityPct = NULL;
static void* g_fnUpdateStatsBar = NULL;
static void* g_fnEqpWorkOutConcealment = NULL;
static void* g_fnUpdateTrooperProfiles = NULL;
static void* g_fnCustomizeOnPaste = NULL;
static void* g_fnOpenWaypointMenu = NULL;
static void* g_fnDeployUpdateTooltip = NULL;
static void* g_fnUpdateEntityTooltip = NULL;
static void* g_fnHumanClientOnNewState = NULL;
static void* g_fnHumanClientNetRead = NULL;
static void* g_fnHumanServerDeploy = NULL;
static void* g_fnServerOnDeployFinished = NULL;
static void* g_fnNetProcessCommand = NULL;
static void* g_fnGuiActionExecute = NULL;
static void* g_fnRosterSave = NULL;
static void* g_fnProcessCmdDiscardWeapon = NULL;
static void* g_fnInvUnequip = NULL;

/* Live customization stats refresh tracking */
static bool g_inRefreshStats = false;
static volatile bool g_pendingStatsRefresh = false;
static uint32_t g_mobHookCalls = 0;

/* Resolved field offsets */
static int32_t g_offEntityPool = -1;
static int32_t g_offGameCommonTime = -1;
static int32_t g_offEntityId = -1;
static int32_t g_offCmdInvItem = -1;
static int32_t g_offHumanServerType = -1;
static int32_t g_offHumanServerExpendable = -1;
static int32_t g_offMobModMove = -1;
static int32_t g_offMobModTurn = -1;
static int32_t g_offHumanServerInventory = -1;
static int32_t g_offHumanServerEquipped = -1;
static int32_t g_offHumanServerSpecs = -1;
static int32_t g_offHumanSpecsConcealment = -1;
static int32_t g_offHumanClientHumanId = -1;
static int32_t g_offHumanClientInventory = -1;
static int32_t g_offHumanClientEqpSlot = -1;
static int32_t g_offEqpClientItem = -1;
static int32_t g_offEqpClientQty = -1;
static uint32_t g_szEqpClient = 0;

static int32_t g_offGameClientServer = -1;
static int32_t g_offGameClientChatMsgs = -1;
static int32_t g_offGameClientNumChatMsgs = -1;
static int32_t g_offGcServerState = -1;
static int32_t g_offGcServerClientIndex = -1;
static int32_t g_offChatMsgTxt = -1;
static uint32_t g_szChatMsg = 0;
static int32_t g_offGameServerClients = -1;
static int32_t g_offServerClientState = -1;
static uint32_t g_szServerClient = 0;

static int32_t g_offGuiActionOwner = -1;
static int32_t g_offGuiActionType = -1;
static int32_t g_offGuiActionTargetName = -1;

static int32_t g_offListSquadPtr = -1;
static int32_t g_offListSquadElements = -1;
static int32_t g_offSquadNumRoster = -1;
static int32_t g_offSquadRoster = -1;
static int32_t g_offTrooperUnit = -1;
static int32_t g_offTrooperClassName = -1;
static uint32_t g_szRosterTrooper = 0;
static int32_t g_offHumanIdName = -1;
static int32_t g_offStaticStr48Buf = -1;
static int32_t g_offStaticStr48Hash = -1;
static int32_t g_offStaticStr32Buf = -1;
static uint32_t g_szStaticStr48 = 0;

static int32_t g_offInvEquipment = -1;
static int32_t g_offEqpTemplate = -1;
static int32_t g_offEqpState = -1;
static int32_t g_offEqpStateNext = -1;
static int32_t g_offEqpStateTimer = -1;
static int32_t g_offEqpQuantity = -1;
static int32_t g_offEqpTmplType = -1;
static int32_t g_offEqpTmplName = -1;
static int32_t g_offEqpTmplCategory = -1;
static int32_t g_offEqpTmplDiscardEntity = -1;
static int32_t g_offEqpTmplQuantity = -1;
static int32_t g_offEqpTmplMobility = -1;
static int32_t g_offEqpTmplConcealment = -1;
static int32_t g_offHashedStrPtr = -1;

static int32_t g_offModParamsList = -1;
static int32_t g_offListValPtr = -1;
static int32_t g_offListValElements = -1;
static int32_t g_offModValName = -1;
static int32_t g_offModValFloat = -1;
static uint32_t g_szModVal = 0;

static int32_t g_offFirearmClosedBolt = -1;
static int32_t g_offFirearmCyclicReloading = -1;
static int32_t g_offFirearmMagSize = -1;
static int32_t g_offFirearmMagSizeProj = -1;
static int32_t g_offFirearmTmplProjParams = -1;
static int32_t g_offProjParamsMaxVelocity = -1;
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
static int64_t g_slotSupport2 = -1;
static int64_t g_slotSupport3 = -1;
static int64_t g_stateHolstered = 0;
static int64_t g_stateReloading = -1;
static int64_t g_stateReadied = -1;
static int64_t g_stateReloadToReadied = -1;
static int64_t g_guiEventClick = 2;
static int64_t g_guiEvHoverListEnd = 168;
static int64_t g_actionGrenadeLauncher = 15;
static int64_t g_actionRocketLauncher = 16;
static int64_t g_actionThrowGrenade = 23;
static int64_t g_actionPlantExplosives = 24;
static int64_t g_actionBreacherShotgun = 34;
static int64_t g_scmdChatMsg = 11;
static int64_t g_gcServerConnected = 2;
static int64_t g_srvClientConnected = 2;
static int64_t g_guiActPlaySound = 19;
static int64_t g_guiActCallback = 24;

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
static void* g_uiSg2Root = NULL;
static void* g_uiSg2Val = NULL;
static void* g_uiSg2Minus = NULL;
static void* g_uiSg2Plus = NULL;
static void* g_uiSg3Root = NULL;
static void* g_uiSg3Val = NULL;
static void* g_uiSg3Minus = NULL;
static void* g_uiSg3Plus = NULL;
static void* g_uiHudLabels[MAX_HUD_RESERVE_SLOTS] = {0};
static void* g_uiHudLabelParents[MAX_HUD_RESERVE_SLOTS] = {0};

static char g_lastPriValText[16] = "";
static char g_lastGlValText[16] = "";
static char g_lastSecValText[16] = "";
static char g_lastUp1ValText[16] = "";
static char g_lastUp2ValText[16] = "";
static char g_lastSg1ValText[16] = "";
static char g_lastSg2ValText[16] = "";
static char g_lastSg3ValText[16] = "";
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
    int32_t support2;        /* -1 = use item native count */
    int32_t support3;        /* -1 = use item native count */
    int32_t supportFirearm;  /* -1 = use default (8 shells / 3 mags) for Breacher Shotgun in SG1/2/3 */
} TrooperReserveConfig;

static TrooperReserveConfig g_trooperConfigs[MAX_TROOPER_PROFILES];
static int g_trooperConfigCount = 0;

/* Cached template info for the currently selected trooper on the customization screen */
typedef struct CustomizeGearCache {
    uint32_t hash;
    char name[48];
    GearItemKind kind;
    int32_t nativeCount;
    float weightScale;
    int32_t tmplMob;
    float tmplConc;
} CustomizeGearCache;

typedef struct CustomizeSupportFirearmCache {
    uint32_t hash;
    char name[48];
    bool valid;
    bool cyclic;
    int32_t magSize;
} CustomizeSupportFirearmCache;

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
    CustomizeGearCache gear[NUM_GEAR_SLOTS]; /* 0=UP1, 1=UP2, 2=SG1, 3=SG2, 4=SG3 */
    CustomizeSupportFirearmCache supGun[3];  /* 0=SupportGear1, 1=SupportGear2, 2=SupportGear3 */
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
    char resolvedName[48];      /* tracks last resolved trooper name so placeholder->trooper swaps re-apply */
    uint32_t appliedCfgHash;    /* detects config edits during deploy/planning (m_gameTime <= 0) */
    bool hasBeenUsed;           /* true after first shot or reload (only once m_gameTime > 0) */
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
    char resolvedName[48];
    uint32_t appliedCfgHash;
    bool hasBeenUsed;
    int32_t nativeMax;
    int32_t customMax;
    int32_t prevQty;
    int32_t droneRemaining;
    int32_t droneNativeRawQty;
    bool droneUsesProjQty;
    char droneTmplName[64];
} GearSlotState;

static GearSlotState g_gearItems[MAX_ACTIVE_GEAR];
static int g_gearItemCount = 0;

/* Native multi-drone discard-keep guard (only used inside ProcessCmdDiscardWeapon) */
static bool g_droneKeepActive = false;
static void* g_droneKeepHuman = NULL;
static GearSlotState* g_droneKeepGs = NULL;
static bool g_droneUnequipSkipped = false;

/* --- Co-op Two-Way Sync State (Host <-> Guest; completely idle in Single-Player) --- */
#define MAX_COOP_TROOPERS 32
#define COOP_OUT_QUEUE_CAP 64

typedef struct CoopRemoteCfg {
    uint32_t entityId;
    bool valid;
    int8_t separateMags; /* -1 = use host default, 0 = pooled CoD, 1 = separate mags */
    int32_t primaryMags;
    int32_t primaryShells;
    int32_t secondaryMags;
    int32_t secondaryShells;
    int32_t primaryGl;
    int32_t utility1;
    int32_t utility2;
    int32_t support1;
    int32_t support2;
    int32_t support3;
    int32_t supportFirearm;
} CoopRemoteCfg;

typedef struct CoopSyncedTrooper {
    uint32_t entityId;
    bool valid;
    bool separateMags;
    bool primaryCyclic;
    int32_t priMags;
    int32_t priRounds;
    bool secondaryCyclic;
    int32_t secMags;
    int32_t secRounds;
    int32_t supSlot;
    bool supCyclic;
    int32_t supMags;
    int32_t supRounds;
    int32_t glCur;
    int32_t glMax;
    int32_t gearCur[NUM_GEAR_SLOTS];
    int32_t gearMax[NUM_GEAR_SLOTS];
    int32_t mobDelta;
    float concealDelta;
    bool guestCfgSent;
    uint32_t lastHostSendHash;
    DWORD lastHostSendTick;
} CoopSyncedTrooper;

static CoopRemoteCfg g_coopRemoteCfgs[MAX_COOP_TROOPERS];
static int g_coopRemoteCfgCount = 0;
static CoopSyncedTrooper g_coopSynced[MAX_COOP_TROOPERS];
static int g_coopSyncedCount = 0;
static char g_coopOutQueue[COOP_OUT_QUEUE_CAP][64];
static int g_coopOutHead = 0;
static int g_coopOutTail = 0;
static DWORD g_coopLastPollTick = 0;

/* --- Loadout Preset Integration State (era's UI Enhancements & Gear Management Overhaul) --- */
#define MAX_GMO_PRESETS 128
#define MAX_PRESET_UNDO 32

typedef struct PresetUndoEntry {
    char name[48];
    int32_t primaryMags, primaryShells, secondaryMags, secondaryShells;
    int32_t primaryGl, utility1, utility2, support1, support2, support3, supportFirearm;
    bool valid;
} PresetUndoEntry;

typedef struct GmoPresetWatchEntry {
    int scope; /* 0=trooper, 1=section, 2=unit */
    wchar_t fileName[128];
    uint64_t writeTime;
} GmoPresetWatchEntry;

typedef struct SquadEquipSnapshot {
    void* squadPtr;
    int count;
    char names[32][48];
    char classes[32][48];
    uint64_t hashes[32];
} SquadEquipSnapshot;

static PresetUndoEntry g_presetUndo[MAX_PRESET_UNDO];
static int g_presetUndoCount = 0;
static void* g_lastEquipSoundOwner = NULL;
static DWORD g_lastEquipSoundTick = 0;
static GmoPresetWatchEntry g_gmoWatch[MAX_GMO_PRESETS];
static int g_gmoWatchCount = 0;
static bool g_gmoWatchInit = false;
static DWORD g_gmoLastPollTick = 0;
static SquadEquipSnapshot g_squadSnap = {0};
static wchar_t g_gmoPresetRoot[4096] = {0};

/* Rate-limited diagnostic log flags */
static bool g_loggedGuiAttachPri = false;
static bool g_loggedGuiAttachGl = false;
static bool g_loggedGuiAttachSec = false;
static bool g_loggedGuiAttachGear[5] = {false, false, false, false, false};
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

static bool gear_uses_proj_qty(GearItemKind kind) {
    return (kind == GEAR_STANDALONE_GL || kind == GEAR_ROCKET || kind == GEAR_DRONE);
}

static int gear_min_for_kind(GearItemKind kind) {
    return (kind == GEAR_DRONE) ? 1 : 0;
}

static int gear_max_for_kind(GearItemKind kind) {
    switch (kind) {
        case GEAR_EXPLOSIVE:     return MAX_EXPLOSIVES;
        case GEAR_HANDHELD:      return MAX_HANDHELDS;
        case GEAR_STANDALONE_GL: return MAX_STANDALONE_GL;
        case GEAR_ROCKET:        return MAX_ROCKETS;
        case GEAR_DRONE:         return MAX_DRONES;
        case GEAR_GLOWSTICK:     return MAX_GLOWSTICKS;
        default:                 return 0;
    }
}

static float gear_mob_per_item(GearItemKind kind) {
    switch (kind) {
        case GEAR_EXPLOSIVE:     return g_optMobPerExplosive;
        case GEAR_HANDHELD:      return g_optMobPerHandheld;
        case GEAR_STANDALONE_GL: return g_optMobPerStdGl;
        case GEAR_ROCKET:        return g_optMobPerRocket;
        case GEAR_DRONE:         return g_optMobPerExplosive;
        case GEAR_GLOWSTICK:     return 0.0f;
        default:                 return 0.0f;
    }
}

static float gear_conceal_per_item(GearItemKind kind) {
    switch (kind) {
        case GEAR_EXPLOSIVE:     return g_optConcealPerExplosive;
        case GEAR_HANDHELD:      return g_optConcealPerHandheld;
        case GEAR_STANDALONE_GL: return g_optConcealPerStdGl;
        case GEAR_ROCKET:        return g_optConcealPerRocket;
        case GEAR_DRONE:         return g_optConcealPerExplosive;
        case GEAR_GLOWSTICK:     return 0.0f;
        default:                 return 0.0f;
    }
}

static int32_t template_get_mobility_pct(const void* eqpTemplate) {
    if (!eqpTemplate || g_offEqpTmplMobility < 0 || g_offMobModMove < 0) return 0;
    return *(const int32_t*)((const uint8_t*)eqpTemplate + g_offEqpTmplMobility + g_offMobModMove);
}

static float template_get_concealment_mod(const void* eqpTemplate) {
    if (!eqpTemplate || g_offEqpTmplConcealment < 0) return 0.0f;
    float v = *(const float*)((const uint8_t*)eqpTemplate + g_offEqpTmplConcealment);
    return isfinite(v) ? v : 0.0f;
}

/* Per-item weight scaling for Handhelds and Explosives so heavier lethal grenades
 * weigh ~30% more than flashbangs and lightweight mini-grenades / slap charges weigh less. */
static float gear_item_weight_scale(const void* eqpTemplate, GearItemKind kind) {
    if (!eqpTemplate) return 1.0f;
    const char* name = read_hashed_str((const uint8_t*)eqpTemplate + g_offEqpTmplName);
    if (!name || !name[0]) return 1.0f;

    if (kind == GEAR_HANDHELD) {
        if (str_contains_ci(name, "mini") || str_contains_ci(name, "micro") ||
            str_contains_ci(name, "v40") || str_contains_ci(name, "v-40")) {
            return 0.60f;
        }
        if (str_contains_ci(name, "flash") || str_contains_ci(name, "stun") ||
            str_contains_ci(name, "bang") || str_contains_ci(name, "stinger") ||
            str_contains_ci(name, "smoke") || str_contains_ci(name, "cs_") ||
            str_contains_ci(name, "_cs") || str_contains_ci(name, "gas")) {
            return 1.0f;
        }
        if (str_contains_ci(name, "frag") || str_contains_ci(name, "m67") ||
            str_contains_ci(name, "f1") || str_contains_ci(name, "rgd") ||
            str_contains_ci(name, "rgn") || str_contains_ci(name, "rgo") ||
            str_contains_ci(name, "mk2") || str_contains_ci(name, "m26") ||
            str_contains_ci(name, "dm51") || str_contains_ci(name, "offensive") ||
            str_contains_ci(name, "he_") || str_contains_ci(name, "_he") ||
            str_contains_ci(name, "thermo") || str_contains_ci(name, "molotov") ||
            str_contains_ci(name, "incend") || str_contains_ci(name, "phosphor")) {
            return 1.30f;
        }
        return 1.0f;
    }

    if (kind == GEAR_EXPLOSIVE) {
        if (str_contains_ci(name, "slap") || str_contains_ci(name, "tape") ||
            str_contains_ci(name, "strip") || str_contains_ci(name, "door")) {
            return 0.75f;
        }
        return 1.0f;
    }

    return 1.0f;
}

static int64_t gear_slot_enum(int gearIdx) {
    if (gearIdx == 0) return g_slotUtility1;
    if (gearIdx == 1) return g_slotUtility2;
    if (gearIdx == 2) return g_slotSupport1;
    if (gearIdx == 3) return g_slotSupport2;
    return g_slotSupport3;
}

static int64_t support_slot_enum(int supIdx) {
    if (supIdx == 0) return g_slotSupport1;
    if (supIdx == 1) return g_slotSupport2;
    return g_slotSupport3;
}

static bool is_support_slot_enum(int32_t slot) {
    return (slot == (int32_t)g_slotSupport1 ||
            slot == (int32_t)g_slotSupport2 ||
            slot == (int32_t)g_slotSupport3);
}

/* Detect single-use deployable entity spawners (e.g., Blue Vector BV_Drone, FBI HRT Drone HRT,
 * Arachne ARC_Deployable_Barrier -> ARC_Barrier, JSOC_Proximity_Mine -> Jsoc_Proximity_Dummy):
 * These Firearm items fire a low/zero-velocity dummy projectile solely so m_quantity reaches 0
 * and triggers discardWithEntityWhenEmpty="<Entity>" to spawn the real 3D entity/unit.
 * Directly raising server m_quantity > 1 prevents m_quantity from reaching 0, breaking spawning!
 * Real rocket launchers whose discardWithEntityWhenEmpty only drops a spent empty tube
 * (e.g., DiscardedAT4, DiscardedM72LAW, bv_M72_discard, MSOC_M72_Empty) remain GEAR_ROCKET. */
static bool template_is_deployable_unit(const void* eqpTemplate) {
    if (!eqpTemplate) return false;
    const char* name = read_hashed_str((const uint8_t*)eqpTemplate + g_offEqpTmplName);
    if (str_contains_ci(name, "drone") || str_contains_ci(name, "fpv") ||
        str_contains_ci(name, "_uav") || str_contains_ci(name, "uav_")) {
        return true;
    }
    if (g_offEqpTmplDiscardEntity >= 0) {
        const char* discardName = read_hashed_str((const uint8_t*)eqpTemplate + g_offEqpTmplDiscardEntity);
        if (discardName && discardName[0]) {
            if (str_contains_ci(discardName, "drone") || str_contains_ci(discardName, "fpv") ||
                str_contains_ci(discardName, "_uav") || str_contains_ci(discardName, "uav_")) {
                return true;
            }
            if (g_fnObjLibGetEntityByName && g_vtHumanTemplate && g_ppObjectLibrary && *g_ppObjectLibrary) {
                const void* entTmpl = g_fnObjLibGetEntityByName(*g_ppObjectLibrary, discardName);
                if (entTmpl && *(void* const*)entTmpl == g_vtHumanTemplate) {
                    return true;
                }
            }
            bool looksLikeSpentTube =
                str_contains_ci(discardName, "discard") ||
                str_contains_ci(discardName, "empty") ||
                str_contains_ci(discardName, "spent") ||
                str_contains_ci(discardName, "tube");
            if (!looksLikeSpentTube) {
                int32_t eqpType = *(const int32_t*)((const uint8_t*)eqpTemplate + g_offEqpTmplType);
                if (eqpType == (int32_t)g_eqpTypeFirearm && g_offFirearmTmplProjParams >= 0) {
                    const void* projParams = *(const void* const*)((const uint8_t*)eqpTemplate + g_offFirearmTmplProjParams);
                    if (projParams && g_offProjParamsMaxVelocity >= 0) {
                        float maxVel = *(const float*)((const uint8_t*)projParams + g_offProjParamsMaxVelocity);
                        if (maxVel <= 1.5f) {
                            return true;
                        }
                    }
                }
                if (str_contains_ci(name, "barrier") || str_contains_ci(discardName, "barrier") ||
                    str_contains_ci(name, "barricade") || str_contains_ci(discardName, "barricade") ||
                    str_contains_ci(name, "deployable") || str_contains_ci(name, "proximity_mine") ||
                    str_contains_ci(name, "turret") || str_contains_ci(name, "sentry")) {
                    return true;
                }
            }
        }
    }
    return false;
}

static bool is_human_server_tracked_trooper(const void* humanServer) {
    if (!humanServer) return false;
    if (*(const int32_t*)((const uint8_t*)humanServer + g_offHumanServerType) != (int32_t)g_humanTypeGoodGuy) {
        return false;
    }
    if (g_offHumanServerExpendable >= 0 &&
        (*(const uint8_t*)((const uint8_t*)humanServer + g_offHumanServerExpendable)) != 0) {
        return false; /* exclude expendable spawned units like BV_Drone_Entity / Drone HRT */
    }
    return true;
}

/* Detect bullet firearms in SupportGear1/2/3 (e.g., vanilla Breacher Shotgun in SupportGear1,
 * Blue Vector FOG_Breacher Shotgun in SupportGear3, HRT Breaching Shotgun, etc.) —
 * excludes projectile/RPG launchers which are handled by classify_gear_template(). */
static bool template_is_support_firearm(const void* eqpTemplate, int32_t* outMagSize, bool* outCyclic) {
    if (outMagSize) *outMagSize = 0;
    if (outCyclic) *outCyclic = false;
    if (!eqpTemplate || template_is_deployable_unit(eqpTemplate)) return false;
    int32_t eqpType = *(const int32_t*)((const uint8_t*)eqpTemplate + g_offEqpTmplType);
    if (eqpType != (int32_t)g_eqpTypeFirearm) return false;

    int32_t magSz = template_get_mag_size(eqpTemplate);
    if (magSz <= 0) return false;

    int32_t projSz = template_get_gl_size(eqpTemplate);
    const void* projParams = *(const void* const*)((const uint8_t*)eqpTemplate + g_offFirearmTmplProjParams);
    const uint8_t* atkProjList = (const uint8_t*)eqpTemplate + g_offFirearmTmplAtkProj;
    int32_t atkProjCount = *(const int32_t*)(atkProjList + g_offListAtkRefElements);
    const char* cat = read_hashed_str((const uint8_t*)eqpTemplate + g_offEqpTmplCategory);
    if (projSz > 0 || projParams != NULL || atkProjCount > 0 || (cat && _stricmp(cat, "rpg") == 0)) {
        return false;
    }

    if (outMagSize) *outMagSize = magSz;
    if (outCyclic) *outCyclic = template_is_cyclic_reload(eqpTemplate);
    return true;
}

static const char* gear_slot_label(int gearIdx) {
    if (gearIdx == 0) return "UtilityPouch1";
    if (gearIdx == 1) return "UtilityPouch2";
    if (gearIdx == 2) return "SupportGear1";
    if (gearIdx == 3) return "SupportGear2";
    return "SupportGear3";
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

    if (template_is_deployable_unit(eqpTemplate)) {
        /* Deployable drones (e.g., Blue Vector BV_Drone, FBI HRT Drone HRT):
         * Firearm items whose discardWithEntityWhenEmpty spawns a Human entity.
         * Classified as GEAR_DRONE (1..6 total) so RAC adds a +/- counter and
         * spawns a real drone entity on EVERY deploy (not only when hitting 0).
         * Drone sub-grenades like BV_Drone_Boom (GRENADE) remain excluded. */
        if (eqpType == (int32_t)g_eqpTypeFirearm) {
            int32_t projSz = template_get_gl_size(eqpTemplate);
            if (outNativeCount) *outNativeCount = (projSz > 0) ? projSz : ((tmplQty > 0) ? (int32_t)tmplQty : 1);
            return GEAR_DRONE;
        }
        return GEAR_NONE;
    }

    if (eqpType == (int32_t)g_eqpTypeExplosive) {
        if (outNativeCount) *outNativeCount = (tmplQty > 0) ? (int32_t)tmplQty : 1;
        return GEAR_EXPLOSIVE;
    }

    if (eqpType == (int32_t)g_eqpTypeGrenade) {
        /* Glowsticks / chemlights: ammo count only (0..24, default 8), zero mobility/concealment impact */
        if ((cat && str_contains_ci(cat, "glow")) ||
            str_contains_ci(name, "glow") || str_contains_ci(name, "chemlight") ||
            str_contains_ci(name, "chem_light") || str_contains_ci(name, "chemstick") ||
            str_contains_ci(name, "chem_stick") || str_contains_ci(name, "cyalume")) {
            if (outNativeCount) *outNativeCount = (tmplQty > 0) ? (int32_t)tmplQty : DEFAULT_GLOWSTICKS;
            return GEAR_GLOWSTICK;
        }
        if (outNativeCount) *outNativeCount = (tmplQty > 0) ? (int32_t)tmplQty : 1;
        return GEAR_HANDHELD;
    }

    if (eqpType == (int32_t)g_eqpTypeFirearm) {
        /* Standalone grenade launchers & rocket launchers in SupportGear1:
         * Accept any firearm with projectile ammo or category="rpg" (even if a mod also
         * sets roundsPerMagazine > 0, e.g. usf_Carl_Gustaf with roundsPerMagazine=3 + projectilesPerMagazine=3).
         * Pure bullet firearms like Breacher Shotgun have no projectile ammo and return GEAR_NONE. */
        int32_t projSz = template_get_gl_size(eqpTemplate);
        const void* projParams = *(const void* const*)((const uint8_t*)eqpTemplate + g_offFirearmTmplProjParams);
        const uint8_t* atkProjList = (const uint8_t*)eqpTemplate + g_offFirearmTmplAtkProj;
        int32_t atkProjCount = *(const int32_t*)(atkProjList + g_offListAtkRefElements);
        bool isRpgCat = (cat && _stricmp(cat, "rpg") == 0);
        if (projSz <= 0 && !projParams && atkProjCount <= 0 && !isRpgCat) return GEAR_NONE;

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

static void sanitize_ini_key_legacy(const char* name, wchar_t* out, size_t outCap) {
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

/* Non-ASCII safe INI key: keeps ASCII [A-Za-z0-9_-] unchanged for full backward compatibility,
 * and hex-encodes non-ASCII bytes (CJK/Cyrillic/etc.) as x%02X so distinct names never collide. */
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
        } else if (c >= 0x80 && j + 3 < outCap) {
            static const char kHex[] = "0123456789ABCDEF";
            out[j++] = L'x';
            out[j++] = (wchar_t)kHex[(c >> 4) & 0xF];
            out[j++] = (wchar_t)kHex[c & 0xF];
        } else {
            out[j++] = L'_';
        }
    }
    out[j] = L'\0';
}

static int32_t get_cfg_gear_field(const TrooperReserveConfig* cfg, int gearIdx) {
    if (!cfg) return -1;
    if (gearIdx == 0) return cfg->utility1;
    if (gearIdx == 1) return cfg->utility2;
    if (gearIdx == 2) return cfg->support1;
    if (gearIdx == 3) return cfg->support2;
    return cfg->support3;
}

static void set_cfg_gear_field(TrooperReserveConfig* cfg, int gearIdx, int32_t val) {
    if (!cfg) return;
    if (gearIdx == 0) cfg->utility1 = val;
    else if (gearIdx == 1) cfg->utility2 = val;
    else if (gearIdx == 2) cfg->support1 = val;
    else if (gearIdx == 3) cfg->support2 = val;
    else cfg->support3 = val;
}

static bool trooper_cfg_is_all_default(const TrooperReserveConfig* cfg) {
    if (!cfg) return true;
    return cfg->primaryMags < 0 && cfg->primaryShells < 0 &&
           cfg->secondaryMags < 0 && cfg->secondaryShells < 0 &&
           cfg->primaryGl < 0 && cfg->utility1 < 0 &&
           cfg->utility2 < 0 && cfg->support1 < 0 &&
           cfg->support2 < 0 && cfg->support3 < 0 &&
           cfg->supportFirearm < 0;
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
    cfg->support2 = -1;
    cfg->support3 = -1;
    cfg->supportFirearm = -1;
    return cfg;
}

static int get_trooper_support_firearm_count(const char* trooperName, bool isCyclic) {
    TrooperReserveConfig* cfg = find_or_create_trooper_cfg(trooperName, false);
    int val = cfg ? cfg->supportFirearm : -1;
    if (isCyclic) {
        if (val < 0) val = BASELINE_SUPPORT_SHELLS;
        return clamp_int(val, 0, MAX_RESERVE_SHELLS);
    }
    if (val < 0) val = g_optDefaultSecondaryMags;
    return clamp_int(val, 0, MAX_SECONDARY_MAGS);
}

/* Launchers (Standalone GL & Rocket Launchers) always have 1 round loaded + N reserve.
 * Explosives & Handhelds store total count directly. */
static int get_trooper_gear_ui_count(const char* trooperName, int gearIdx, GearItemKind kind, int nativeTotal) {
    int hi = gear_max_for_kind(kind);
    if (hi <= 0) return nativeTotal;
    TrooperReserveConfig* cfg = find_or_create_trooper_cfg(trooperName, false);
    int val = get_cfg_gear_field(cfg, gearIdx);
    if (val < 0) {
        if (gear_is_launcher(kind)) {
            val = (nativeTotal > 1) ? (nativeTotal - 1) : 0;
        } else if (kind == GEAR_GLOWSTICK) {
            val = DEFAULT_GLOWSTICKS;
        } else {
            val = (nativeTotal > 0) ? nativeTotal : 1;
        }
    }
    return clamp_int(val, gear_min_for_kind(kind), hi);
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
    wchar_t key[160];
    wchar_t val[176];
    sanitize_ini_key(cfg->name, key, 160);
    _snwprintf(val, 175, L"%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d",
               cfg->primaryMags, cfg->primaryShells,
               cfg->secondaryMags, cfg->secondaryShells,
               cfg->primaryGl, cfg->utility1, cfg->utility2, cfg->support1,
               cfg->supportFirearm, cfg->support2, cfg->support3);
    val[175] = L'\0';
    WritePrivateProfileStringW(L"TrooperLoadouts", key, val, g_iniPath);
    /* Flush Windows INI write cache immediately so settings survive exits/crashes regardless of mod order */
    WritePrivateProfileStringW(NULL, NULL, NULL, g_iniPath);
}

static void load_trooper_cfg_from_ini(const char* trooperName) {
    if (!g_iniPath[0] || !trooperName || !trooperName[0]) return;
    TrooperReserveConfig* existing = find_or_create_trooper_cfg(trooperName, false);
    if (existing && !trooper_cfg_is_all_default(existing)) return;

    wchar_t key[160];
    wchar_t buf[176] = {0};
    sanitize_ini_key(trooperName, key, 160);
    DWORD n = GetPrivateProfileStringW(L"TrooperLoadouts", key, L"", buf, 175, g_iniPath);
    if (n == 0) {
        wchar_t legacyKey[64];
        sanitize_ini_key_legacy(trooperName, legacyKey, 64);
        if (wcscmp(legacyKey, key) != 0) {
            n = GetPrivateProfileStringW(L"TrooperLoadouts", legacyKey, L"", buf, 175, g_iniPath);
        }
    }
    TrooperReserveConfig* cfg = existing ? existing : find_or_create_trooper_cfg(trooperName, true);
    if (!cfg || n == 0) return;
    int pm = -1, ps = -1, sm = -1, ss = -1, gl = -1, u1 = -1, u2 = -1, sg1 = -1, sf = -1, sg2 = -1, sg3 = -1;
    int parsed = swscanf(buf, L"%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d",
                         &pm, &ps, &sm, &ss, &gl, &u1, &u2, &sg1, &sf, &sg2, &sg3);
    if (parsed >= 4) {
        cfg->primaryMags     = (pm >= 0) ? clamp_int(pm, 0, MAX_PRIMARY_MAGS) : -1;
        cfg->primaryShells   = (ps >= 0) ? clamp_int(ps, 0, MAX_RESERVE_SHELLS) : -1;
        cfg->secondaryMags   = (sm >= 0) ? clamp_int(sm, 0, MAX_SECONDARY_MAGS) : -1;
        cfg->secondaryShells = (ss >= 0) ? clamp_int(ss, 0, MAX_RESERVE_SHELLS) : -1;
        cfg->primaryGl       = (parsed >= 5 && gl >= 0) ? clamp_int(gl, 0, MAX_GL_ROUNDS) : -1;
        cfg->utility1        = (parsed >= 6 && u1 >= 0) ? clamp_int(u1, 0, MAX_GEAR_SLOT_STORAGE) : -1;
        cfg->utility2        = (parsed >= 7 && u2 >= 0) ? clamp_int(u2, 0, MAX_GEAR_SLOT_STORAGE) : -1;
        cfg->support1        = (parsed >= 8 && sg1 >= 0) ? clamp_int(sg1, 0, MAX_GEAR_SLOT_STORAGE) : -1;
        cfg->supportFirearm  = (parsed >= 9 && sf >= 0) ? clamp_int(sf, 0, MAX_RESERVE_SHELLS) : -1;
        cfg->support2        = (parsed >= 10 && sg2 >= 0) ? clamp_int(sg2, 0, MAX_GEAR_SLOT_STORAGE) : -1;
        cfg->support3        = (parsed >= 11 && sg3 >= 0) ? clamp_int(sg3, 0, MAX_GEAR_SLOT_STORAGE) : -1;
    }
}

/* --- Global Settings Persistence --- */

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

typedef struct FloatSliderSpec {
    float* val;
    const wchar_t* iniKey;
    float defVal;
    float maxVal;
    SliderResetId resetId;
} FloatSliderSpec;

static const FloatSliderSpec g_floatSliders[] = {
    { &g_optMobPerPriMag,        L"mob_per_pri_mag",       1.00f, 15.0f, RESET_MOB_PRI_MAG },
    { &g_optMobPerSecMag,        L"mob_per_sec_mag",       0.50f, 10.0f, RESET_MOB_SEC_MAG },
    { &g_optMobPerShell,         L"mob_per_shell",         0.25f,  8.0f, RESET_MOB_SHELL },
    { &g_optMobPerGl,            L"mob_per_gl",            0.50f, 15.0f, RESET_MOB_UBGL },
    { &g_optMobPerExplosive,     L"mob_per_explosive",     1.50f, 15.0f, RESET_MOB_EXPLOSIVE },
    { &g_optMobPerHandheld,      L"mob_per_handheld",      0.75f, 15.0f, RESET_MOB_HANDHELD },
    { &g_optMobPerStdGl,         L"mob_per_std_gl",        0.50f, 15.0f, RESET_MOB_STD_GL },
    { &g_optMobPerRocket,        L"mob_per_rocket",        3.00f, 25.0f, RESET_MOB_ROCKET },
    { &g_optConcealPerPriMag,    L"conceal_per_pri_mag",   0.35f,  6.0f, RESET_CONCEAL_PRI_MAG },
    { &g_optConcealPerSecMag,    L"conceal_per_sec_mag",   0.15f,  5.0f, RESET_CONCEAL_SEC_MAG },
    { &g_optConcealPerShell,     L"conceal_per_shell",     0.10f,  4.0f, RESET_CONCEAL_SHELL },
    { &g_optConcealPerGl,        L"conceal_per_gl",        0.25f,  6.0f, RESET_CONCEAL_UBGL },
    { &g_optConcealPerExplosive, L"conceal_per_explosive", 0.60f,  8.0f, RESET_CONCEAL_EXPLOSIVE },
    { &g_optConcealPerHandheld,  L"conceal_per_handheld",  0.30f,  6.0f, RESET_CONCEAL_HANDHELD },
    { &g_optConcealPerStdGl,     L"conceal_per_std_gl",    0.25f,  6.0f, RESET_CONCEAL_STD_GL },
    { &g_optConcealPerRocket,    L"conceal_per_rocket",    1.50f, 10.0f, RESET_CONCEAL_ROCKET },
};

static float read_ini_float(const wchar_t* key, float defVal, float lo, float hi) {
    wchar_t buf[64] = {0};
    wchar_t defBuf[32];
    _snwprintf(defBuf, 31, L"%.3f", defVal);
    defBuf[31] = L'\0';
    GetPrivateProfileStringW(L"General", key, defBuf, buf, 63, g_iniPath);
    return clamp_float((float)wcstod(buf, NULL), lo, hi);
}

static void write_ini_int(const wchar_t* key, int val) {
    wchar_t buf[32];
    _snwprintf(buf, 31, L"%d", val);
    buf[31] = L'\0';
    WritePrivateProfileStringW(L"General", key, buf, g_iniPath);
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
    g_optHideHudCurrentAmmo = GetPrivateProfileIntW(L"General", L"hide_hud_current_ammo", 0, g_iniPath) != 0;
    {
        int hideResIni = (int)GetPrivateProfileIntW(L"General", L"hide_hud_reserve", -1, g_iniPath);
        if (hideResIni >= 0) {
            g_optHideHudReserve = (hideResIni != 0);
        } else {
            /* Migrate legacy show_hud_reserve (default 1 -> hide = false) */
            g_optHideHudReserve = (GetPrivateProfileIntW(L"General", L"show_hud_reserve", 1, g_iniPath) == 0);
        }
    }
    g_optMobImpact      = GetPrivateProfileIntW(L"General", L"enable_mobility_impact", 0, g_iniPath) != 0;
    g_optConcealImpact  = GetPrivateProfileIntW(L"General", L"enable_concealment_impact", 0, g_iniPath) != 0;
    for (size_t i = 0; i < sizeof(g_floatSliders) / sizeof(g_floatSliders[0]); ++i) {
        *g_floatSliders[i].val = read_ini_float(g_floatSliders[i].iniKey, g_floatSliders[i].defVal, 0.0f, g_floatSliders[i].maxVal);
    }
}

static void save_settings(void) {
    if (!g_iniPath[0]) return;
    g_optDefaultPrimaryMags = clamp_int(g_optDefaultPrimaryMags, 0, MAX_PRIMARY_MAGS);
    g_optDefaultSecondaryMags = clamp_int(g_optDefaultSecondaryMags, 0, MAX_SECONDARY_MAGS);
    g_optDefaultShells = clamp_int(g_optDefaultShells, 0, MAX_RESERVE_SHELLS);
    g_optShellShiftStep = clamp_int(g_optShellShiftStep, 2, 12);

    write_ini_int(L"enabled", g_optEnabled ? 1 : 0);
    write_ini_int(L"separate_mags", g_optSeparateMags ? 1 : 0);
    write_ini_int(L"default_primary_mags", g_optDefaultPrimaryMags);
    write_ini_int(L"default_secondary_mags", g_optDefaultSecondaryMags);
    write_ini_int(L"default_shells", g_optDefaultShells);
    write_ini_int(L"shell_shift_step", g_optShellShiftStep);
    write_ini_int(L"hide_hud_current_ammo", g_optHideHudCurrentAmmo ? 1 : 0);
    write_ini_int(L"hide_hud_reserve", g_optHideHudReserve ? 1 : 0);
    write_ini_int(L"show_hud_reserve", g_optHideHudReserve ? 0 : 1);
    write_ini_int(L"enable_mobility_impact", g_optMobImpact ? 1 : 0);
    write_ini_int(L"enable_concealment_impact", g_optConcealImpact ? 1 : 0);

    for (size_t i = 0; i < sizeof(g_floatSliders) / sizeof(g_floatSliders[0]); ++i) {
        *g_floatSliders[i].val = clamp_float(*g_floatSliders[i].val, 0.0f, g_floatSliders[i].maxVal);
        write_ini_float(g_floatSliders[i].iniKey, *g_floatSliders[i].val);
    }
}

static void on_option_changed(const DK2ML_Option* option, void* user) {
    (void)option;
    (void)user;
    save_settings();
    g_pendingStatsRefresh = true;
}

static void on_reset_slider_default(const DK2ML_Option* option, void* user) {
    (void)option;
    SliderResetId id = (SliderResetId)(uintptr_t)user;
    if (id == RESET_ALL_SLIDERS || id == RESET_DEF_PRI_MAGS) g_optDefaultPrimaryMags = 5;
    if (id == RESET_ALL_SLIDERS || id == RESET_DEF_SEC_MAGS) g_optDefaultSecondaryMags = 3;
    if (id == RESET_ALL_SLIDERS || id == RESET_DEF_SHELLS)   g_optDefaultShells = 16;
    if (id == RESET_ALL_SLIDERS || id == RESET_SHELL_STEP)   g_optShellShiftStep = 4;
    for (size_t i = 0; i < sizeof(g_floatSliders) / sizeof(g_floatSliders[0]); ++i) {
        if (id == RESET_ALL_SLIDERS || id == g_floatSliders[i].resetId) {
            *g_floatSliders[i].val = g_floatSliders[i].defVal;
        }
    }
    save_settings();
    g_pendingStatsRefresh = true;
}

/* --- Mobility & Concealment Delta Formulas (Per-Mag / Per-Shell / Per-GL Sliders) --- */

static int compute_mobility_delta_for_loadout(bool hasPri, bool priCyclic, int priCount, int priMagSize,
                                              bool hasGl, int nativeGlMax, int glCount,
                                              bool hasSec, bool secCyclic, int secCount, int secMagSize,
                                              const GearItemKind gearKinds[NUM_GEAR_SLOTS],
                                              const int gearNative[NUM_GEAR_SLOTS],
                                              const int gearCounts[NUM_GEAR_SLOTS],
                                              const float gearWeights[NUM_GEAR_SLOTS],
                                              const int gearTmplMob[NUM_GEAR_SLOTS]) {
    if (!g_optEnabled) return 0;
    float delta = 0.0f;
    if (g_optMobImpact) {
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
    }
    if (gearKinds && gearNative && gearCounts) {
        for (int i = 0; i < NUM_GEAR_SLOTS; ++i) {
            if (gearKinds[i] != GEAR_NONE && gearNative[i] > 0) {
                int tmplMob = gearTmplMob ? gearTmplMob[i] : 0;
                if (gearKinds[i] == GEAR_DRONE) {
                    /* Heavy deployables (e.g. Deployable Barrier at -14% each) always scale their
                     * native XML mobility penalty per extra unit carried, even when global Mobility
                     * Impact is OFF, so carrying 6 barriers never pays only the weight of 1. */
                    float tmplPerUnit = (tmplMob < 0) ? ((float)(-tmplMob) / (float)gearNative[i]) : 0.0f;
                    float w = (gearWeights && gearWeights[i] > 0.0f) ? gearWeights[i] : 1.0f;
                    float perItem = g_optMobImpact ? (gear_mob_per_item(GEAR_DRONE) * w) : 0.0f;
                    float unitMob = (tmplPerUnit > perItem) ? tmplPerUnit : perItem;
                    if (unitMob > 0.0001f && gearCounts[i] != gearNative[i]) {
                        delta -= (float)(gearCounts[i] - gearNative[i]) * unitMob;
                    }
                    continue;
                }
                if (!g_optMobImpact) continue;
                float perItem = gear_mob_per_item(gearKinds[i]);
                if (perItem <= 0.0001f) continue;
                float w = (gearWeights && gearWeights[i] > 0.0f) ? gearWeights[i] : 1.0f;
                bool normalizePack = (gearKinds[i] == GEAR_HANDHELD) ||
                                     (gearKinds[i] == GEAR_EXPLOSIVE && tmplMob > -6);
                if (normalizePack) {
                    /* Cancel arbitrary pack/slot XML mobility modifier (+2%, -1%, -2%, -3.5%, etc.)
                     * and apply pure per-item weight for the actual carried count. */
                    delta -= (float)tmplMob;
                    delta -= (float)gearCounts[i] * perItem * w;
                } else if (gearKinds[i] == GEAR_EXPLOSIVE && gearCounts[i] == 0) {
                    /* Carrying 0 heavy breaching/demo charges cancels the template's heavy penalty. */
                    delta -= (float)tmplMob;
                } else {
                    delta -= (float)(gearCounts[i] - gearNative[i]) * perItem * w;
                }
            }
        }
    }
    return (delta >= 0.0f) ? (int)(delta + 0.5f) : (int)(delta - 0.5f);
}

static float compute_concealment_delta_for_loadout(bool hasPri, bool priCyclic, int priCount, int priMagSize,
                                                   bool hasGl, int nativeGlMax, int glCount,
                                                   bool hasSec, bool secCyclic, int secCount, int secMagSize,
                                                   const GearItemKind gearKinds[NUM_GEAR_SLOTS],
                                                   const int gearNative[NUM_GEAR_SLOTS],
                                                   const int gearCounts[NUM_GEAR_SLOTS],
                                                   const float gearWeights[NUM_GEAR_SLOTS],
                                                   const int gearTmplMob[NUM_GEAR_SLOTS],
                                                   const float gearTmplConc[NUM_GEAR_SLOTS]) {
    if (!g_optEnabled) return 0.0f;
    float delta = 0.0f;
    if (g_optConcealImpact) {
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
    }
    if (gearKinds && gearNative && gearCounts) {
        for (int i = 0; i < NUM_GEAR_SLOTS; ++i) {
            if (gearKinds[i] != GEAR_NONE && gearNative[i] > 0) {
                int tmplMob = gearTmplMob ? gearTmplMob[i] : 0;
                float tmplConc = gearTmplConc ? gearTmplConc[i] : 0.0f;
                if (gearKinds[i] == GEAR_DRONE) {
                    /* Scale native concealment penalty per extra deployable unit (e.g. Deployable Barrier -8 each). */
                    float tmplConcPerUnit = (tmplConc < 0.0f) ? (-tmplConc / (float)gearNative[i]) : 0.0f;
                    float w = (gearWeights && gearWeights[i] > 0.0f) ? gearWeights[i] : 1.0f;
                    float perItem = g_optConcealImpact ? (gear_conceal_per_item(GEAR_DRONE) * w) : 0.0f;
                    float unitConc = (tmplConcPerUnit > perItem) ? tmplConcPerUnit : perItem;
                    if (unitConc > 0.0001f && gearCounts[i] != gearNative[i]) {
                        delta -= (float)(gearCounts[i] - gearNative[i]) * unitConc;
                    }
                    continue;
                }
                if (!g_optConcealImpact) continue;
                float perItem = gear_conceal_per_item(gearKinds[i]);
                if (perItem <= 0.0001f) continue;
                float w = (gearWeights && gearWeights[i] > 0.0f) ? gearWeights[i] : 1.0f;
                bool normalizePack = (gearKinds[i] == GEAR_HANDHELD) ||
                                     (gearKinds[i] == GEAR_EXPLOSIVE && tmplMob > -6);
                if (normalizePack) {
                    delta -= tmplConc;
                    delta -= (float)gearCounts[i] * perItem * w;
                } else if (gearKinds[i] == GEAR_EXPLOSIVE && gearCounts[i] == 0) {
                    delta -= tmplConc;
                } else {
                    delta -= (float)(gearCounts[i] - gearNative[i]) * perItem * w;
                }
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

static CoopRemoteCfg* find_coop_remote_cfg(uint32_t entityId, bool create) {
    if (entityId == 0) return NULL;
    for (int i = 0; i < g_coopRemoteCfgCount; ++i) {
        if (g_coopRemoteCfgs[i].entityId == entityId) return &g_coopRemoteCfgs[i];
    }
    if (!create || g_coopRemoteCfgCount >= MAX_COOP_TROOPERS) return NULL;
    CoopRemoteCfg* c = &g_coopRemoteCfgs[g_coopRemoteCfgCount++];
    memset(c, 0, sizeof(*c));
    c->entityId = entityId;
    c->separateMags = -1;
    c->primaryMags = c->primaryShells = c->secondaryMags = c->secondaryShells = -1;
    c->primaryGl = c->utility1 = c->utility2 = c->support1 = c->support2 = c->support3 = c->supportFirearm = -1;
    return c;
}

static bool get_effective_separate_mags(uint32_t entityId) {
    CoopRemoteCfg* rc = find_coop_remote_cfg(entityId, false);
    if (rc && rc->valid && rc->separateMags >= 0) {
        return rc->separateMags != 0;
    }
    return g_optSeparateMags;
}

static CoopSyncedTrooper* find_coop_synced(uint32_t entityId, bool create) {
    if (entityId == 0) return NULL;
    for (int i = 0; i < g_coopSyncedCount; ++i) {
        if (g_coopSynced[i].entityId == entityId) return &g_coopSynced[i];
    }
    if (!create || g_coopSyncedCount >= MAX_COOP_TROOPERS) return NULL;
    CoopSyncedTrooper* s = &g_coopSynced[g_coopSyncedCount++];
    memset(s, 0, sizeof(*s));
    s->entityId = entityId;
    s->supSlot = -1;
    s->glCur = s->glMax = -1;
    for (int g = 0; g < NUM_GEAR_SLOTS; ++g) {
        s->gearCur[g] = -1;
        s->gearMax[g] = -1;
    }
    return s;
}

static void sync_human_client_slot_quantity(uint32_t entityId, int32_t slot, int32_t rawQuantity) {
    if (entityId == 0 || slot < 0 || slot >= 27 || g_szEqpClient == 0) return;
    if (g_offHumanClientInventory < 0 || g_offEqpClientItem < 0 || g_offEqpClientQty < 0) return;
    void* gameClient = g_ppGameClient ? *g_ppGameClient : NULL;
    if (!gameClient) return;
    void* hc = pool_lookup(gameClient, entityId, g_ppHumanClientType ? *g_ppHumanClientType : NULL);
    if (!hc) return;

    uint8_t* eqpClient = (uint8_t*)hc + g_offHumanClientInventory + (size_t)slot * g_szEqpClient;
    const void* pItem = *(const void* const*)(eqpClient + g_offEqpClientItem);
    if (!pItem) return;
    *(int32_t*)(eqpClient + g_offEqpClientQty) = rawQuantity;
}

static int get_effective_reserve_count(uint32_t entityId, const char* trooperName, bool isPrimary, bool isCyclic) {
    CoopRemoteCfg* rc = find_coop_remote_cfg(entityId, false);
    if (rc && rc->valid) {
        if (isCyclic) {
            int v = isPrimary ? rc->primaryShells : rc->secondaryShells;
            if (v >= 0) return clamp_int(v, 0, MAX_RESERVE_SHELLS);
        } else {
            int v = isPrimary ? rc->primaryMags : rc->secondaryMags;
            if (v >= 0) return clamp_int(v, 0, isPrimary ? MAX_PRIMARY_MAGS : MAX_SECONDARY_MAGS);
        }
    }
    return get_trooper_reserve_count(trooperName, isPrimary, isCyclic);
}

static int get_effective_gl_total(uint32_t entityId, const char* trooperName, int nativeGlTotal) {
    CoopRemoteCfg* rc = find_coop_remote_cfg(entityId, false);
    if (rc && rc->valid && rc->primaryGl >= 0) {
        return 1 + clamp_int(rc->primaryGl, 0, MAX_GL_ROUNDS);
    }
    return get_trooper_gl_total(trooperName, nativeGlTotal);
}

static int get_effective_gear_total(uint32_t entityId, const char* trooperName, int gearIdx, GearItemKind kind, int nativeTotal) {
    CoopRemoteCfg* rc = find_coop_remote_cfg(entityId, false);
    if (rc && rc->valid) {
        int v = (gearIdx == 0) ? rc->utility1 :
                (gearIdx == 1) ? rc->utility2 :
                (gearIdx == 2) ? rc->support1 :
                (gearIdx == 3) ? rc->support2 : rc->support3;
        int hi = gear_max_for_kind(kind);
        if (v >= 0 && hi > 0) {
            int uiVal = clamp_int(v, gear_min_for_kind(kind), hi);
            return gear_is_launcher(kind) ? (1 + uiVal) : uiVal;
        }
    }
    return get_trooper_gear_total_count(trooperName, gearIdx, kind, nativeTotal);
}

static int get_effective_support_firearm_count(uint32_t entityId, const char* trooperName, bool isCyclic) {
    CoopRemoteCfg* rc = find_coop_remote_cfg(entityId, false);
    if (rc && rc->valid && rc->supportFirearm >= 0) {
        return clamp_int(rc->supportFirearm, 0, isCyclic ? MAX_RESERVE_SHELLS : MAX_SECONDARY_MAGS);
    }
    return get_trooper_support_firearm_count(trooperName, isCyclic);
}

static void apply_gl_count_to_firearm(FirearmAmmoState* st, const char* trooperName) {
    if (!st || !st->hasGl || !st->firearm) return;
    int glTotal = get_effective_gl_total(st->ownerId, trooperName, st->nativeGlMax);
    st->glMax = glTotal;
    st->glApplied = true;

    *(uint16_t*)((uint8_t*)st->firearm + g_offFirearmMagSizeProj) = (uint16_t)glTotal;
    int32_t* pQty = (int32_t*)((uint8_t*)st->firearm + g_offEqpQuantity);
    uint16_t curBullets = qty_get_bullets(*pQty);
    int32_t packed = qty_pack(curBullets, (uint16_t)glTotal);
    *pQty = packed;
    sync_human_client_slot_quantity(st->ownerId, st->slot, packed);
}

static int32_t get_mission_game_time(void) {
    if (g_offGameCommonTime < 0) return 1;
    void* gs = g_ppGameServer ? *g_ppGameServer : NULL;
    if (gs) return *(const int32_t*)((const uint8_t*)gs + g_offGameCommonTime);
    void* gc = g_ppGameClient ? *g_ppGameClient : NULL;
    if (gc) return *(const int32_t*)((const uint8_t*)gc + g_offGameCommonTime);
    return 0;
}

static bool is_mission_clock_started(void) {
    return get_mission_game_time() > 0;
}

static uint32_t compute_effective_cfg_hash(uint32_t entityId, const char* trooperName) {
    uint32_t h = 2166136261u;
    int vals[14] = {
        g_optDefaultPrimaryMags, g_optDefaultSecondaryMags, g_optDefaultShells,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1
    };
    CoopRemoteCfg* rc = find_coop_remote_cfg(entityId, false);
    if (rc && rc->valid) {
        vals[3]  = rc->primaryMags;
        vals[4]  = rc->primaryShells;
        vals[5]  = rc->secondaryMags;
        vals[6]  = rc->secondaryShells;
        vals[7]  = rc->primaryGl;
        vals[8]  = rc->utility1;
        vals[9]  = rc->utility2;
        vals[10] = rc->support1;
        vals[11] = rc->supportFirearm;
        vals[12] = rc->support2;
        vals[13] = rc->support3;
    } else if (trooperName && trooperName[0]) {
        load_trooper_cfg_from_ini(trooperName);
        TrooperReserveConfig* cfg = find_or_create_trooper_cfg(trooperName, false);
        if (cfg) {
            vals[3]  = cfg->primaryMags;
            vals[4]  = cfg->primaryShells;
            vals[5]  = cfg->secondaryMags;
            vals[6]  = cfg->secondaryShells;
            vals[7]  = cfg->primaryGl;
            vals[8]  = cfg->utility1;
            vals[9]  = cfg->utility2;
            vals[10] = cfg->support1;
            vals[11] = cfg->supportFirearm;
            vals[12] = cfg->support2;
            vals[13] = cfg->support3;
        }
    }
    for (int i = 0; i < 14; ++i) {
        h ^= (uint32_t)(vals[i] + 100);
        h *= 16777619u;
    }
    return h ? h : 1u;
}

/* Breaching shotguns (3-rd XML + closedBolt=1) hold 2 in tube + 1 in chamber = 3 loaded. */
static int32_t support_firearm_effective_mag_size(int32_t rawMagSize, bool isCyclic, bool closedBolt) {
    if (isCyclic && closedBolt && rawMagSize == 3) return 2;
    return rawMagSize;
}

static int support_firearm_template_max_loaded(const void* eqpTemplate, int32_t rawMagSize, bool isCyclic) {
    float cb = 0.0f;
    bool closedBolt = (eqpTemplate && modparams_get_float(eqpTemplate, "closedBolt", &cb) && cb > 0.5f);
    int32_t effMag = support_firearm_effective_mag_size(rawMagSize > 0 ? rawMagSize : 3, isCyclic, closedBolt);
    return (int)(effMag + (closedBolt ? 1 : 0));
}

static void apply_initial_reserve_to_state(FirearmAmmoState* st, const char* trooperName) {
    if (!st) return;
    bool isPrimary = (st->slot == (int32_t)g_slotPrimary);
    bool isSupport = is_support_slot_enum(st->slot);
    if (trooperName && trooperName[0]) {
        load_trooper_cfg_from_ini(trooperName);
        st->trooperNameResolved = true;
        strncpy(st->resolvedName, trooperName, sizeof(st->resolvedName) - 1);
        st->resolvedName[sizeof(st->resolvedName) - 1] = '\0';
    }
    st->appliedCfgHash = compute_effective_cfg_hash(st->ownerId, trooperName);
    int count = isSupport
        ? get_effective_support_firearm_count(st->ownerId, trooperName, st->isCyclic)
        : get_effective_reserve_count(st->ownerId, trooperName, isPrimary, st->isCyclic);
    if (isSupport && st->isCyclic && st->closedBolt && st->firearm) {
        int32_t maxLoaded = st->magSize + 1;
        *(uint16_t*)((uint8_t*)st->firearm + g_offFirearmMagSize) = (uint16_t)st->magSize;
        if (!st->hasBeenUsed || !is_mission_clock_started()) {
            int32_t* pQty = (int32_t*)((uint8_t*)st->firearm + g_offEqpQuantity);
            uint16_t curProjs = qty_get_projectiles(*pQty);
            int32_t packed = qty_pack((uint16_t)maxLoaded, curProjs);
            *pQty = packed;
            st->prevBullets = maxLoaded;
            sync_human_client_slot_quantity(st->ownerId, st->slot, packed);
        }
    }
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
    if (st->hasGl && (!st->hasBeenUsed || !is_mission_clock_started())) {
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
    if (gs->kind == GEAR_DRONE) {
        return (gs->droneRemaining > 0) ? gs->droneRemaining : 0;
    }
    int32_t rawQty = *(const int32_t*)((const uint8_t*)gs->equipment + g_offEqpQuantity);
    if (gear_uses_proj_qty(gs->kind)) {
        return (int)qty_get_projectiles(rawQty);
    }
    return (int)rawQty;
}

static void sync_drone_client_qty(const GearSlotState* gs) {
    if (!gs || gs->kind != GEAR_DRONE) return;
    int rem = (gs->droneRemaining > 0) ? gs->droneRemaining : 0;
    int32_t clientRaw = gs->droneUsesProjQty ? qty_pack(0, (uint16_t)rem) : (int32_t)rem;
    sync_human_client_slot_quantity(gs->ownerId, gs->slot, clientRaw);
}

static void apply_initial_gear_count(GearSlotState* gs, const char* trooperName) {
    if (!gs || !gs->equipment) return;
    if (trooperName && trooperName[0]) {
        load_trooper_cfg_from_ini(trooperName);
        gs->trooperNameResolved = true;
        strncpy(gs->resolvedName, trooperName, sizeof(gs->resolvedName) - 1);
        gs->resolvedName[sizeof(gs->resolvedName) - 1] = '\0';
    }
    gs->appliedCfgHash = compute_effective_cfg_hash(gs->ownerId, trooperName);
    int customTotal = get_effective_gear_total(gs->ownerId, trooperName, gs->gearIdx, gs->kind, gs->nativeMax);
    gs->customMax = customTotal;
    gs->prevQty = customTotal;
    if (gs->kind == GEAR_DRONE) {
        gs->droneRemaining = customTotal;
        *(int32_t*)((uint8_t*)gs->equipment + g_offEqpQuantity) = gs->droneNativeRawQty;
        sync_drone_client_qty(gs);
        return;
    }
    int32_t* pQty = (int32_t*)((uint8_t*)gs->equipment + g_offEqpQuantity);
    if (gear_uses_proj_qty(gs->kind)) {
        *(uint16_t*)((uint8_t*)gs->equipment + g_offFirearmMagSizeProj) = (uint16_t)customTotal;
        uint16_t curBullets = qty_get_bullets(*pQty);
        int32_t packed = qty_pack(curBullets, (uint16_t)customTotal);
        *pQty = packed;
        sync_human_client_slot_quantity(gs->ownerId, gs->slot, packed);
    } else {
        *pQty = (int32_t)customTotal;
        sync_human_client_slot_quantity(gs->ownerId, gs->slot, (int32_t)customTotal);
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
    int c = clamp_int(newVal, gear_min_for_kind(kind), hi);
    set_cfg_gear_field(cfg, gearIdx, c);
    save_trooper_cfg(cfg);
    refresh_unused_firearms_for_trooper(trooperName);
}

static void set_trooper_support_firearm_count(const char* trooperName, bool isCyclic, int newVal) {
    TrooperReserveConfig* cfg = find_or_create_trooper_cfg(trooperName, true);
    if (!cfg) return;
    cfg->supportFirearm = clamp_int(newVal, 0, isCyclic ? MAX_RESERVE_SHELLS : MAX_SECONDARY_MAGS);
    save_trooper_cfg(cfg);
    refresh_unused_firearms_for_trooper(trooperName);
}

static void clear_active_firearms(void) {
    memset(g_firearms, 0, sizeof(g_firearms));
    g_firearmCount = 0;
    memset(g_gearItems, 0, sizeof(g_gearItems));
    g_gearItemCount = 0;
    g_droneKeepActive = false;
    g_droneKeepHuman = NULL;
    g_droneKeepGs = NULL;
    g_droneUnequipSkipped = false;
    memset(g_coopRemoteCfgs, 0, sizeof(g_coopRemoteCfgs));
    g_coopRemoteCfgCount = 0;
    memset(g_coopSynced, 0, sizeof(g_coopSynced));
    g_coopSyncedCount = 0;
    g_coopOutHead = 0;
    g_coopOutTail = 0;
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

static void prune_dead_tracking_entries(void* gameServer) {
    if (!gameServer) {
        gameServer = (g_ppGameServer ? *g_ppGameServer : NULL);
    }
    if (!gameServer) return;
    void* hType = g_ppHumanServerType ? *g_ppHumanServerType : NULL;
    if (!hType) return;

    int dst = 0;
    for (int i = 0; i < g_firearmCount; ++i) {
        bool keep = false;
        void* h = pool_lookup(gameServer, g_firearms[i].ownerId, hType);
        if (h && is_human_server_tracked_trooper(h)) {
            int32_t sl = g_firearms[i].slot;
            if (sl >= 0 && sl < 27) {
                void** eqpSlots = (void**)((uint8_t*)h + g_offHumanServerInventory + g_offInvEquipment);
                if (eqpSlots[sl] == g_firearms[i].firearm) {
                    keep = true;
                }
            }
        }
        if (keep) {
            if (dst != i) g_firearms[dst] = g_firearms[i];
            dst++;
        }
    }
    g_firearmCount = dst;

    dst = 0;
    for (int i = 0; i < g_gearItemCount; ++i) {
        bool keep = false;
        void* h = pool_lookup(gameServer, g_gearItems[i].ownerId, hType);
        if (h && is_human_server_tracked_trooper(h)) {
            int32_t sl = g_gearItems[i].slot;
            if (sl >= 0 && sl < 27) {
                void** eqpSlots = (void**)((uint8_t*)h + g_offHumanServerInventory + g_offInvEquipment);
                if (eqpSlots[sl] == g_gearItems[i].equipment) {
                    keep = true;
                }
            }
        }
        if (keep) {
            if (dst != i) g_gearItems[dst] = g_gearItems[i];
            dst++;
        }
    }
    g_gearItemCount = dst;
}

static FirearmAmmoState* register_firearm_for_human(void* humanServer, void* firearm, uint32_t ownerId, int32_t slot) {
    if (!firearm || ownerId == 0) return NULL;

    FirearmAmmoState* existing = find_firearm_state(firearm);
    if (existing) {
        bool clockRunning = is_mission_clock_started();
        if (!clockRunning) {
            existing->hasBeenUsed = false;
        }
        if (!existing->hasBeenUsed) {
            const char* name = get_trooper_name_from_entity_id(ownerId);
            bool nameChanged = (name[0] != '\0') &&
                               (!existing->trooperNameResolved || _stricmp(existing->resolvedName, name) != 0);
            uint32_t curHash = compute_effective_cfg_hash(ownerId, name);
            bool cfgChanged = (curHash != existing->appliedCfgHash);
            bool glReset = false;
            if (existing->hasGl && existing->glApplied) {
                int32_t rq = *(const int32_t*)((const uint8_t*)existing->firearm + g_offEqpQuantity);
                int curGl = (int)qty_get_projectiles(rq);
                if (!clockRunning && curGl != existing->glMax) glReset = true;
            }
            bool supCapReset = false;
            if (is_support_slot_enum(existing->slot) && existing->isCyclic && existing->closedBolt && !clockRunning) {
                int32_t rq = *(const int32_t*)((const uint8_t*)existing->firearm + g_offEqpQuantity);
                int curB = (int)qty_get_bullets(rq);
                uint16_t curMagSz = *(const uint16_t*)((const uint8_t*)existing->firearm + g_offFirearmMagSize);
                if (curB != existing->magSize + 1 || (int32_t)curMagSz != existing->magSize) supCapReset = true;
            }
            if (nameChanged || cfgChanged || glReset || supCapReset) {
                apply_initial_reserve_to_state(existing, name);
                refresh_human_server_mobility_and_concealment(humanServer);
            }
        }
        if (is_support_slot_enum(existing->slot) && existing->isCyclic && existing->closedBolt) {
            uint16_t* pMagSz = (uint16_t*)((uint8_t*)existing->firearm + g_offFirearmMagSize);
            if ((int32_t)(*pMagSz) != existing->magSize) {
                *pMagSz = (uint16_t)existing->magSize;
            }
        }
        if (existing->hasGl || is_support_slot_enum(existing->slot)) {
            int32_t rq = *(const int32_t*)((const uint8_t*)existing->firearm + g_offEqpQuantity);
            sync_human_client_slot_quantity(ownerId, existing->slot, rq);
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

    if (g_firearmCount >= MAX_ACTIVE_FIREARMS) {
        prune_dead_tracking_entries(NULL);
        if (g_firearmCount >= MAX_ACTIVE_FIREARMS) return NULL;
    }

    bool isCyclic = template_is_cyclic_reload(firearm) || template_is_cyclic_reload(tmpl);
    bool closedBolt = (*(const uint8_t*)((const uint8_t*)firearm + g_offFirearmClosedBolt)) != 0;
    if (is_support_slot_enum(slot)) {
        magSize = support_firearm_effective_mag_size(magSize, isCyclic, closedBolt);
    }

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
    if (!equipment || ownerId == 0 || gearIdx < 0 || gearIdx >= NUM_GEAR_SLOTS) return NULL;

    GearSlotState* existing = find_gear_state(equipment);
    if (existing) {
        bool clockRunning = is_mission_clock_started();
        if (!clockRunning) {
            existing->hasBeenUsed = false;
        }
        if (existing->kind == GEAR_DRONE) {
            const char* name = get_trooper_name_from_entity_id(ownerId);
            bool nameChanged = (name[0] != '\0') &&
                               (!existing->trooperNameResolved || _stricmp(existing->resolvedName, name) != 0);
            uint32_t curHash = compute_effective_cfg_hash(ownerId, name);
            bool cfgChanged = (curHash != existing->appliedCfgHash);
            if (!existing->hasBeenUsed && (nameChanged || cfgChanged)) {
                apply_initial_gear_count(existing, name);
                refresh_human_server_mobility_and_concealment(humanServer);
                return existing;
            }
            if (!clockRunning) {
                existing->droneRemaining = existing->customMax;
                existing->prevQty = existing->customMax;
                if (*(const int32_t*)((const uint8_t*)existing->equipment + g_offEqpQuantity) != existing->droneNativeRawQty) {
                    *(int32_t*)((uint8_t*)existing->equipment + g_offEqpQuantity) = existing->droneNativeRawQty;
                }
            }
            sync_drone_client_qty(existing);
            return existing;
        }
        int cur = gear_read_cur_count(existing);
        if (!existing->hasBeenUsed) {
            const char* name = get_trooper_name_from_entity_id(ownerId);
            bool nameChanged = (name[0] != '\0') &&
                               (!existing->trooperNameResolved || _stricmp(existing->resolvedName, name) != 0);
            uint32_t curHash = compute_effective_cfg_hash(ownerId, name);
            bool cfgChanged = (curHash != existing->appliedCfgHash);
            if (nameChanged || cfgChanged) {
                apply_initial_gear_count(existing, name);
                refresh_human_server_mobility_and_concealment(humanServer);
                return existing;
            }
            if (!clockRunning) {
                /* During deploy/planning, NEVER mark used — always enforce customMax if engine reset it */
                if (cur != existing->customMax) {
                    apply_initial_gear_count(existing, name);
                    return existing;
                }
            } else {
                void* equipped = *(void**)((uint8_t*)humanServer + g_offHumanServerEquipped);
                bool genuineUse = (cur < existing->prevQty) &&
                                  (equipped == existing->equipment || cur != existing->nativeMax);
                if (genuineUse) {
                    existing->hasBeenUsed = true;
                } else if (cur == existing->nativeMax && existing->customMax != existing->nativeMax && equipped != existing->equipment) {
                    /* Engine reset m_quantity back to template default on deploy transition — restore customMax */
                    int32_t* pQty = (int32_t*)((uint8_t*)existing->equipment + g_offEqpQuantity);
                    if (gear_uses_proj_qty(existing->kind)) {
                        *(uint16_t*)((uint8_t*)existing->equipment + g_offFirearmMagSizeProj) = (uint16_t)existing->customMax;
                        *pQty = qty_pack(qty_get_bullets(*pQty), (uint16_t)existing->customMax);
                    } else {
                        *pQty = (int32_t)existing->customMax;
                    }
                    cur = existing->customMax;
                }
            }
        }
        existing->prevQty = cur;
        /* Always mirror live server quantity to Human_Client::m_inventory[slot].quantity
         * so radial wheel, tooltips, and GetUncommitedQuantityForItem stay 100% synced! */
        int32_t rawQty = *(const int32_t*)((const uint8_t*)existing->equipment + g_offEqpQuantity);
        sync_human_client_slot_quantity(ownerId, existing->slot, rawQty);
        return existing;
    }

    const void* tmpl = *(const void* const*)((const uint8_t*)equipment + g_offEqpTemplate);
    int32_t nativeMax = 0;
    GearItemKind kind = classify_gear_template(tmpl, &nativeMax);
    if (kind == GEAR_NONE || nativeMax <= 0) return NULL;
    if (g_gearItemCount >= MAX_ACTIVE_GEAR) {
        prune_dead_tracking_entries(NULL);
        if (g_gearItemCount >= MAX_ACTIVE_GEAR) return NULL;
    }

    GearSlotState* gs = &g_gearItems[g_gearItemCount++];
    memset(gs, 0, sizeof(*gs));
    gs->equipment = equipment;
    gs->ownerId = ownerId;
    gs->slot = (int32_t)gear_slot_enum(gearIdx);
    gs->gearIdx = gearIdx;
    gs->kind = kind;
    gs->nativeMax = nativeMax;
    gs->customMax = nativeMax;
    if (kind == GEAR_DRONE) {
        int32_t rq = *(const int32_t*)((const uint8_t*)equipment + g_offEqpQuantity);
        gs->droneUsesProjQty = (qty_get_projectiles(rq) > 0) ||
                               (*(const uint16_t*)((const uint8_t*)equipment + g_offFirearmMagSizeProj) > 0) ||
                               (template_get_gl_size(tmpl) > 0);
        gs->droneNativeRawQty = (rq != 0) ? rq : (gs->droneUsesProjQty ? qty_pack(0, 1) : 1);
        const char* tName = read_hashed_str((const uint8_t*)tmpl + g_offEqpTmplName);
        if (tName && tName[0]) {
            strncpy(gs->droneTmplName, tName, sizeof(gs->droneTmplName) - 1);
            gs->droneTmplName[sizeof(gs->droneTmplName) - 1] = '\0';
        }
    }

    const char* trooperName = get_trooper_name_from_entity_id(ownerId);
    if (kind == GEAR_DRONE && is_mission_clock_started()) {
        /* Mid-mission re-equip (e.g., Formation packing up Arachne's Deployable Barrier):
         * restore a single native deployable rather than duplicating back to customMax. */
        if (trooperName && trooperName[0]) {
            load_trooper_cfg_from_ini(trooperName);
            gs->trooperNameResolved = true;
            strncpy(gs->resolvedName, trooperName, sizeof(gs->resolvedName) - 1);
            gs->resolvedName[sizeof(gs->resolvedName) - 1] = '\0';
        }
        gs->appliedCfgHash = compute_effective_cfg_hash(ownerId, trooperName);
        gs->customMax = get_effective_gear_total(ownerId, trooperName, gearIdx, kind, nativeMax);
        gs->droneRemaining = (nativeMax > 0) ? nativeMax : 1;
        gs->prevQty = gs->droneRemaining;
        gs->hasBeenUsed = true;
        *(int32_t*)((uint8_t*)gs->equipment + g_offEqpQuantity) = gs->droneNativeRawQty;
        sync_drone_client_qty(gs);
        return gs;
    }
    apply_initial_gear_count(gs, trooperName);
    if (gs->trooperNameResolved) {
        refresh_human_server_mobility_and_concealment(humanServer);
    }
    return gs;
}

static void purge_stale_entries_for_human(void* humanServer, uint32_t ownerId) {
    if (!humanServer || ownerId == 0) return;
    prune_dead_tracking_entries(NULL);
    void** eqpSlots = (void**)((uint8_t*)humanServer + g_offHumanServerInventory + g_offInvEquipment);

    int dst = 0;
    for (int i = 0; i < g_firearmCount; ++i) {
        bool keep = true;
        if (g_firearms[i].ownerId == ownerId) {
            int32_t sl = g_firearms[i].slot;
            if (sl < 0 || sl >= 27 || eqpSlots[sl] != g_firearms[i].firearm) {
                keep = false;
            }
        }
        if (keep) {
            if (dst != i) g_firearms[dst] = g_firearms[i];
            dst++;
        }
    }
    g_firearmCount = dst;

    dst = 0;
    for (int i = 0; i < g_gearItemCount; ++i) {
        bool keep = true;
        if (g_gearItems[i].ownerId == ownerId) {
            int32_t sl = g_gearItems[i].slot;
            if (sl < 0 || sl >= 27 || eqpSlots[sl] != g_gearItems[i].equipment) {
                keep = false;
            }
        }
        if (keep) {
            if (dst != i) g_gearItems[dst] = g_gearItems[i];
            dst++;
        }
    }
    g_gearItemCount = dst;
}

static void ensure_human_firearms_tracked(void* humanServer) {
    if (!is_human_server_tracked_trooper(humanServer)) return;

    uint32_t hid = *(const uint32_t*)((const uint8_t*)humanServer + g_offEntityId);
    if (!is_mission_clock_started()) {
        purge_stale_entries_for_human(humanServer, hid);
    }
    void** eqpSlots = (void**)((uint8_t*)humanServer + g_offHumanServerInventory + g_offInvEquipment);

    /* Primary (1), Secondary (5), and SupportGear1/2/3 bullet firearms (e.g., Breacher Shotgun).
     * MOUNTED_GUN (17 / DShK) is never registered. */
    if (eqpSlots[g_slotPrimary]) {
        register_firearm_for_human(humanServer, eqpSlots[g_slotPrimary], hid, (int32_t)g_slotPrimary);
    }
    if (eqpSlots[g_slotSecondary]) {
        register_firearm_for_human(humanServer, eqpSlots[g_slotSecondary], hid, (int32_t)g_slotSecondary);
    }
    for (int s = 0; s < 3; ++s) {
        int64_t slot = support_slot_enum(s);
        if (slot < 0 || slot >= 27) continue;
        void* eqp = eqpSlots[slot];
        if (!eqp) continue;
        const void* tmpl = *(const void* const*)((const uint8_t*)eqp + g_offEqpTemplate);
        if (template_is_support_firearm(tmpl, NULL, NULL)) {
            register_firearm_for_human(humanServer, eqp, hid, (int32_t)slot);
        }
    }
    /* UtilityPouch1, UtilityPouch2, SupportGear1, SupportGear2, SupportGear3
     * (grenades / explosives / rocket & GL launchers / drones; bullet firearms handled above) */
    for (int g = 0; g < NUM_GEAR_SLOTS; ++g) {
        int64_t slot = gear_slot_enum(g);
        if (slot < 0 || slot >= 27) continue;
        void* eqp = eqpSlots[slot];
        if (!eqp) continue;
        const void* tmpl = *(const void* const*)((const uint8_t*)eqp + g_offEqpTemplate);
        if (is_support_slot_enum((int32_t)slot) && template_is_support_firearm(tmpl, NULL, NULL)) continue;
        register_gear_for_human(humanServer, eqp, hid, g);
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
    if (!get_effective_separate_mags(st->ownerId)) return st->reserveRounds > 0;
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
    if (!g_optEnabled || !is_human_server_tracked_trooper(humanServer)) return;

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
            priCount = get_effective_reserve_count(hid, name, true, priCyclic);
            int32_t glDef = 0;
            if (template_detect_ubgl(tmpl, &glDef)) {
                hasGl = true;
                nativeGlMax = (glDef > 0) ? glDef : 5;
                glCount = get_effective_gl_total(hid, name, nativeGlMax);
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
            secCount = get_effective_reserve_count(hid, name, false, secCyclic);
        }
    }

    GearItemKind gearKinds[NUM_GEAR_SLOTS] = {GEAR_NONE, GEAR_NONE, GEAR_NONE, GEAR_NONE, GEAR_NONE};
    int gearNative[NUM_GEAR_SLOTS] = {0, 0, 0, 0, 0};
    int gearCounts[NUM_GEAR_SLOTS] = {0, 0, 0, 0, 0};
    float gearWeights[NUM_GEAR_SLOTS] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    int gearTmplMob[NUM_GEAR_SLOTS] = {0, 0, 0, 0, 0};
    float gearTmplConc[NUM_GEAR_SLOTS] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    for (int g = 0; g < NUM_GEAR_SLOTS; ++g) {
        int64_t slot = gear_slot_enum(g);
        if (slot < 0 || slot >= 27) continue;
        void* eqp = eqpSlots[slot];
        if (!eqp) continue;
        const void* tmpl = *(const void* const*)((const uint8_t*)eqp + g_offEqpTemplate);
        int32_t nat = 0;
        GearItemKind k = classify_gear_template(tmpl, &nat);
        if (k != GEAR_NONE && nat > 0) {
            gearKinds[g] = k;
            gearNative[g] = nat;
            gearCounts[g] = get_effective_gear_total(hid, name, g, k, nat);
            gearWeights[g] = gear_item_weight_scale(tmpl, k);
            gearTmplMob[g] = template_get_mobility_pct(tmpl);
            gearTmplConc[g] = template_get_concealment_mod(tmpl);
        }
    }

    int extraMob = 0;
    float extraConceal = 0.0f;
    for (int s = 0; s < 3; ++s) {
        int64_t slot = support_slot_enum(s);
        if (slot < 0 || slot >= 27 || !eqpSlots[slot]) continue;
        const void* tmpl = *(const void* const*)((const uint8_t*)eqpSlots[slot] + g_offEqpTemplate);
        int32_t magSz = 0;
        bool isCyc = false;
        if (!template_is_support_firearm(tmpl, &magSz, &isCyc)) continue;
        int cnt = get_effective_support_firearm_count(hid, name, isCyc);
        if (isCyc) {
            int diff = cnt - BASELINE_SUPPORT_SHELLS;
            if (g_optMobImpact) extraMob -= (int)roundf((float)diff * g_optMobPerShell);
            if (g_optConcealImpact) extraConceal -= (float)diff * g_optConcealPerShell;
        } else {
            float refDiff = ((float)(cnt * magSz) - (float)BASELINE_SECONDARY_ROUNDS) / (float)BASELINE_SECONDARY_REF_MAG;
            if (g_optMobImpact) extraMob -= (int)roundf(refDiff * g_optMobPerSecMag);
            if (g_optConcealImpact) extraConceal -= refDiff * g_optConcealPerSecMag;
        }
        break;
    }

    if (outMobDelta) {
        *outMobDelta = compute_mobility_delta_for_loadout(hasPri, priCyclic, priCount, priMagSize, hasGl, nativeGlMax, glCount, hasSec, secCyclic, secCount, secMagSize, gearKinds, gearNative, gearCounts, gearWeights, gearTmplMob) + extraMob;
    }
    if (outConcealDelta) {
        *outConcealDelta = compute_concealment_delta_for_loadout(hasPri, priCyclic, priCount, priMagSize, hasGl, nativeGlMax, glCount, hasSec, secCyclic, secCount, secMagSize, gearKinds, gearNative, gearCounts, gearWeights, gearTmplMob, gearTmplConc) + extraConceal;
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
        DK2ML_SetResult(regs, 0);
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

static void cancel_firearm_reload(void* firearm) {
    if (!firearm) return;
    if (g_fnFirearmCancelReload) {
        g_fnFirearmCancelReload(firearm);
        return;
    }
    *(uint8_t*)((uint8_t*)firearm + g_offFirearmCyclicReloading) = 0;
    *(int32_t*)((uint8_t*)firearm + g_offEqpState) = (int32_t)g_stateReloadToReadied;
    *(int32_t*)((uint8_t*)firearm + g_offEqpStateNext) = (int32_t)g_stateReadied;
    *(int32_t*)((uint8_t*)firearm + g_offEqpStateTimer) = 0;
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

    if (newBullets < st->prevBullets && is_mission_clock_started()) {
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
            if (st->reserveRounds <= 0 && newState == (int32_t)g_stateReloading) {
                cancel_firearm_reload(firearm);
            }
        }
        return;
    }

    if ((st->prevState == (int32_t)g_stateReloading || newState == (int32_t)g_stateReloading || is_mission_clock_started()) && !st->reloadConsumed && newBullets > st->prevBullets) {
        st->reloadConsumed = true;
        st->hasBeenUsed = true;
        int32_t startBullets = st->prevBullets;
        int32_t finalBullets = newBullets;

        bool useSep = get_effective_separate_mags(st->ownerId);
        if (useSep) {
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
                       st->slot, useSep ? "separate_mags" : "pooled_cod",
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

static int hook_human_get_speed_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = g_optEnabled ? DK2ML_Arg(regs, 0) : 0;
    return DK2ML_CALL_ORIGINAL;
}

static void hook_human_get_move_speed_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* human = (void*)(uintptr_t)regs->scratch[0];
    if (!human || !g_optEnabled) return;
    int mobDelta = 0;
    compute_human_server_loadout_deltas(human, &mobDelta, NULL);
    if (mobDelta == 0) return;
    float spd = DK2ML_ResultFloat(regs);
    if (!isfinite(spd) || spd <= 0.0f) return;
    float mul = clamp_float(1.0f + (float)mobDelta / 100.0f, 0.25f, 2.0f);
    DK2ML_SetResultFloat(regs, spd * mul);
    if (!g_loggedFirstMobility) {
        g_loggedFirstMobility = true;
        g_api->Log("Applied in-mission move speed fallback delta=%+d%% (mul=%.2f)", mobDelta, mul);
    }
}

static void hook_human_get_turn_speed_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* human = (void*)(uintptr_t)regs->scratch[0];
    if (!human || !g_optEnabled) return;
    int mobDelta = 0;
    compute_human_server_loadout_deltas(human, &mobDelta, NULL);
    if (mobDelta == 0) return;
    float spd = DK2ML_ResultFloat(regs);
    if (!isfinite(spd) || spd <= 0.0f) return;
    float mul = clamp_float(1.0f + (float)(mobDelta / 2) / 100.0f, 0.35f, 2.0f);
    DK2ML_SetResultFloat(regs, spd * mul);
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

    const char* gearNames[NUM_GEAR_SLOTS];
    uint32_t gearHashes[NUM_GEAR_SLOTS];
    bool gearChanged = false;
    for (int g = 0; g < NUM_GEAR_SLOTS; ++g) {
        int64_t slot = gear_slot_enum(g);
        if (slot < 0 || slot >= 27) {
            gearNames[g] = "";
            gearHashes[g] = 0;
            continue;
        }
        const uint8_t* ge = invBase + (size_t)slot * g_szStaticStr48;
        gearNames[g] = (const char*)(ge + g_offStaticStr48Buf);
        gearHashes[g] = *(const uint32_t*)(ge + g_offStaticStr48Hash);
        if (g_custCache.gear[g].hash != gearHashes[g] ||
            strcmp(g_custCache.gear[g].name, gearNames[g]) != 0) {
            gearChanged = true;
        }
    }
    const char* supNames[3];
    uint32_t supHashes[3];
    for (int s = 0; s < 3; ++s) {
        const uint8_t* se = invBase + (size_t)support_slot_enum(s) * g_szStaticStr48;
        supNames[s] = (const char*)(se + g_offStaticStr48Buf);
        supHashes[s] = *(const uint32_t*)(se + g_offStaticStr48Hash);
        if (g_custCache.supGun[s].hash != supHashes[s] ||
            strcmp(g_custCache.supGun[s].name, supNames[s]) != 0) {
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

    for (int g = 0; g < NUM_GEAR_SLOTS; ++g) {
        g_custCache.gear[g].hash = gearHashes[g];
        strncpy(g_custCache.gear[g].name, gearNames[g], sizeof(g_custCache.gear[g].name) - 1);
        g_custCache.gear[g].name[sizeof(g_custCache.gear[g].name) - 1] = '\0';
        const void* gt = lookup_equipment_template(gearHashes[g], gearNames[g]);
        int32_t nat = 0;
        g_custCache.gear[g].kind = classify_gear_template(gt, &nat);
        g_custCache.gear[g].nativeCount = nat;
        g_custCache.gear[g].weightScale = gear_item_weight_scale(gt, g_custCache.gear[g].kind);
        g_custCache.gear[g].tmplMob = template_get_mobility_pct(gt);
        g_custCache.gear[g].tmplConc = template_get_concealment_mod(gt);
    }
    for (int s = 0; s < 3; ++s) {
        g_custCache.supGun[s].hash = supHashes[s];
        strncpy(g_custCache.supGun[s].name, supNames[s], sizeof(g_custCache.supGun[s].name) - 1);
        g_custCache.supGun[s].name[sizeof(g_custCache.supGun[s].name) - 1] = '\0';
        const void* st = lookup_equipment_template(supHashes[s], supNames[s]);
        int32_t magSz = 0;
        bool cyc = false;
        g_custCache.supGun[s].valid = template_is_support_firearm(st, &magSz, &cyc);
        g_custCache.supGun[s].magSize = magSz;
        g_custCache.supGun[s].cyclic = cyc;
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

    GearItemKind gearKinds[NUM_GEAR_SLOTS] = {GEAR_NONE, GEAR_NONE, GEAR_NONE, GEAR_NONE, GEAR_NONE};
    int gearNative[NUM_GEAR_SLOTS] = {0, 0, 0, 0, 0};
    int gearCounts[NUM_GEAR_SLOTS] = {0, 0, 0, 0, 0};
    float gearWeights[NUM_GEAR_SLOTS] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    int gearTmplMob[NUM_GEAR_SLOTS] = {0, 0, 0, 0, 0};
    float gearTmplConc[NUM_GEAR_SLOTS] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    for (int g = 0; g < NUM_GEAR_SLOTS; ++g) {
        if (g_custCache.gear[g].kind != GEAR_NONE && g_custCache.gear[g].nativeCount > 0) {
            gearKinds[g] = g_custCache.gear[g].kind;
            gearNative[g] = g_custCache.gear[g].nativeCount;
            gearCounts[g] = get_trooper_gear_total_count(name, g, gearKinds[g], gearNative[g]);
            gearWeights[g] = g_custCache.gear[g].weightScale;
            gearTmplMob[g] = g_custCache.gear[g].tmplMob;
            gearTmplConc[g] = g_custCache.gear[g].tmplConc;
        }
    }

    int extraMob = 0;
    float extraConceal = 0.0f;
    for (int s = 0; s < 3; ++s) {
        if (!g_custCache.supGun[s].valid) continue;
        int cnt = get_trooper_support_firearm_count(name, g_custCache.supGun[s].cyclic);
        if (g_custCache.supGun[s].cyclic) {
            int diff = cnt - BASELINE_SUPPORT_SHELLS;
            if (g_optMobImpact) extraMob -= (int)roundf((float)diff * g_optMobPerShell);
            if (g_optConcealImpact) extraConceal -= (float)diff * g_optConcealPerShell;
        } else {
            float refDiff = ((float)(cnt * g_custCache.supGun[s].magSize) - (float)BASELINE_SECONDARY_ROUNDS) / (float)BASELINE_SECONDARY_REF_MAG;
            if (g_optMobImpact) extraMob -= (int)roundf(refDiff * g_optMobPerSecMag);
            if (g_optConcealImpact) extraConceal -= refDiff * g_optConcealPerSecMag;
        }
        break;
    }

    if (outMobDelta) {
        *outMobDelta = compute_mobility_delta_for_loadout(hasPri, priCyclic, priCount, g_custCache.primaryMagSize, hasGl, nativeGlMax, glCount, hasSec, secCyclic, secCount, g_custCache.secondaryMagSize, gearKinds, gearNative, gearCounts, gearWeights, gearTmplMob) + extraMob;
    }
    if (outConcealDelta) {
        *outConcealDelta = compute_concealment_delta_for_loadout(hasPri, priCyclic, priCount, g_custCache.primaryMagSize, hasGl, nativeGlMax, glCount, hasSec, secCyclic, secCount, g_custCache.secondaryMagSize, gearKinds, gearNative, gearCounts, gearWeights, gearTmplMob, gearTmplConc) + extraConceal;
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

/* v1.15 fallback when EquipmentHelpers::GetTotalMobilityPercent is inlined:
 * hook UpdateStatsBar(GUI::Item* pBarsParent, int currentPercent, int newPercent, bool bMin1Bar) */
static int hook_update_stats_bar_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    if (!g_optEnabled) return DK2ML_CALL_ORIGINAL;
    void* pBarsParent = (void*)DK2ML_Arg(regs, 0);
    if (!pBarsParent) return DK2ML_CALL_ORIGINAL;
    void* tr = get_active_customize_trooper();
    if (!tr) return DK2ML_CALL_ORIGINAL;
    void* gameGui = g_ppGameGUI ? *g_ppGameGUI : NULL;
    void* custScreen = gameGui ? *(void**)((uint8_t*)gameGui + g_offGameGuiCustScreen) : NULL;
    if (!custScreen) return DK2ML_CALL_ORIGINAL;
    void* mobStats = g_api->GuiFind(custScreen, "#mobility_stats");
    if (pBarsParent != mobStats) return DK2ML_CALL_ORIGINAL;

    g_mobHookCalls++;
    int mobDelta = 0;
    compute_customize_trooper_deltas(tr, &mobDelta, NULL);

    int32_t curPct = (int32_t)(regs->rdx & 0xFFFFFFFFu);
    int32_t newPct = (int32_t)(regs->r8 & 0xFFFFFFFFu);
    if (!g_loggedCustMob) {
        g_loggedCustMob = true;
        g_api->Log("Customize UpdateStatsBar(#mobility_stats) observed (cur=%d%%, new=%d%%, delta=%+d%%)", curPct, newPct, mobDelta);
    }
    if (mobDelta != 0) {
        int32_t adjCur = clamp_int(curPct + mobDelta, 1, 200);
        int32_t adjNew = clamp_int(newPct + mobDelta, 1, 200);
        regs->rdx = (uint64_t)(uint32_t)adjCur;
        regs->r8  = (uint64_t)(uint32_t)adjNew;
        if (!g_loggedCustMobApplied) {
            g_loggedCustMobApplied = true;
            g_api->Log("Customize Mobility bar updated via UpdateStatsBar: %d%% -> %d%% (delta=%+d%%)", curPct, adjCur, mobDelta);
        }
    }
    return DK2ML_CALL_ORIGINAL;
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

static void* find_squad_for_trooper(const void* rosterTrooper);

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

    const char* method = "Customize_OnEvent(HOVER_END)";
    if (g_mobHookCalls == before && rosterTrooper) {
        if (g_fnCustomizeUpdateEqpStats) {
            g_fnCustomizeUpdateEqpStats(rosterTrooper, find_squad_for_trooper(rosterTrooper), NULL);
            method = "Customize_UpdateEquipmentRelatedStats";
        } else if (g_fnCustomizeOnTrooperSelectedCall) {
            g_fnCustomizeOnTrooperSelectedCall(gameGui, rosterTrooper);
            method = "Customize_OnTrooperSelected";
        }
    }

    if (!g_loggedStatsRefreshMethod) {
        g_loggedStatsRefreshMethod = true;
        g_api->Log("Live stats refresh triggered (method=%s, mobCallsDelta=%u)",
                   method, g_mobHookCalls - before);
    }

    g_inRefreshStats = false;
}

static void refresh_squad_snapshot(void* tr);
static void refresh_loadout_value_texts(void* tr);
static void* find_squad_for_trooper(const void* rosterTrooper);
static uint64_t hash_trooper_equipment(const void* rosterTrooper);
static bool same_section_family(const char* clsA, const char* clsB);

/* --- Managed Paste Tracking (Optional RAC.LoadoutCounts Integration API) --- */
#define MAX_MANAGED_PASTES 64
#define MANAGED_PASTE_DEFERRED_MS 2000u

typedef struct ManagedPasteEntry {
    const void* trooper;
    int32_t     depth;
    uint32_t    endTick;
} ManagedPasteEntry;

static ManagedPasteEntry g_managedPastes[MAX_MANAGED_PASTES];

static bool is_trooper_managed_paste_active(const void* trooper) {
    if (!trooper) return false;
    for (int i = 0; i < MAX_MANAGED_PASTES; ++i) {
        if (g_managedPastes[i].trooper == trooper && g_managedPastes[i].depth > 0) {
            return true;
        }
    }
    return false;
}

static bool is_trooper_managed_paste(const void* trooper) {
    if (!trooper) return false;
    uint32_t now = GetTickCount();
    for (int i = 0; i < MAX_MANAGED_PASTES; ++i) {
        if (g_managedPastes[i].trooper != trooper) continue;
        if (g_managedPastes[i].depth > 0) return true;
        if (g_managedPastes[i].endTick != 0 &&
            (uint32_t)(now - g_managedPastes[i].endTick) <= MANAGED_PASTE_DEFERRED_MS) {
            return true;
        }
    }
    return false;
}

static void sync_squad_snapshot_for_trooper(const void* trooper) {
    if (!trooper) return;
    void* sq = find_squad_for_trooper(trooper);
    if (!sq) return;
    if (g_squadSnap.squadPtr != sq) {
        refresh_squad_snapshot((void*)trooper);
        return;
    }
    int32_t n = *(const int32_t*)((const uint8_t*)sq + g_offSquadNumRoster);
    if (n > 32) n = 32;
    if (n != g_squadSnap.count) {
        refresh_squad_snapshot((void*)trooper);
        return;
    }
    const uint8_t* base = (const uint8_t*)sq + g_offSquadRoster;
    for (int i = 0; i < n; ++i) {
        const uint8_t* m = base + (size_t)i * g_szRosterTrooper;
        if ((const void*)m == trooper) {
            g_squadSnap.hashes[i] = hash_trooper_equipment(m);
            return;
        }
    }
}

static void copy_trooper_cfg(const char* srcName, const char* dstName) {
    if (!srcName || !srcName[0] || !dstName || !dstName[0] || _stricmp(srcName, dstName) == 0) return;
    load_trooper_cfg_from_ini(srcName);
    TrooperReserveConfig* srcCfg = find_or_create_trooper_cfg(srcName, false);
    TrooperReserveConfig* dstCfg = find_or_create_trooper_cfg(dstName, true);
    if (!dstCfg) return;
    dstCfg->primaryMags     = srcCfg ? srcCfg->primaryMags     : -1;
    dstCfg->primaryShells   = srcCfg ? srcCfg->primaryShells   : -1;
    dstCfg->secondaryMags   = srcCfg ? srcCfg->secondaryMags   : -1;
    dstCfg->secondaryShells = srcCfg ? srcCfg->secondaryShells : -1;
    dstCfg->primaryGl       = srcCfg ? srcCfg->primaryGl       : -1;
    dstCfg->utility1        = srcCfg ? srcCfg->utility1        : -1;
    dstCfg->utility2        = srcCfg ? srcCfg->utility2        : -1;
    dstCfg->support1        = srcCfg ? srcCfg->support1        : -1;
    dstCfg->support2        = srcCfg ? srcCfg->support2        : -1;
    dstCfg->support3        = srcCfg ? srcCfg->support3        : -1;
    dstCfg->supportFirearm  = srcCfg ? srcCfg->supportFirearm  : -1;
    save_trooper_cfg(dstCfg);
    refresh_unused_firearms_for_trooper(dstName);
}

static int hook_customize_on_paste_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* gameGui = (void*)DK2ML_Arg(regs, 0);
    bool applyAll = (DK2ML_Arg(regs, 1) & 0xFFu) != 0;
    regs->scratch[0] = (uint64_t)(uintptr_t)gameGui;
    regs->scratch[1] = applyAll ? 1u : 0u;
    if (gameGui && g_optEnabled) {
        void* dstTr = *(void**)((uint8_t*)gameGui + g_offGameGuiCustSel);
        void* srcTr = *(void**)((uint8_t*)gameGui + g_offGameGuiCustCopied);
        void* snapTr = dstTr ? dstTr : srcTr;
        if (snapTr) refresh_squad_snapshot(snapTr);
    }
    return DK2ML_CALL_ORIGINAL;
}

static void hook_customize_on_paste_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* gameGui = (void*)(uintptr_t)regs->scratch[0];
    bool applyAll = (regs->scratch[1] != 0);
    if (!gameGui || !g_optEnabled) return;

    void* dstTr = *(void**)((uint8_t*)gameGui + g_offGameGuiCustSel);
    void* srcTr = *(void**)((uint8_t*)gameGui + g_offGameGuiCustCopied);
    if (!srcTr) return;

    const char* srcName = get_trooper_name_from_roster(srcTr);
    if (!srcName[0]) return;

    int pastedCount = 0;
    if (dstTr && dstTr != srcTr && !is_trooper_managed_paste(dstTr)) {
        const char* dstName = get_trooper_name_from_roster(dstTr);
        if (dstName[0]) {
            copy_trooper_cfg(srcName, dstName);
            pastedCount++;
        }
    }

    if (applyAll) {
        void* sq = find_squad_for_trooper(dstTr ? dstTr : srcTr);
        if (sq) {
            int32_t n = *(const int32_t*)((const uint8_t*)sq + g_offSquadNumRoster);
            if (n > 32) n = 32;
            const uint8_t* base = (const uint8_t*)sq + g_offSquadRoster;
            const char* srcCls = (g_offTrooperClassName >= 0) ? read_static_str48((const uint8_t*)srcTr + g_offTrooperClassName) : "";
            uint64_t srcHash = hash_trooper_equipment(srcTr);
            for (int i = 0; i < n; ++i) {
                const uint8_t* m = base + (size_t)i * g_szRosterTrooper;
                if ((const void*)m == srcTr || (const void*)m == dstTr) continue;
                if (is_trooper_managed_paste(m)) continue;
                uint64_t mh = hash_trooper_equipment(m);
                bool changed = (g_squadSnap.squadPtr == sq && i < g_squadSnap.count && mh != g_squadSnap.hashes[i]);
                const char* mCls = (g_offTrooperClassName >= 0) ? read_static_str48(m + g_offTrooperClassName) : "";
                bool sameTarget = (mh == srcHash) || same_section_family(srcCls, mCls);
                if (changed || sameTarget) {
                    const char* mName = get_trooper_name_from_roster(m);
                    if (mName[0]) {
                        copy_trooper_cfg(srcName, mName);
                        pastedCount++;
                    }
                }
            }
        }
        if (pastedCount > 0) {
            g_api->Log("Paste-All synced RAC counts from '%s' to %d troopers", srcName, pastedCount);
        }
    }

    if (dstTr) {
        refresh_loadout_value_texts(dstTr);
        trigger_customize_stats_refresh(dstTr);
    }
    if (dstTr || srcTr) refresh_squad_snapshot(dstTr ? dstTr : srcTr);
}

/* --- Hook: GameGUI::OpenWaypointMenu (Update Radial Action Wheel Counters X/Y) --- */

static const char* read_static_text_str(const void* staticText) {
    if (!staticText || g_offStaticTextText < 0) return "";
    const char* s = *(const char* const*)((const uint8_t*)staticText + g_offStaticTextText);
    return s ? s : "";
}

static void coop_guest_apply_synced_to_client_inventory(uint32_t entityId, const CoopSyncedTrooper* cs);

static void sync_human_server_inventory_to_client(void* hs, uint32_t ownerId) {
    if (!is_human_server_tracked_trooper(hs) || ownerId == 0) return;
    ensure_human_firearms_tracked(hs);
    void** eqpSlots = (void**)((uint8_t*)hs + g_offHumanServerInventory + g_offInvEquipment);
    if (eqpSlots[g_slotPrimary]) {
        FirearmAmmoState* st = find_firearm_state(eqpSlots[g_slotPrimary]);
        if (st && st->hasGl) {
            int32_t rq = *(const int32_t*)((const uint8_t*)st->firearm + g_offEqpQuantity);
            sync_human_client_slot_quantity(ownerId, (int32_t)g_slotPrimary, rq);
        }
    }
    for (int g = 0; g < NUM_GEAR_SLOTS; ++g) {
        int32_t slot = (int32_t)gear_slot_enum(g);
        if (slot < 0 || slot >= 27 || !eqpSlots[slot]) continue;
        GearSlotState* gs = find_gear_state(eqpSlots[slot]);
        if (gs) {
            if (gs->kind == GEAR_DRONE) {
                sync_drone_client_qty(gs);
            } else {
                int32_t rq = *(const int32_t*)((const uint8_t*)gs->equipment + g_offEqpQuantity);
                sync_human_client_slot_quantity(ownerId, slot, rq);
            }
        }
    }
    for (int s = 0; s < 3; ++s) {
        int64_t sl = support_slot_enum(s);
        if (sl < 0 || sl >= 27 || !eqpSlots[sl]) continue;
        FirearmAmmoState* fst = find_firearm_state(eqpSlots[sl]);
        if (fst) {
            int32_t rq = *(const int32_t*)((const uint8_t*)fst->firearm + g_offEqpQuantity);
            sync_human_client_slot_quantity(ownerId, (int32_t)sl, rq);
        }
    }
}

static int hook_open_waypoint_menu_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    if (!g_optEnabled) {
        regs->scratch[0] = 0;
        regs->scratch[1] = 0;
        return DK2ML_CALL_ORIGINAL;
    }
    /* Exact PDB signature: void GameGUI::OpenWaypointMenu(const ActionWP_Client* wp, eOpenWaypointsType) */
    void* gameGui = (void*)DK2ML_Arg(regs, 0);
    const void* wp = (const void*)DK2ML_Arg(regs, 1);
    regs->scratch[0] = (uint64_t)(uintptr_t)gameGui;
    regs->scratch[1] = (uint64_t)(uintptr_t)wp;

    /* Sync Human_Client::m_inventory quantities BEFORE OpenWaypointMenu calls
     * GetUncommitedQuantityForItem so the numerator is always 100% accurate
     * (in both Single-Player/Host and Co-op Guest)! */
    uint32_t ownerId = 0;
    if (wp) {
        ownerId = *(const uint32_t*)((const uint8_t*)wp + g_offActionWpAction + g_offActionWpOwnerId);
    }
    if (ownerId != 0) {
        void* gameServer = g_ppGameServer ? *g_ppGameServer : NULL;
        if (gameServer) {
            void* hs = pool_lookup(gameServer, ownerId, g_ppHumanServerType ? *g_ppHumanServerType : NULL);
            sync_human_server_inventory_to_client(hs, ownerId);
        } else {
            CoopSyncedTrooper* cs = find_coop_synced(ownerId, false);
            if (cs && cs->valid) {
                coop_guest_apply_synced_to_client_inventory(ownerId, cs);
            }
        }
    }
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
        case GEAR_DRONE:         return (int32_t)g_actionRocketLauncher;
        case GEAR_GLOWSTICK:     return (int32_t)g_actionThrowGrenade;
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

static void format_support_ammo_counter(char* buf, size_t cap, int curL, int maxL, int dispR, bool applyHide) {
    if (curL > maxL) curL = maxL;
    if (applyHide && g_optEnabled) {
        if (g_optHideHudCurrentAmmo && g_optHideHudReserve) {
            buf[0] = '\0';
            return;
        }
        if (g_optHideHudCurrentAmmo) {
            snprintf(buf, cap, "[%d]", dispR);
            return;
        }
        if (g_optHideHudReserve) {
            snprintf(buf, cap, "%d/%d", curL, maxL);
            return;
        }
    }
    snprintf(buf, cap, "%d/%d [%d]", curL, maxL, dispR);
}

static void patch_waypoint_menu_button_for_support_firearm(void* const* btns, bool* btnClaimed, int nBtns,
                                                           int curLoaded, int maxLoaded, int dispReserve,
                                                           uint32_t ownerId) {
    for (int i = 0; i < nBtns; ++i) {
        if (!btns[i] || btnClaimed[i]) continue;
        if (!button_matches_action_type(btns[i], (int32_t)g_actionBreacherShotgun)) continue;
        void* qtyItem = g_api->GuiFind(btns[i], "#quantity");
        if (!qtyItem || !is_gui_item_visible(qtyItem)) continue;

        const char* curTxt = read_static_text_str(qtyItem);
        int dispCur = curLoaded;
        if (curTxt && curTxt[0] && strchr(curTxt, '/') != NULL) {
            int parsedCur = -1;
            if (sscanf(curTxt, "%d/", &parsedCur) == 1 && parsedCur >= 0) {
                dispCur = (parsedCur <= maxLoaded) ? parsedCur : maxLoaded;
            }
        }
        char newText[32];
        format_support_ammo_counter(newText, sizeof(newText), dispCur, maxLoaded, dispReserve, true);
        if (strcmp(curTxt, newText) != 0) {
            g_fnStaticTextChangeText(qtyItem, newText);
            if (!g_loggedGlWheel) {
                g_loggedGlWheel = true;
                g_api->Log("Updated Breacher Shotgun radial counter (trooper=%u, old='%s' -> '%s')", ownerId, curTxt, newText);
            }
        }
        btnClaimed[i] = true;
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
    void* menuParent = g_api->GuiFind(wpMenu, "#menu_parent");
    if (!menuParent) return;

    void* btns[32];
    bool btnClaimed[32];
    memset(btnClaimed, 0, sizeof(btnClaimed));
    int nBtns = g_api->GuiChildren(menuParent, btns, 32);
    if (nBtns > 32) nBtns = 32;
    if (nBtns <= 0) return;

    if (!gameServer) {
        /* Co-op Guest path: patch radial wheel counters from host-synced state */
        CoopSyncedTrooper* cs = find_coop_synced(ownerId, false);
        void* gameClient = g_ppGameClient ? *g_ppGameClient : NULL;
        void* hc = (gameClient && g_ppHumanClientType) ? pool_lookup(gameClient, ownerId, *g_ppHumanClientType) : NULL;
        if (!cs || !cs->valid || !hc || g_szEqpClient == 0) return;

        uint8_t* invBase = (uint8_t*)hc + g_offHumanClientInventory;
        const void* priTmpl = *(const void* const*)(invBase + (size_t)g_slotPrimary * g_szEqpClient + g_offEqpClientItem);
        int32_t natGl = 0;
        if (priTmpl && template_detect_ubgl(priTmpl, &natGl) && cs->glMax >= 0) {
            if (natGl <= 0) natGl = 5;
            int curGl = (cs->glCur >= 0) ? cs->glCur : cs->glMax;
            patch_waypoint_menu_button_for_item(btns, btnClaimed, nBtns,
                                                (int32_t)g_actionGrenadeLauncher,
                                                curGl, natGl, cs->glMax, ownerId);
        }
        for (int g = 0; g < NUM_GEAR_SLOTS; ++g) {
            if (cs->gearMax[g] < 0) continue;
            int32_t slot = (int32_t)gear_slot_enum(g);
            if (slot < 0 || slot >= 27) continue;
            const void* gt = *(const void* const*)(invBase + (size_t)slot * g_szEqpClient + g_offEqpClientItem);
            int32_t nat = 0;
            GearItemKind k = classify_gear_template(gt, &nat);
            if (k == GEAR_NONE || nat <= 0) continue;
            int curVal = (cs->gearCur[g] >= 0) ? cs->gearCur[g] : cs->gearMax[g];
            patch_waypoint_menu_button_for_item(btns, btnClaimed, nBtns,
                                                gear_kind_action_type(k),
                                                curVal, nat, cs->gearMax[g], ownerId);
        }
        if (cs->supSlot >= 0 && cs->supSlot < 27) {
            const void* st = *(const void* const*)(invBase + (size_t)cs->supSlot * g_szEqpClient + g_offEqpClientItem);
            int32_t rawQ = *(const int32_t*)(invBase + (size_t)cs->supSlot * g_szEqpClient + g_offEqpClientQty);
            int32_t rawMag = st ? template_get_mag_size(st) : 3;
            int maxLoaded = support_firearm_template_max_loaded(st, rawMag, cs->supCyclic);
            int curLoaded = (int)qty_get_bullets(rawQ);
            if (curLoaded > maxLoaded) curLoaded = maxLoaded;
            int dispRes = (!cs->supCyclic && cs->separateMags) ? cs->supMags : cs->supRounds;
            patch_waypoint_menu_button_for_support_firearm(btns, btnClaimed, nBtns,
                                                           curLoaded, maxLoaded, dispRes, ownerId);
        }
        return;
    }

    void* human = pool_lookup(gameServer, ownerId, g_ppHumanServerType ? *g_ppHumanServerType : NULL);
    if (!human) return;

    ensure_human_firearms_tracked(human);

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

    /* 2. UtilityPouch1, UtilityPouch2, SupportGear1, SupportGear2, SupportGear3 */
    for (int g = 0; g < NUM_GEAR_SLOTS; ++g) {
        int32_t slot = (int32_t)gear_slot_enum(g);
        if (slot < 0 || slot >= 27) continue;
        void* eqp = eqpSlots[slot];
        if (!eqp) continue;
        GearSlotState* gs = find_gear_state(eqp);
        if (!gs) continue;
        int curVal = gear_read_cur_count(gs);
        patch_waypoint_menu_button_for_item(btns, btnClaimed, nBtns,
                                            gear_kind_action_type(gs->kind),
                                            curVal, gs->nativeMax, gs->customMax, ownerId);
    }

    /* 3. SupportGear1/2/3 Breaching Shotguns / Support Firearms: show loaded (cur/max) + [reserve] */
    for (int s = 0; s < 3; ++s) {
        int64_t sl = support_slot_enum(s);
        if (sl < 0 || sl >= 27 || !eqpSlots[sl]) continue;
        FirearmAmmoState* fst = find_firearm_state(eqpSlots[sl]);
        if (!fst) continue;
        int32_t rawQty = *(const int32_t*)((const uint8_t*)fst->firearm + g_offEqpQuantity);
        int curLoaded = (int)qty_get_bullets(rawQty);
        int maxLoaded = fst->magSize + (fst->closedBolt ? 1 : 0);
        bool useSep = get_effective_separate_mags(ownerId);
        int dispRes = (!fst->isCyclic && useSep) ? fst->magCount : fst->reserveRounds;
        patch_waypoint_menu_button_for_support_firearm(btns, btnClaimed, nBtns,
                                                       curLoaded, maxLoaded, dispRes, ownerId);
    }
}

/* --- Hooks: Deployment & In-Mission Human Tooltip Card (HUD_Human_Tooltip Utility Counts) --- */

typedef struct TooltipUtilEntry {
    bool isCustom;
    bool isCustomText;
    int curLoaded;
    int maxLoaded;
    int dispReserve;
    int count;
} TooltipUtilEntry;

static void set_tooltip_support_text(TooltipUtilEntry* e, int curL, int maxL, int dispR) {
    if (curL > maxL) curL = maxL;
    e->isCustom = true;
    e->isCustomText = true;
    e->curLoaded = curL;
    e->maxLoaded = maxL;
    e->dispReserve = dispR;
    e->count = 0;
}

static void set_tooltip_unmodified_if_consumable(TooltipUtilEntry* out, int* n, const void* tmpl) {
    if (!tmpl) return;
    int32_t et = *(const int32_t*)((const uint8_t*)tmpl + g_offEqpTmplType);
    if (et == (int32_t)g_eqpTypeGrenade || et == (int32_t)g_eqpTypeExplosive) {
        out[*n].isCustom = false;
        out[*n].isCustomText = false;
        out[*n].count = 0;
        (*n)++;
    }
}

/* Collect the ordered utility icons that DK2 places into #Inv_Utility0..3:
 *   1. Primary UBGL (if primary has UBGL)
 *   2. UtilityPouch1 (if equipped)
 *   3. UtilityPouch2 (if equipped)
 *   4. SupportGear1  (if equipped and has a consumable quantity / launcher) */
static int collect_tooltip_utility_entries(void* gameGui, const char* trooperName, TooltipUtilEntry out[6]) {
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
            if (st && st->hasGl && n < 6) {
                int32_t rawQty = *(const int32_t*)((const uint8_t*)st->firearm + g_offEqpQuantity);
                out[n].isCustom = true;
                out[n].isCustomText = false;
                out[n].count = (int)qty_get_projectiles(rawQty);
                n++;
            }
        }
        for (int g = 0; g < NUM_GEAR_SLOTS && n < 6; ++g) {
            int64_t slot = gear_slot_enum(g);
            if (slot < 0 || slot >= 27) continue;
            void* eqp = eqpSlots[slot];
            if (!eqp) continue;
            GearSlotState* gs = find_gear_state(eqp);
            if (gs) {
                out[n].isCustom = true;
                out[n].isCustomText = false;
                out[n].count = gear_read_cur_count(gs);
                n++;
            } else {
                FirearmAmmoState* fst = is_support_slot_enum((int32_t)slot) ? find_firearm_state(eqp) : NULL;
                if (fst) {
                    int32_t rq = *(const int32_t*)((const uint8_t*)fst->firearm + g_offEqpQuantity);
                    bool useSep = get_effective_separate_mags(fst->ownerId);
                    set_tooltip_support_text(&out[n++], (int)qty_get_bullets(rq),
                                             fst->magSize + (fst->closedBolt ? 1 : 0),
                                             (!fst->isCyclic && useSep) ? fst->magCount : fst->reserveRounds);
                } else {
                    set_tooltip_unmodified_if_consumable(out, &n, *(const void* const*)((const uint8_t*)eqp + g_offEqpTemplate));
                }
            }
        }
        return n;
    }

    /* Path A2: Co-op Guest synced trooper (when gameServer == NULL) */
    if (!gameServer) {
        void* gameClient = g_ppGameClient ? *g_ppGameClient : NULL;
        for (int i = 0; i < g_coopSyncedCount; ++i) {
            CoopSyncedTrooper* cs = &g_coopSynced[i];
            if (!cs->valid) continue;
            const char* name = get_trooper_name_from_entity_id(cs->entityId);
            if (!name[0] || _stricmp(name, trooperName) != 0) continue;
            void* hc = (gameClient && g_ppHumanClientType) ? pool_lookup(gameClient, cs->entityId, *g_ppHumanClientType) : NULL;
            if (!hc || g_szEqpClient == 0) break;
            uint8_t* invBase = (uint8_t*)hc + g_offHumanClientInventory;
            int n = 0;
            const void* priTmpl = *(const void* const*)(invBase + (size_t)g_slotPrimary * g_szEqpClient + g_offEqpClientItem);
            int32_t natGl = 0;
            if (priTmpl && template_detect_ubgl(priTmpl, &natGl) && cs->glCur >= 0 && n < 6) {
                out[n].isCustom = true;
                out[n].isCustomText = false;
                out[n].count = cs->glCur;
                n++;
            }
            for (int g = 0; g < NUM_GEAR_SLOTS && n < 6; ++g) {
                int64_t sl = gear_slot_enum(g);
                if (sl < 0 || sl >= 27) continue;
                const void* gt = *(const void* const*)(invBase + (size_t)sl * g_szEqpClient + g_offEqpClientItem);
                if (!gt) continue;
                int32_t nat = 0;
                GearItemKind k = classify_gear_template(gt, &nat);
                if (k != GEAR_NONE && cs->gearCur[g] >= 0) {
                    out[n].isCustom = true;
                    out[n].isCustomText = false;
                    out[n].count = cs->gearCur[g];
                    n++;
                } else if (is_support_slot_enum((int32_t)sl) && cs->supSlot == (int32_t)sl) {
                    int32_t rawQ = *(const int32_t*)(invBase + (size_t)cs->supSlot * g_szEqpClient + g_offEqpClientQty);
                    set_tooltip_support_text(&out[n++], (int)qty_get_bullets(rawQ),
                                             support_firearm_template_max_loaded(gt, template_get_mag_size(gt), cs->supCyclic),
                                             (!cs->supCyclic && cs->separateMags) ? cs->supMags : cs->supRounds);
                } else {
                    set_tooltip_unmodified_if_consumable(out, &n, gt);
                }
            }
            return n;
        }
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
                if (template_detect_ubgl(priTmpl, &nativeGlMax) && n < 6) {
                    out[n].isCustom = true;
                    out[n].isCustomText = false;
                    out[n].count = get_trooper_gl_total(rName, nativeGlMax);
                    n++;
                }

                for (int g = 0; g < NUM_GEAR_SLOTS && n < 6; ++g) {
                    int64_t sl = gear_slot_enum(g);
                    if (sl < 0 || sl >= 27) continue;
                    const uint8_t* ge = invBase + (size_t)sl * g_szStaticStr48;
                    const char* gName = (const char*)(ge + g_offStaticStr48Buf);
                    if (!gName[0]) continue;
                    const void* gt = lookup_equipment_template(
                        *(const uint32_t*)(ge + g_offStaticStr48Hash), gName);
                    if (!gt) continue;
                    int32_t nat = 0;
                    GearItemKind k = classify_gear_template(gt, &nat);
                    if (k != GEAR_NONE && nat > 0) {
                        out[n].isCustom = true;
                        out[n].isCustomText = false;
                        out[n].count = get_trooper_gear_total_count(rName, g, k, nat);
                        n++;
                    } else if (is_support_slot_enum((int32_t)sl)) {
                        int32_t magSz = 0;
                        bool cyc = false;
                        if (template_is_support_firearm(gt, &magSz, &cyc)) {
                            int maxL = support_firearm_template_max_loaded(gt, magSz, cyc);
                            set_tooltip_support_text(&out[n++], maxL, maxL, get_trooper_support_firearm_count(rName, cyc));
                        } else {
                            set_tooltip_unmodified_if_consumable(out, &n, gt);
                        }
                    } else {
                        set_tooltip_unmodified_if_consumable(out, &n, gt);
                    }
                }
                return n;
            }
        }
    }
    return 0;
}

static void patch_human_tooltip_counts(void* gameGui, bool inMissionTooltip) {
    if (!gameGui || !g_fnStaticTextChangeText) return;
    void* tooltip = *(void**)((uint8_t*)gameGui + g_offGameGuiHumanTooltip);
    if (!tooltip || !is_gui_item_visible(tooltip)) return;

    if (inMissionTooltip) {
        static const char* kInvWeaponNames[2] = { "#InvWeapon0", "#InvWeapon1" };
        int showCur = (g_optEnabled && g_optHideHudCurrentAmmo) ? 0 : 1;
        for (int w = 0; w < 2; ++w) {
            void* invWpn = g_api->GuiFind(tooltip, kInvWeaponNames[w]);
            if (!invWpn || !is_gui_item_visible(invWpn)) continue;
            void* wQty = g_api->GuiFind(invWpn, "#Quantity");
            if (wQty) g_api->GuiShow(wQty, showCur);
        }
    }

    if (!g_optEnabled) return;

    void* nameItem = g_api->GuiFind(tooltip, "#Name");
    if (!nameItem) return;
    const char* trooperName = read_static_text_str(nameItem);
    if (!trooperName[0]) return;

    TooltipUtilEntry entries[6];
    int nEntries = collect_tooltip_utility_entries(gameGui, trooperName, entries);
    if (nEntries <= 0) return;

    static const char* kUtilNames[6] = {
        "#Inv_Utility0", "#Inv_Utility1", "#Inv_Utility2",
        "#Inv_Utility3", "#Inv_Utility4", "#Inv_Utility5"
    };
    for (int i = 0; i < nEntries && i < 6; ++i) {
        if (!entries[i].isCustom) continue;
        void* utilItem = g_api->GuiFind(tooltip, kUtilNames[i]);
        if (!utilItem || !is_gui_item_visible(utilItem)) continue;
        void* qtyItem = g_api->GuiFind(utilItem, "#Quantity");
        if (!qtyItem) continue;

        char buf[32];
        if (entries[i].isCustomText) {
            format_support_ammo_counter(buf, sizeof(buf),
                                        entries[i].curLoaded, entries[i].maxLoaded,
                                        entries[i].dispReserve, inMissionTooltip);
        } else {
            snprintf(buf, sizeof(buf), "%d", entries[i].count);
        }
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

static int hook_deploy_tooltip_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = g_optEnabled ? DK2ML_Arg(regs, 0) : 0;
    regs->scratch[1] = 0;
    return DK2ML_CALL_ORIGINAL;
}

static int hook_entity_tooltip_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = (g_optEnabled || g_hidHudCurrentAmmo) ? DK2ML_Arg(regs, 0) : 0;
    regs->scratch[1] = 1;
    return DK2ML_CALL_ORIGINAL;
}

static void hook_human_tooltip_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* gameGui = (void*)(uintptr_t)regs->scratch[0];
    if (gameGui) patch_human_tooltip_counts(gameGui, regs->scratch[1] != 0);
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
    if (!widgetItem || !gearCard || gearIdx < 0 || gearIdx > 4) return;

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

static void set_widget_text_if_changed(void* widget, char* cache, size_t cap, const char* text) {
    if (!widget || strcmp(text, cache) == 0) return;
    strncpy(cache, text, cap - 1);
    cache[cap - 1] = '\0';
    g_api->GuiSetText(widget, text);
}

static void refresh_loadout_value_texts(void* tr) {
    if (!tr) return;
    update_customize_weapon_cache(tr);
    const char* name = get_trooper_name_from_roster(tr);
    load_trooper_cfg_from_ini(name);

    char buf[16];
    if (g_uiPriVal) {
        snprintf(buf, sizeof(buf), g_custCache.primaryCyclic ? "%dS" : "%d",
                 get_trooper_reserve_count(name, true, g_custCache.primaryCyclic));
        set_widget_text_if_changed(g_uiPriVal, g_lastPriValText, sizeof(g_lastPriValText), buf);
    }
    if (g_uiGlVal && g_custCache.primaryHasGl) {
        snprintf(buf, sizeof(buf), "%dG", get_trooper_gl_reserve(name, g_custCache.primaryNativeGlMax));
        set_widget_text_if_changed(g_uiGlVal, g_lastGlValText, sizeof(g_lastGlValText), buf);
    }
    if (g_uiSecVal) {
        snprintf(buf, sizeof(buf), g_custCache.secondaryCyclic ? "%dS" : "%d",
                 get_trooper_reserve_count(name, false, g_custCache.secondaryCyclic));
        set_widget_text_if_changed(g_uiSecVal, g_lastSecValText, sizeof(g_lastSecValText), buf);
    }

    void* gearVals[3] = { g_uiUp1Val, g_uiUp2Val, g_uiSg1Val };
    char* gearLast[3] = { g_lastUp1ValText, g_lastUp2ValText, g_lastSg1ValText };
    for (int g = 0; g < 3; ++g) {
        if (!gearVals[g]) continue;
        if (g == 2 && g_custCache.supGun[0].valid) {
            bool cyc = g_custCache.supGun[0].cyclic;
            snprintf(buf, sizeof(buf), cyc ? "%dS" : "%d", get_trooper_support_firearm_count(name, cyc));
            set_widget_text_if_changed(gearVals[2], gearLast[2], 16, buf);
            continue;
        }
        if (g_custCache.gear[g].kind == GEAR_NONE) continue;
        snprintf(buf, sizeof(buf), "%d", get_trooper_gear_ui_count(name, g, g_custCache.gear[g].kind, g_custCache.gear[g].nativeCount));
        set_widget_text_if_changed(gearVals[g], gearLast[g], 16, buf);
    }

    void* supVals[2] = { g_uiSg2Val, g_uiSg3Val };
    char* supLast[2] = { g_lastSg2ValText, g_lastSg3ValText };
    for (int s = 1; s <= 2; ++s) {
        if (!supVals[s - 1]) continue;
        if (g_custCache.supGun[s].valid) {
            bool cyc = g_custCache.supGun[s].cyclic;
            snprintf(buf, sizeof(buf), cyc ? "%dS" : "%d", get_trooper_support_firearm_count(name, cyc));
            set_widget_text_if_changed(supVals[s - 1], supLast[s - 1], 16, buf);
        } else if (g_custCache.gear[s + 2].kind != GEAR_NONE) {
            snprintf(buf, sizeof(buf), "%d", get_trooper_gear_ui_count(name, s + 2, g_custCache.gear[s + 2].kind, g_custCache.gear[s + 2].nativeCount));
            set_widget_text_if_changed(supVals[s - 1], supLast[s - 1], 16, buf);
        }
    }
}

/* user tags:
 *   0=Sec-, 1=Sec+, 2=Pri-, 3=Pri+, 4=GL-, 5=GL+,
 *   6=UP1-, 7=UP1+, 8=UP2-, 9=UP2+, 10=SG1-, 11=SG1+, 12=SG2-, 13=SG2+, 14=SG3-, 15=SG3+ */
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

    if (tag >= 12u && tag <= 15u) {
        int supIdx = (tag <= 13u) ? 1 : 2;
        int gearIdx = supIdx + 2; /* 3=SG2, 4=SG3 */
        if (g_custCache.supGun[supIdx].valid) {
            bool cyc = g_custCache.supGun[supIdx].cyclic;
            bool shiftDown = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            int step = (cyc && shiftDown) ? clamp_int(g_optShellShiftStep, 2, 12) : 1;
            int cur = get_trooper_support_firearm_count(name, cyc);
            int next = isPlus ? (cur + step) : (cur - step);
            set_trooper_support_firearm_count(name, cyc, next);
            refresh_loadout_value_texts(tr);
            trigger_customize_stats_refresh(tr);
            g_api->Log("Reserve updated: trooper='%s' %s %s -> %d%s",
                       name, gear_slot_label(gearIdx), isPlus ? "+" : "-",
                       get_trooper_support_firearm_count(name, cyc), cyc ? " shells" : " mags");
            return;
        }
        GearItemKind kind = g_custCache.gear[gearIdx].kind;
        if (kind == GEAR_NONE) return;
        int nativeMax = g_custCache.gear[gearIdx].nativeCount;
        int cur = get_trooper_gear_ui_count(name, gearIdx, kind, nativeMax);
        int next = isPlus ? (cur + 1) : (cur - 1);
        set_trooper_gear_count(name, gearIdx, kind, next);
        refresh_loadout_value_texts(tr);
        trigger_customize_stats_refresh(tr);
        int afterUi = get_trooper_gear_ui_count(name, gearIdx, kind, nativeMax);
        g_api->Log("Reserve updated: trooper='%s' %s %s -> %d (total=%d)",
                   name, gear_slot_label(gearIdx), isPlus ? "+" : "-",
                   afterUi, gear_is_launcher(kind) ? (1 + afterUi) : afterUi);
        return;
    }

    if (tag >= 6u && tag <= 11u) {
        int gearIdx = (int)((tag - 6u) / 2u);
        if (gearIdx == 2 && g_custCache.supGun[0].valid) {
            bool cyc = g_custCache.supGun[0].cyclic;
            bool shiftDown = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            int step = (cyc && shiftDown) ? clamp_int(g_optShellShiftStep, 2, 12) : 1;
            int cur = get_trooper_support_firearm_count(name, cyc);
            int next = isPlus ? (cur + step) : (cur - step);
            set_trooper_support_firearm_count(name, cyc, next);
            refresh_loadout_value_texts(tr);
            trigger_customize_stats_refresh(tr);
            g_api->Log("Reserve updated: trooper='%s' SupportGear1(Firearm) %s -> %d%s",
                       name, isPlus ? "+" : "-",
                       get_trooper_support_firearm_count(name, cyc), cyc ? " shells" : " mags");
            return;
        }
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
    g_loggedGuiAttachGear[3] = g_loggedGuiAttachGear[4] = false;
    g_uiPriRoot = g_uiPriVal = g_uiPriMinus = g_uiPriPlus = NULL;
    g_uiGlRoot  = g_uiGlVal  = g_uiGlMinus  = g_uiGlPlus  = NULL;
    g_uiSecRoot = g_uiSecVal = g_uiSecMinus = g_uiSecPlus = NULL;
    g_uiUp1Root = g_uiUp1Val = g_uiUp1Minus = g_uiUp1Plus = NULL;
    g_uiUp2Root = g_uiUp2Val = g_uiUp2Minus = g_uiUp2Plus = NULL;
    g_uiSg1Root = g_uiSg1Val = g_uiSg1Minus = g_uiSg1Plus = NULL;
    g_uiSg2Root = g_uiSg2Val = g_uiSg2Minus = g_uiSg2Plus = NULL;
    g_uiSg3Root = g_uiSg3Val = g_uiSg3Minus = g_uiSg3Plus = NULL;
    memset(g_uiHudLabels, 0, sizeof(g_uiHudLabels));
    memset(g_uiHudLabelParents, 0, sizeof(g_uiHudLabelParents));
    g_lastPriValText[0] = '\0';
    g_lastGlValText[0] = '\0';
    g_lastSecValText[0] = '\0';
    g_lastUp1ValText[0] = '\0';
    g_lastUp2ValText[0] = '\0';
    g_lastSg1ValText[0] = '\0';
    g_lastSg2ValText[0] = '\0';
    g_lastSg3ValText[0] = '\0';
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

    g_uiSg2Root  = g_api->GuiFind(NULL, "#rac_sg2_reserve");
    g_uiSg2Val   = g_api->GuiFind(g_uiSg2Root, "#rac_sg2_val");
    g_uiSg2Minus = g_api->GuiFind(g_uiSg2Root, "#rac_sg2_minus");
    g_uiSg2Plus  = g_api->GuiFind(g_uiSg2Root, "#rac_sg2_plus");

    g_uiSg3Root  = g_api->GuiFind(NULL, "#rac_sg3_reserve");
    g_uiSg3Val   = g_api->GuiFind(g_uiSg3Root, "#rac_sg3_val");
    g_uiSg3Minus = g_api->GuiFind(g_uiSg3Root, "#rac_sg3_minus");
    g_uiSg3Plus  = g_api->GuiFind(g_uiSg3Root, "#rac_sg3_plus");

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
    if (g_uiSg2Minus) g_api->GuiSetCallback(g_uiSg2Minus, (int)g_guiEventClick, on_reserve_button_click, (void*)(uintptr_t)12u);
    if (g_uiSg2Plus)  g_api->GuiSetCallback(g_uiSg2Plus,  (int)g_guiEventClick, on_reserve_button_click, (void*)(uintptr_t)13u);
    if (g_uiSg3Minus) g_api->GuiSetCallback(g_uiSg3Minus, (int)g_guiEventClick, on_reserve_button_click, (void*)(uintptr_t)14u);
    if (g_uiSg3Plus)  g_api->GuiSetCallback(g_uiSg3Plus,  (int)g_guiEventClick, on_reserve_button_click, (void*)(uintptr_t)15u);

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

    bool hideReserve = !g_optEnabled || g_optHideHudReserve;
    bool wantHideCurrent = g_optEnabled && g_optHideHudCurrentAmmo;

    if (hideReserve) {
        for (int i = 0; i < MAX_HUD_RESERVE_SLOTS; ++i) {
            if (g_uiHudLabels[i]) g_api->GuiShow(g_uiHudLabels[i], 0);
        }
    }
    if (!g_optEnabled && !g_hidHudCurrentAmmo) return;

    void* profilesRoot = *(void**)((uint8_t*)gameGui + g_offGameGuiHudProfiles);
    void* gameServer = g_ppGameServer ? *g_ppGameServer : NULL;
    void* gameClient = g_ppGameClient ? *g_ppGameClient : NULL;
    if (!profilesRoot || (!gameServer && !gameClient) || !is_gui_item_visible(profilesRoot)) {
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
    for (int i = 0; i < count; ++i) {
        void* profileItem = profItems[i];
        uint32_t entId = humIds[i];
        if (!profileItem || entId == 0 || !g_api->GuiIsShown(profileItem)) continue;

        void* weaponPanel = g_api->GuiFind(profileItem, "#Weapon");
        if (!weaponPanel) continue;

        if (wantHideCurrent) {
            void* qtyLabel = g_api->GuiFind(weaponPanel, "#Quantity");
            if (qtyLabel) {
                g_api->GuiShow(qtyLabel, 0);
                g_hidHudCurrentAmmo = true;
            }
        } else if (g_hidHudCurrentAmmo) {
            void* qtyLabel = g_api->GuiFind(weaponPanel, "#Quantity");
            if (qtyLabel) g_api->GuiShow(qtyLabel, 1);
        }

        if (hideReserve || usedSlot >= MAX_HUD_RESERVE_SLOTS) continue;

        bool isCyclic = false;
        bool useSeparateMags = g_optSeparateMags;
        int32_t dispMags = 0;
        int32_t dispRounds = 0;
        int32_t dispSlot = -1;

        if (gameServer) {
            void* human = pool_lookup(gameServer, entId, g_ppHumanServerType ? *g_ppHumanServerType : NULL);
            if (!human) continue;

            ensure_human_firearms_tracked(human);
            void* equipped = *(void**)((uint8_t*)human + g_offHumanServerEquipped);
            if (!equipped) continue;

            FirearmAmmoState* st = find_firearm_state(equipped);
            if (!st) continue;
            useSeparateMags = get_effective_separate_mags(entId);
            isCyclic = st->isCyclic;
            dispMags = st->magCount;
            dispRounds = st->reserveRounds;
            dispSlot = st->slot;
        } else {
            /* Co-op Guest path: render exact host-synced reserve state & host's reload style */
            CoopSyncedTrooper* cs = find_coop_synced(entId, false);
            if (!cs || !cs->valid) continue;
            useSeparateMags = cs->separateMags;
            void* hc = (gameClient && g_ppHumanClientType) ? pool_lookup(gameClient, entId, *g_ppHumanClientType) : NULL;
            if (!hc || g_offHumanClientEqpSlot < 0) continue;
            int32_t eqSlot = *(const int32_t*)((const uint8_t*)hc + g_offHumanClientEqpSlot);
            if (eqSlot == (int32_t)g_slotPrimary) {
                isCyclic = cs->primaryCyclic;
                dispMags = cs->priMags;
                dispRounds = cs->priRounds;
                dispSlot = eqSlot;
            } else if (eqSlot == (int32_t)g_slotSecondary) {
                isCyclic = cs->secondaryCyclic;
                dispMags = cs->secMags;
                dispRounds = cs->secRounds;
                dispSlot = eqSlot;
            } else if (cs->supSlot >= 0 && eqSlot == cs->supSlot) {
                isCyclic = cs->supCyclic;
                dispMags = cs->supMags;
                dispRounds = cs->supRounds;
                dispSlot = eqSlot;
            } else {
                continue;
            }
        }

        void* label = g_uiHudLabels[usedSlot];
        if (!label) { usedSlot++; continue; }

        if (g_uiHudLabelParents[usedSlot] != weaponPanel) {
            g_api->GuiAddChild(weaponPanel, label);
            g_api->GuiSetOrigin(label, -4.0f, 24.0f);
            g_uiHudLabelParents[usedSlot] = weaponPanel;
        }

        char buf[24];
        if (!isCyclic && useSeparateMags) {
            snprintf(buf, sizeof(buf), "[%d]", dispMags);
        } else {
            snprintf(buf, sizeof(buf), "(%d)", dispRounds);
        }

        if (strcmp(buf, g_lastHudText[usedSlot]) != 0) {
            strncpy(g_lastHudText[usedSlot], buf, sizeof(g_lastHudText[usedSlot]) - 1);
            g_lastHudText[usedSlot][sizeof(g_lastHudText[usedSlot]) - 1] = '\0';
            g_api->GuiSetText(label, buf);
        }
        g_api->GuiShow(label, 1);

        if (!g_loggedFirstHud) {
            g_loggedFirstHud = true;
            g_api->Log("HUD reserve label shown (trooper=%u, slot=%d, text='%s')", entId, dispSlot, buf);
        }
        usedSlot++;
    }

    if (!wantHideCurrent) {
        g_hidHudCurrentAmmo = false;
    }

    for (int i = usedSlot; i < MAX_HUD_RESERVE_SLOTS; ++i) {
        if (g_uiHudLabels[i]) g_api->GuiShow(g_uiHudLabels[i], 0);
    }
}

/* --- Co-op Two-Way Sync Engine (Host <-> Guest; Silent Over Native Reliable Channel) --- */

static bool is_coop_guest(void) {
    if (!g_ppGameClient || !*g_ppGameClient) return false;
    if (g_ppGameServer && *g_ppGameServer) return false;
    if (g_offGameClientServer < 0 || g_offGcServerState < 0 || g_offGcServerClientIndex < 0) return false;
    const uint8_t* gc = (const uint8_t*)(*g_ppGameClient);
    const uint8_t* srv = gc + g_offGameClientServer;
    int32_t st = *(const int32_t*)(srv + g_offGcServerState);
    int32_t idx = *(const int32_t*)(srv + g_offGcServerClientIndex);
    return (st == (int32_t)g_gcServerConnected && idx > 0);
}

static bool is_coop_host(void) {
    if (!g_ppGameServer || !*g_ppGameServer) return false;
    if (g_offGameServerClients < 0 || g_offServerClientState < 0 || g_szServerClient == 0) return false;
    const uint8_t* gs = (const uint8_t*)(*g_ppGameServer);
    const uint8_t* clients = gs + g_offGameServerClients;
    for (int i = 1; i < 4; ++i) {
        int32_t st = *(const int32_t*)(clients + (size_t)i * g_szServerClient + g_offServerClientState);
        if (st >= (int32_t)g_srvClientConnected) return true;
    }
    return false;
}

static void coop_queue_msg(const char* msg) {
    if (!msg || !msg[0]) return;
    int nextTail = (g_coopOutTail + 1) % COOP_OUT_QUEUE_CAP;
    if (nextTail == g_coopOutHead) return; /* drop if queue full */
    strncpy(g_coopOutQueue[g_coopOutTail], msg, 62);
    g_coopOutQueue[g_coopOutTail][62] = '\0';
    g_coopOutTail = nextTail;
}

static void coop_flush_out_queue(void) {
    if (g_coopOutHead == g_coopOutTail) return;
    if (!g_fnNetSendChatMessage || !g_ppGameClient || !*g_ppGameClient) {
        g_coopOutHead = g_coopOutTail = 0;
        return;
    }
    if (!is_coop_host() && !is_coop_guest()) {
        g_coopOutHead = g_coopOutTail = 0;
        return;
    }
    void* gc = *g_ppGameClient;
    int sent = 0;
    while (g_coopOutHead != g_coopOutTail && sent < 4) {
        g_fnNetSendChatMessage(gc, g_coopOutQueue[g_coopOutHead]);
        g_coopOutHead = (g_coopOutHead + 1) % COOP_OUT_QUEUE_CAP;
        sent++;
    }
}

static void coop_host_apply_remote_cfg_to_human(uint32_t entityId) {
    if (!g_ppGameServer || !*g_ppGameServer || entityId == 0) return;
    void* gameServer = *g_ppGameServer;
    void* human = pool_lookup(gameServer, entityId, g_ppHumanServerType ? *g_ppHumanServerType : NULL);
    if (!human) return;
    ensure_human_firearms_tracked(human);
    const char* name = get_trooper_name_from_entity_id(entityId);
    for (int i = 0; i < g_firearmCount; ++i) {
        if (g_firearms[i].ownerId == entityId && !g_firearms[i].hasBeenUsed) {
            apply_initial_reserve_to_state(&g_firearms[i], name);
        }
    }
    for (int i = 0; i < g_gearItemCount; ++i) {
        if (g_gearItems[i].ownerId == entityId && !g_gearItems[i].hasBeenUsed) {
            apply_initial_gear_count(&g_gearItems[i], name);
        }
    }
    refresh_human_server_mobility_and_concealment(human);
    CoopSyncedTrooper* cs = find_coop_synced(entityId, true);
    if (cs) cs->lastHostSendHash = 0; /* force immediate host->guest re-broadcast */
}

static void coop_guest_apply_synced_to_client_inventory(uint32_t entityId, const CoopSyncedTrooper* cs) {
    if (!cs || !cs->valid || entityId == 0 || g_szEqpClient == 0) return;
    void* gameClient = g_ppGameClient ? *g_ppGameClient : NULL;
    if (!gameClient || !g_ppHumanClientType) return;
    void* hc = pool_lookup(gameClient, entityId, *g_ppHumanClientType);
    if (!hc) return;

    uint8_t* invBase = (uint8_t*)hc + g_offHumanClientInventory;
    if (cs->glCur >= 0) {
        uint8_t* pri = invBase + (size_t)g_slotPrimary * g_szEqpClient;
        if (*(const void* const*)(pri + g_offEqpClientItem)) {
            int32_t* pQty = (int32_t*)(pri + g_offEqpClientQty);
            *pQty = qty_pack(qty_get_bullets(*pQty), (uint16_t)cs->glCur);
        }
    }
    for (int g = 0; g < NUM_GEAR_SLOTS; ++g) {
        if (cs->gearCur[g] < 0) continue;
        int32_t slot = (int32_t)gear_slot_enum(g);
        if (slot < 0 || slot >= 27) continue;
        uint8_t* ge = invBase + (size_t)slot * g_szEqpClient;
        const void* tmpl = *(const void* const*)(ge + g_offEqpClientItem);
        if (!tmpl) continue;
        GearItemKind k = classify_gear_template(tmpl, NULL);
        int32_t* pQty = (int32_t*)(ge + g_offEqpClientQty);
        if (k == GEAR_DRONE) {
            bool usesProj = (qty_get_projectiles(*pQty) > 0) || (template_get_gl_size(tmpl) > 0);
            *pQty = usesProj ? qty_pack(0, (uint16_t)cs->gearCur[g]) : cs->gearCur[g];
        } else if (gear_uses_proj_qty(k)) {
            *pQty = qty_pack(qty_get_bullets(*pQty), (uint16_t)cs->gearCur[g]);
        } else if (k != GEAR_NONE) {
            *pQty = cs->gearCur[g];
        }
    }
    if (cs->supSlot >= 0 && cs->supSlot < 27) {
        uint8_t* se = invBase + (size_t)cs->supSlot * g_szEqpClient;
        const void* tmpl = *(const void* const*)(se + g_offEqpClientItem);
        if (tmpl) {
            int maxL = support_firearm_template_max_loaded(tmpl, template_get_mag_size(tmpl), cs->supCyclic);
            int32_t* pQty = (int32_t*)(se + g_offEqpClientQty);
            uint16_t curB = qty_get_bullets(*pQty);
            if ((int)curB > maxL) {
                *pQty = qty_pack((uint16_t)maxL, qty_get_projectiles(*pQty));
            }
        }
    }
}

static void coop_handle_sync_msg(const char* txt) {
    if (!txt || txt[0] != '\x01' || txt[1] != 'R') return;
    char kind = txt[2];
    const char* payload = txt + 3;

    if (kind == 'C') {
        /* Guest -> Host trooper config + guest's reload style + support firearm (+ optional sg2, sg3):
         * \x01RC<eid>:<pm>,<ps>,<sm>,<ss>,<gl>,<u1>,<u2>,<sg1>,<sep>,<sf>[,<sg2>,<sg3>] */
        if (!is_coop_host()) return;
        unsigned int eid = 0;
        int pm = -1, ps = -1, sm = -1, ss = -1, gl = -1, u1 = -1, u2 = -1, sg1 = -1, sep = -1, sf = -1, sg2 = -1, sg3 = -1;
        int parsed = sscanf(payload, "%u:%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d",
                            &eid, &pm, &ps, &sm, &ss, &gl, &u1, &u2, &sg1, &sep, &sf, &sg2, &sg3);
        if (parsed >= 9 && eid > 0) {
            CoopRemoteCfg* rc = find_coop_remote_cfg((uint32_t)eid, true);
            if (rc) {
                rc->valid = true;
                rc->separateMags = (parsed >= 10 && sep >= 0) ? (int8_t)(sep != 0 ? 1 : 0) : -1;
                rc->primaryMags = pm;
                rc->primaryShells = ps;
                rc->secondaryMags = sm;
                rc->secondaryShells = ss;
                rc->primaryGl = gl;
                rc->utility1 = u1;
                rc->utility2 = u2;
                rc->support1 = sg1;
                rc->supportFirearm = (parsed >= 11) ? sf : -1;
                rc->support2 = (parsed >= 12) ? sg2 : -1;
                rc->support3 = (parsed >= 13) ? sg3 : -1;
                coop_host_apply_remote_cfg_to_human((uint32_t)eid);
            }
        }
    } else if (kind == 'B') {
        /* Host -> Guest support firearm (Breacher Shotgun) sync: \x01RB<eid>:<slot>,<cy>,<mags>,<rounds> */
        if (!is_coop_guest()) return;
        unsigned int eid = 0;
        int sSlot = -1, sCy = 1, sM = 0, sR = 0;
        if (sscanf(payload, "%u:%d,%d,%d,%d", &eid, &sSlot, &sCy, &sM, &sR) == 5 && eid > 0) {
            CoopSyncedTrooper* cs = find_coop_synced((uint32_t)eid, true);
            if (cs) {
                cs->valid = true;
                cs->supSlot = sSlot;
                cs->supCyclic = (sCy != 0);
                cs->supMags = sM;
                cs->supRounds = sR;
                coop_guest_apply_synced_to_client_inventory((uint32_t)eid, cs);
            }
        }
    } else if (kind == 'A') {
        /* Host -> Guest ammo + reload-style sync: \x01RA<eid>:<sep>,<pCy>,<pM>,<pR>,<sCy>,<sM>,<sR> */
        if (!is_coop_guest()) return;
        unsigned int eid = 0;
        int sep = 1, pCy = 0, pM = 0, pR = 0, sCy = 0, sM = 0, sR = 0;
        if (sscanf(payload, "%u:%d,%d,%d,%d,%d,%d,%d", &eid, &sep, &pCy, &pM, &pR, &sCy, &sM, &sR) == 8 && eid > 0) {
            CoopSyncedTrooper* cs = find_coop_synced((uint32_t)eid, true);
            if (cs) {
                cs->valid = true;
                cs->separateMags = (sep != 0);
                cs->primaryCyclic = (pCy != 0);
                cs->priMags = pM;
                cs->priRounds = pR;
                cs->secondaryCyclic = (sCy != 0);
                cs->secMags = sM;
                cs->secRounds = sR;
            }
        }
    } else if (kind == 'G') {
        /* Host -> Guest gear+mob/conc sync (+ optional s2, s3):
         * \x01RG<eid>:<glC>/<glM>,<u1C>/<u1M>,<u2C>/<u2M>,<s1C>/<s1M>,<mob>,<c10>[,<s2C>/<s2M>,<s3C>/<s3M>] */
        if (!is_coop_guest()) return;
        unsigned int eid = 0;
        int glC = -1, glM = -1, u1C = -1, u1M = -1, u2C = -1, u2M = -1, s1C = -1, s1M = -1, mob = 0, c10 = 0;
        int s2C = -1, s2M = -1, s3C = -1, s3M = -1;
        int parsed = sscanf(payload, "%u:%d/%d,%d/%d,%d/%d,%d/%d,%d,%d,%d/%d,%d/%d",
                            &eid, &glC, &glM, &u1C, &u1M, &u2C, &u2M, &s1C, &s1M, &mob, &c10,
                            &s2C, &s2M, &s3C, &s3M);
        if (parsed >= 11 && eid > 0) {
            CoopSyncedTrooper* cs = find_coop_synced((uint32_t)eid, true);
            if (cs) {
                cs->valid = true;
                cs->glCur = glC;
                cs->glMax = glM;
                cs->gearCur[0] = u1C; cs->gearMax[0] = u1M;
                cs->gearCur[1] = u2C; cs->gearMax[1] = u2M;
                cs->gearCur[2] = s1C; cs->gearMax[2] = s1M;
                cs->gearCur[3] = (parsed >= 13) ? s2C : -1;
                cs->gearMax[3] = (parsed >= 13) ? s2M : -1;
                cs->gearCur[4] = (parsed >= 15) ? s3C : -1;
                cs->gearMax[4] = (parsed >= 15) ? s3M : -1;
                cs->mobDelta = mob;
                cs->concealDelta = (float)c10 * 0.1f;
                coop_guest_apply_synced_to_client_inventory((uint32_t)eid, cs);
            }
        }
    }
}

static void coop_tick_sync(void) {
    if (!g_optEnabled) return;
    coop_flush_out_queue();

    DWORD nowTick = GetTickCount();
    if ((nowTick - g_coopLastPollTick) < 250u) return;
    g_coopLastPollTick = nowTick;

    if (is_coop_host()) {
        void* gameServer = *g_ppGameServer;
        if (!gameServer || !g_ppHumanServerType || !*g_ppHumanServerType) return;
        void** pool = (void**)((uint8_t*)gameServer + g_offEntityPool);
        void* hType = *g_ppHumanServerType;

        for (uint32_t id = 1; id < ENTITY_POOL_CAP; ++id) {
            void* human = pool[id];
            if (!human) continue;
            if (entity_get_type(human) != hType) continue;
            if (!is_human_server_tracked_trooper(human)) continue;

            ensure_human_firearms_tracked(human);
            void** eqpSlots = (void**)((uint8_t*)human + g_offHumanServerInventory + g_offInvEquipment);

            int pCy = 0, pM = 0, pR = 0, sCy = 0, sM = 0, sR = 0;
            int glC = -1, glM = -1;
            int gC[NUM_GEAR_SLOTS] = {-1, -1, -1, -1, -1};
            int gM[NUM_GEAR_SLOTS] = {-1, -1, -1, -1, -1};

            if (eqpSlots[g_slotPrimary]) {
                FirearmAmmoState* st = find_firearm_state(eqpSlots[g_slotPrimary]);
                if (st) {
                    pCy = st->isCyclic ? 1 : 0;
                    pM = st->magCount;
                    pR = st->reserveRounds;
                    if (st->hasGl) {
                        int32_t rq = *(const int32_t*)((const uint8_t*)st->firearm + g_offEqpQuantity);
                        glC = (int)qty_get_projectiles(rq);
                        glM = st->glMax;
                    }
                }
            }
            if (eqpSlots[g_slotSecondary]) {
                FirearmAmmoState* st = find_firearm_state(eqpSlots[g_slotSecondary]);
                if (st) {
                    sCy = st->isCyclic ? 1 : 0;
                    sM = st->magCount;
                    sR = st->reserveRounds;
                }
            }
            for (int g = 0; g < NUM_GEAR_SLOTS; ++g) {
                int64_t sl = gear_slot_enum(g);
                if (sl < 0 || sl >= 27) continue;
                void* eqp = eqpSlots[sl];
                if (!eqp) continue;
                GearSlotState* gs = find_gear_state(eqp);
                if (gs) {
                    gC[g] = gear_read_cur_count(gs);
                    gM[g] = gs->customMax;
                }
            }

            int supSlot = -1, supCy = 1, supM = 0, supR = 0;
            for (int s = 0; s < 3; ++s) {
                int64_t sl = support_slot_enum(s);
                if (sl < 0 || sl >= 27 || !eqpSlots[sl]) continue;
                FirearmAmmoState* fst = find_firearm_state(eqpSlots[sl]);
                if (fst) {
                    supSlot = (int)sl;
                    supCy = fst->isCyclic ? 1 : 0;
                    supM = fst->magCount;
                    supR = fst->reserveRounds;
                    break;
                }
            }

            int mobDelta = 0;
            float concDelta = 0.0f;
            compute_human_server_loadout_deltas(human, &mobDelta, &concDelta);
            int c10 = (int)roundf(concDelta * 10.0f);

            int sep = get_effective_separate_mags(id) ? 1 : 0;
            uint32_t h = 2166136261u;
            int vals[25] = {
                sep, pCy, pM, pR, sCy, sM, sR, glC, glM,
                gC[0], gM[0], gC[1], gM[1], gC[2], gM[2],
                gC[3], gM[3], gC[4], gM[4],
                mobDelta, c10, supSlot, supCy, supM, supR
            };
            for (int k = 0; k < 25; ++k) {
                h ^= (uint32_t)(vals[k] + 1000);
                h *= 16777619u;
            }
            if (h == 0) h = 1;

            CoopSyncedTrooper* cs = find_coop_synced(id, true);
            if (!cs) continue;
            if (cs->lastHostSendHash != h || (nowTick - cs->lastHostSendTick) >= 2500u) {
                cs->lastHostSendHash = h;
                cs->lastHostSendTick = nowTick;
                char msgA[64], msgG[64];
                snprintf(msgA, sizeof(msgA), "\x01RA%u:%d,%d,%d,%d,%d,%d,%d", id, sep, pCy, pM, pR, sCy, sM, sR);
                snprintf(msgG, sizeof(msgG), "\x01RG%u:%d/%d,%d/%d,%d/%d,%d/%d,%d,%d,%d/%d,%d/%d",
                         id, glC, glM, gC[0], gM[0], gC[1], gM[1], gC[2], gM[2], mobDelta, c10,
                         gC[3], gM[3], gC[4], gM[4]);
                coop_queue_msg(msgA);
                coop_queue_msg(msgG);
                if (supSlot >= 0) {
                    char msgB[64];
                    snprintf(msgB, sizeof(msgB), "\x01RB%u:%d,%d,%d,%d", id, supSlot, supCy, supM, supR);
                    coop_queue_msg(msgB);
                }
            }
        }
    } else if (is_coop_guest()) {
        void* gameClient = *g_ppGameClient;
        if (!gameClient || !g_ppHumanClientType || !*g_ppHumanClientType) return;
        void** pool = (void**)((uint8_t*)gameClient + g_offEntityPool);
        void* hcType = *g_ppHumanClientType;

        for (uint32_t id = 1; id < ENTITY_POOL_CAP; ++id) {
            void* hc = pool[id];
            if (!hc) continue;
            if (entity_get_type(hc) != hcType) continue;
            if (g_fnCanLocalClientControl && !g_fnCanLocalClientControl(hc)) continue;

            const char* name = read_static_str48((const uint8_t*)hc + g_offHumanClientHumanId + g_offHumanIdName);
            if (!name[0]) continue;
            load_trooper_cfg_from_ini(name);
            TrooperReserveConfig* cfg = find_or_create_trooper_cfg(name, false);

            int pm  = (cfg && cfg->primaryMags >= 0)     ? cfg->primaryMags     : g_optDefaultPrimaryMags;
            int ps  = (cfg && cfg->primaryShells >= 0)   ? cfg->primaryShells   : g_optDefaultShells;
            int sm  = (cfg && cfg->secondaryMags >= 0)   ? cfg->secondaryMags   : g_optDefaultSecondaryMags;
            int ss  = (cfg && cfg->secondaryShells >= 0) ? cfg->secondaryShells : g_optDefaultShells;
            int gl  = (cfg && cfg->primaryGl >= 0)       ? cfg->primaryGl       : -1;
            int u1  = (cfg && cfg->utility1 >= 0)        ? cfg->utility1        : -1;
            int u2  = (cfg && cfg->utility2 >= 0)        ? cfg->utility2        : -1;
            int sg1 = (cfg && cfg->support1 >= 0)        ? cfg->support1        : -1;
            int sg2 = (cfg && cfg->support2 >= 0)        ? cfg->support2        : -1;
            int sg3 = (cfg && cfg->support3 >= 0)        ? cfg->support3        : -1;

            int sep = g_optSeparateMags ? 1 : 0;
            int sf  = (cfg && cfg->supportFirearm >= 0)  ? cfg->supportFirearm  : -1;
            uint32_t h = 2166136261u;
            int vals[12] = { pm, ps, sm, ss, gl, u1, u2, sg1, sep, sf, sg2, sg3 };
            for (int k = 0; k < 12; ++k) {
                h ^= (uint32_t)(vals[k] + 100);
                h *= 16777619u;
            }
            if (h == 0) h = 1;

            CoopSyncedTrooper* cs = find_coop_synced(id, true);
            if (!cs) continue;
            bool clockOn = is_mission_clock_started();
            bool needResend = !cs->guestCfgSent || cs->lastHostSendHash != h ||
                              (!clockOn && (nowTick - cs->lastHostSendTick) >= 2000u);
            if (needResend) {
                cs->guestCfgSent = true;
                cs->lastHostSendHash = h;
                cs->lastHostSendTick = nowTick;
                char msgC[64];
                snprintf(msgC, sizeof(msgC), "\x01" "RC%u:%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d",
                         id, pm, ps, sm, ss, gl, u1, u2, sg1, sep, sf, sg2, sg3);
                coop_queue_msg(msgC);
            }
        }
    }
}

/* --- Hook: GameClient::Net_ProcessCommand (Swallow Invisible Co-op Sync Packets Before Chat) --- */

static int hook_net_process_command_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = 0;
    regs->scratch[1] = 0;
    if (!g_optEnabled) return DK2ML_CALL_ORIGINAL;
    int32_t cmd = (int32_t)DK2ML_Arg(regs, 1);
    if (cmd == (int32_t)g_scmdChatMsg) {
        void* gc = (void*)DK2ML_Arg(regs, 0);
        if (gc && g_offGameClientNumChatMsgs >= 0) {
            regs->scratch[0] = (uint64_t)(uintptr_t)gc;
            regs->scratch[1] = (uint64_t)(uint32_t)(*(const int32_t*)((const uint8_t*)gc + g_offGameClientNumChatMsgs));
        }
    }
    return DK2ML_CALL_ORIGINAL;
}

static void hook_net_process_command_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* gc = (void*)(uintptr_t)regs->scratch[0];
    if (!gc || !g_optEnabled || g_szChatMsg == 0) return;

    int32_t prevNum = (int32_t)regs->scratch[1];
    int32_t* pNum = (int32_t*)((uint8_t*)gc + g_offGameClientNumChatMsgs);
    int32_t curNum = *pNum;
    if (curNum <= 0 || curNum > 32) return;
    if (curNum < prevNum) return;

    uint8_t* msgs = (uint8_t*)gc + g_offGameClientChatMsgs;
    uint8_t* lastMsg = msgs + (size_t)(curNum - 1) * g_szChatMsg;
    const char* txt = (const char*)(lastMsg + g_offChatMsgTxt);
    const char* tag = strstr(txt, "\x01" "R");
    if (tag) {
        char copy[64];
        strncpy(copy, tag, 63);
        copy[63] = '\0';
        memset(lastMsg, 0, g_szChatMsg);
        *pNum = curNum - 1;
        coop_handle_sync_msg(copy);
    }
}

/* --- Hook: Human_Client::OnNewStateReceived (Keep Client Inventory Quantities Synced) --- */

static int hook_human_client_on_new_state_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = g_optEnabled ? DK2ML_Arg(regs, 0) : 0;
    return DK2ML_CALL_ORIGINAL;
}

static void hook_human_client_on_new_state_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* hc = (void*)(uintptr_t)regs->scratch[0];
    if (!hc || !g_optEnabled || g_szEqpClient == 0) return;

    uint32_t eid = *(const uint32_t*)((const uint8_t*)hc + g_offEntityId);
    if (eid == 0) return;

    void* gameServer = g_ppGameServer ? *g_ppGameServer : NULL;
    if (gameServer) {
        void* hs = pool_lookup(gameServer, eid, g_ppHumanServerType ? *g_ppHumanServerType : NULL);
        sync_human_server_inventory_to_client(hs, eid);
    } else {
        CoopSyncedTrooper* cs = find_coop_synced(eid, false);
        if (cs && cs->valid) {
            coop_guest_apply_synced_to_client_inventory(eid, cs);
        }
    }
}

/* --- Hooks: Human_Server::Deploy & GameServer::OnDeployFinished --- */

static void reapply_human_loadout_on_deploy(void* ent, uint32_t id) {
    purge_stale_entries_for_human(ent, id);
    ensure_human_firearms_tracked(ent);
    const char* name = get_trooper_name_from_entity_id(id);
    for (int i = 0; i < g_firearmCount; ++i) {
        if (g_firearms[i].ownerId == id) {
            g_firearms[i].hasBeenUsed = false;
            apply_initial_reserve_to_state(&g_firearms[i], name);
        }
    }
    for (int i = 0; i < g_gearItemCount; ++i) {
        if (g_gearItems[i].ownerId == id) {
            g_gearItems[i].hasBeenUsed = false;
            apply_initial_gear_count(&g_gearItems[i], name);
        }
    }
    refresh_human_server_mobility_and_concealment(ent);
    CoopSyncedTrooper* cs = find_coop_synced(id, false);
    if (cs) cs->lastHostSendHash = 0; /* force immediate Co-op Host -> Guest broadcast */
}

static int hook_human_server_deploy_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = g_optEnabled ? DK2ML_Arg(regs, 0) : 0;
    return DK2ML_CALL_ORIGINAL;
}

static void hook_human_server_deploy_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* ent = (void*)(uintptr_t)regs->scratch[0];
    if (!g_optEnabled || !is_human_server_tracked_trooper(ent)) return;
    reapply_human_loadout_on_deploy(ent, *(const uint32_t*)((const uint8_t*)ent + g_offEntityId));
}

static void hook_server_on_deploy_finished_post(DK2ML_Regs* regs, void* user) {
    (void)regs;
    (void)user;
    if (!g_optEnabled || !g_ppGameServer || !*g_ppGameServer) return;
    void* gameServer = *g_ppGameServer;
    void** pool = (void**)((uint8_t*)gameServer + g_offEntityPool);
    void* hType = g_ppHumanServerType ? *g_ppHumanServerType : NULL;
    if (!hType) return;
    prune_dead_tracking_entries(gameServer);

    for (uint32_t id = 1; id < ENTITY_POOL_CAP; ++id) {
        void* ent = pool[id];
        if (!ent || entity_get_type(ent) != hType || !is_human_server_tracked_trooper(ent)) continue;
        reapply_human_loadout_on_deploy(ent, id);
    }
}

/* --- Hooks: Native Multi-Drone Deployment (ProcessCmdDiscardWeapon + Inventory_Server::Unequip) --- */

static int hook_process_cmd_discard_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = 0;
    regs->scratch[1] = 0;
    g_droneKeepActive = false;
    g_droneKeepHuman = NULL;
    g_droneKeepGs = NULL;
    g_droneUnequipSkipped = false;
    if (!g_optEnabled) return DK2ML_CALL_ORIGINAL;

    void* human = (void*)DK2ML_Arg(regs, 0);
    const uint8_t* cmd = (const uint8_t*)DK2ML_Arg(regs, 1);
    if (!human || !cmd || !is_human_server_tracked_trooper(human)) return DK2ML_CALL_ORIGINAL;

    uint32_t hid = *(const uint32_t*)((const uint8_t*)human + g_offEntityId);
    int32_t cmdSlot = (g_offCmdInvItem >= 0) ? *(const int32_t*)(cmd + g_offCmdInvItem) : -1;
    void* eqpCur = *(void**)((uint8_t*)human + g_offHumanServerEquipped);

    GearSlotState* found = NULL;
    for (int i = 0; i < g_gearItemCount; ++i) {
        GearSlotState* gs = &g_gearItems[i];
        if (gs->ownerId == hid && gs->kind == GEAR_DRONE &&
            (gs->slot == cmdSlot || (eqpCur && gs->equipment == eqpCur))) {
            found = gs;
            break;
        }
    }
    if (!found || found->droneRemaining <= 0) return DK2ML_CALL_ORIGINAL;

    regs->scratch[0] = (uint64_t)(uintptr_t)human;
    regs->scratch[1] = (uint64_t)(uintptr_t)found;
    if (found->droneRemaining > 1) {
        g_droneKeepActive = true;
        g_droneKeepHuman = human;
        g_droneKeepGs = found;
    }
    return DK2ML_CALL_ORIGINAL;
}

static int hook_inv_unequip_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    if (!g_droneKeepActive || !g_droneKeepHuman || !g_droneKeepGs) return DK2ML_CALL_ORIGINAL;
    void* inv = (void*)DK2ML_Arg(regs, 0);
    int32_t slot = (int32_t)(DK2ML_Arg(regs, 1) & 0xFFFFFFFFu);
    if (((uint8_t*)inv - g_offHumanServerInventory) == (uint8_t*)g_droneKeepHuman &&
        slot == g_droneKeepGs->slot) {
        g_droneUnequipSkipped = true;
        return DK2ML_SKIP_ORIGINAL;
    }
    return DK2ML_CALL_ORIGINAL;
}

static void hook_process_cmd_discard_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    void* human = (void*)(uintptr_t)regs->scratch[0];
    GearSlotState* gs = (GearSlotState*)(uintptr_t)regs->scratch[1];
    bool skipped = g_droneUnequipSkipped;
    bool cmdDone = (regs->rax & 0xFFu) != 0;

    g_droneKeepActive = false;
    g_droneKeepHuman = NULL;
    g_droneKeepGs = NULL;
    g_droneUnequipSkipped = false;

    if (!human || !gs || gs->kind != GEAR_DRONE) return;

    void** eqpSlots = (void**)((uint8_t*)human + g_offHumanServerInventory + g_offInvEquipment);
    int32_t srvQty = gs->equipment ? *(const int32_t*)((const uint8_t*)gs->equipment + g_offEqpQuantity) : 0;
    bool depleted = skipped || (eqpSlots[gs->slot] == NULL) || (cmdDone && srvQty == 0);
    if (!depleted) return;

    if (gs->droneRemaining > 1) {
        gs->droneRemaining--;
        gs->prevQty = gs->droneRemaining;
        gs->hasBeenUsed = true;

        if (eqpSlots[gs->slot] == NULL && g_fnEquipmentNew && g_fnInvEquip && gs->droneTmplName[0]) {
            void* fresh = g_fnEquipmentNew(gs->droneTmplName);
            if (fresh) {
                g_fnInvEquip((uint8_t*)human + g_offHumanServerInventory, fresh, gs->slot, human);
                gs->equipment = fresh;
            }
        }
        if (eqpSlots[gs->slot] != NULL) {
            gs->equipment = eqpSlots[gs->slot];
            *(int32_t*)((uint8_t*)gs->equipment + g_offEqpQuantity) = gs->droneNativeRawQty;
            *(int32_t*)((uint8_t*)gs->equipment + g_offEqpState) = (int32_t)g_stateHolstered;
            *(int32_t*)((uint8_t*)gs->equipment + g_offEqpStateNext) = (int32_t)g_stateHolstered;
            *(int32_t*)((uint8_t*)gs->equipment + g_offEqpStateTimer) = 0;
            if (*(void**)((uint8_t*)human + g_offHumanServerEquipped) == gs->equipment && g_fnHumanSetEquippedItem) {
                g_fnHumanSetEquippedItem(human, (int32_t)g_slotPrimary);
            }
        }
        sync_drone_client_qty(gs);
        g_api->Log("Native deployable spawned for trooper %u (%d/%d remaining)",
                   gs->ownerId, gs->droneRemaining, gs->customMax);
    } else if (gs->droneRemaining == 1) {
        gs->droneRemaining = 0;
        gs->prevQty = 0;
        gs->hasBeenUsed = true;
        sync_drone_client_qty(gs);
        if (eqpSlots[gs->slot] == NULL) {
            gs->equipment = NULL;
        }
    }
}

/* --- Loadout Preset Integration (era's UI Enhancements & Gear Management Overhaul) --- */

static void format_cfg_csv(const TrooperReserveConfig* cfg, wchar_t* out, size_t cap) {
    if (!cfg) {
        _snwprintf(out, cap - 1, L"-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1");
    } else {
        _snwprintf(out, cap - 1, L"%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d",
                   cfg->primaryMags, cfg->primaryShells,
                   cfg->secondaryMags, cfg->secondaryShells,
                   cfg->primaryGl, cfg->utility1, cfg->utility2, cfg->support1,
                   cfg->supportFirearm, cfg->support2, cfg->support3);
    }
    out[cap - 1] = L'\0';
}

static bool parse_cfg_csv(const wchar_t* s, int outVals[11]) {
    if (!s || !s[0]) return false;
    int v[11] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    int n = swscanf(s, L"%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d",
                    &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9], &v[10]);
    if (n < 4) return false;
    for (int i = 0; i < 11; ++i) outVals[i] = v[i];
    return true;
}

static void apply_vals_to_trooper(const char* trooperName, const int vals[11]) {
    if (!trooperName || !trooperName[0]) return;
    TrooperReserveConfig* cfg = find_or_create_trooper_cfg(trooperName, true);
    if (!cfg) return;
    cfg->primaryMags     = (vals[0]  >= 0) ? clamp_int(vals[0],  0, MAX_PRIMARY_MAGS)   : -1;
    cfg->primaryShells   = (vals[1]  >= 0) ? clamp_int(vals[1],  0, MAX_RESERVE_SHELLS) : -1;
    cfg->secondaryMags   = (vals[2]  >= 0) ? clamp_int(vals[2],  0, MAX_SECONDARY_MAGS) : -1;
    cfg->secondaryShells = (vals[3]  >= 0) ? clamp_int(vals[3],  0, MAX_RESERVE_SHELLS) : -1;
    cfg->primaryGl       = (vals[4]  >= 0) ? clamp_int(vals[4],  0, MAX_GL_ROUNDS)      : -1;
    cfg->utility1        = (vals[5]  >= 0) ? clamp_int(vals[5],  0, MAX_GEAR_SLOT_STORAGE) : -1;
    cfg->utility2        = (vals[6]  >= 0) ? clamp_int(vals[6],  0, MAX_GEAR_SLOT_STORAGE) : -1;
    cfg->support1        = (vals[7]  >= 0) ? clamp_int(vals[7],  0, MAX_GEAR_SLOT_STORAGE) : -1;
    cfg->supportFirearm  = (vals[8]  >= 0) ? clamp_int(vals[8],  0, MAX_RESERVE_SHELLS)    : -1;
    cfg->support2        = (vals[9]  >= 0) ? clamp_int(vals[9],  0, MAX_GEAR_SLOT_STORAGE) : -1;
    cfg->support3        = (vals[10] >= 0) ? clamp_int(vals[10], 0, MAX_GEAR_SLOT_STORAGE) : -1;
    save_trooper_cfg(cfg);
    refresh_unused_firearms_for_trooper(trooperName);
}

static void push_preset_undo(const char* trooperName) {
    if (!trooperName || !trooperName[0]) return;
    load_trooper_cfg_from_ini(trooperName);
    TrooperReserveConfig* cfg = find_or_create_trooper_cfg(trooperName, false);
    PresetUndoEntry* slot = NULL;
    for (int i = 0; i < g_presetUndoCount; ++i) {
        if (_stricmp(g_presetUndo[i].name, trooperName) == 0) { slot = &g_presetUndo[i]; break; }
    }
    if (!slot) {
        if (g_presetUndoCount < MAX_PRESET_UNDO) slot = &g_presetUndo[g_presetUndoCount++];
        else slot = &g_presetUndo[0];
        memset(slot, 0, sizeof(*slot));
        strncpy(slot->name, trooperName, 47);
    }
    slot->valid = true;
    slot->primaryMags     = cfg ? cfg->primaryMags     : -1;
    slot->primaryShells   = cfg ? cfg->primaryShells   : -1;
    slot->secondaryMags   = cfg ? cfg->secondaryMags   : -1;
    slot->secondaryShells = cfg ? cfg->secondaryShells : -1;
    slot->primaryGl       = cfg ? cfg->primaryGl       : -1;
    slot->utility1        = cfg ? cfg->utility1        : -1;
    slot->utility2        = cfg ? cfg->utility2        : -1;
    slot->support1        = cfg ? cfg->support1        : -1;
    slot->support2        = cfg ? cfg->support2        : -1;
    slot->support3        = cfg ? cfg->support3        : -1;
    slot->supportFirearm  = cfg ? cfg->supportFirearm  : -1;
}

static bool pop_preset_undo(const char* trooperName) {
    if (!trooperName || !trooperName[0]) return false;
    for (int i = 0; i < g_presetUndoCount; ++i) {
        if (g_presetUndo[i].valid && _stricmp(g_presetUndo[i].name, trooperName) == 0) {
            int vals[11] = {
                g_presetUndo[i].primaryMags, g_presetUndo[i].primaryShells,
                g_presetUndo[i].secondaryMags, g_presetUndo[i].secondaryShells,
                g_presetUndo[i].primaryGl, g_presetUndo[i].utility1,
                g_presetUndo[i].utility2, g_presetUndo[i].support1,
                g_presetUndo[i].supportFirearm, g_presetUndo[i].support2,
                g_presetUndo[i].support3
            };
            g_presetUndo[i].valid = false;
            apply_vals_to_trooper(trooperName, vals);
            return true;
        }
    }
    return false;
}

static uint64_t fnv1a_str(uint64_t h, const char* s) {
    if (!s) return h;
    for (const unsigned char* p = (const unsigned char*)s; *p; ++p) {
        h ^= (uint64_t)(*p);
        h *= 1099511628211ull;
    }
    h ^= 0xFFull;
    h *= 1099511628211ull;
    return h;
}

static uint64_t hash_trooper_equipment(const void* rosterTrooper) {
    if (!rosterTrooper || g_offTrooperInventory < 0 || g_szStaticStr48 == 0) return 0;
    uint64_t h = 14695981039346656037ull;
    const uint8_t* inv = (const uint8_t*)rosterTrooper + g_offTrooperInventory;
    for (int s = 0; s < 27; ++s) {
        const char* item = read_static_str48(inv + (size_t)s * g_szStaticStr48);
        h = fnv1a_str(h, item);
    }
    return h;
}

static void* find_squad_for_trooper(const void* rosterTrooper) {
    if (!rosterTrooper || !g_pRosterSquads || g_offListSquadPtr < 0 || g_offListSquadElements < 0 ||
        g_offSquadRoster < 0 || g_offSquadNumRoster < 0 || g_szRosterTrooper == 0) return NULL;
    const uint8_t* list = (const uint8_t*)g_pRosterSquads;
    int32_t count = *(const int32_t*)(list + g_offListSquadElements);
    void* const* squads = *(void* const* const*)(list + g_offListSquadPtr);
    if (!squads || count <= 0 || count > 256) return NULL;
    uintptr_t tAddr = (uintptr_t)rosterTrooper;
    for (int32_t i = 0; i < count; ++i) {
        uint8_t* sq = (uint8_t*)squads[i];
        if (!sq) continue;
        int32_t n = *(const int32_t*)(sq + g_offSquadNumRoster);
        if (n <= 0 || n > 32) continue;
        uintptr_t base = (uintptr_t)(sq + g_offSquadRoster);
        uintptr_t end = base + (size_t)n * g_szRosterTrooper;
        if (tAddr >= base && tAddr < end) return sq;
    }
    return NULL;
}

static bool same_section_family(const char* clsA, const char* clsB) {
    if (!clsA || !clsB) return false;
    if (_stricmp(clsA, clsB) == 0) return true;
    /* Blue Vector FOG operators share one section family */
    if (_strnicmp(clsA, "bv_operator_", 12) == 0 && _strnicmp(clsB, "bv_operator_", 12) == 0) return true;
    return false;
}

static void refresh_squad_snapshot(void* tr) {
    void* sq = find_squad_for_trooper(tr);
    if (!sq) { g_squadSnap.squadPtr = NULL; g_squadSnap.count = 0; return; }
    int32_t n = *(const int32_t*)((const uint8_t*)sq + g_offSquadNumRoster);
    if (n < 0) n = 0;
    if (n > 32) n = 32;
    g_squadSnap.squadPtr = sq;
    g_squadSnap.count = n;
    const uint8_t* base = (const uint8_t*)sq + g_offSquadRoster;
    for (int i = 0; i < n; ++i) {
        const uint8_t* m = base + (size_t)i * g_szRosterTrooper;
        const char* nm = get_trooper_name_from_roster(m);
        const char* cl = (g_offTrooperClassName >= 0) ? read_static_str48(m + g_offTrooperClassName) : "";
        strncpy(g_squadSnap.names[i], nm, 47); g_squadSnap.names[i][47] = '\0';
        strncpy(g_squadSnap.classes[i], cl, 47); g_squadSnap.classes[i][47] = '\0';
        g_squadSnap.hashes[i] = hash_trooper_equipment(m);
    }
}

static void save_gmo_preset_sidecar(int scope, const wchar_t* fileName, void* activeTr) {
    if (!g_iniPath[0] || !fileName || !fileName[0] || !activeTr) return;
    wchar_t key[128];
    size_t k = 0;
    for (size_t i = 0; fileName[i] && k < 120; ++i) {
        wchar_t ch = fileName[i];
        key[k++] = (ch == L'=' || ch == L'[' || ch == L']' || ch == L' ') ? L'_' : ch;
    }
    key[k] = L'\0';

    if (scope == 0) {
        /* Trooper preset */
        const char* name = get_trooper_name_from_roster(activeTr);
        load_trooper_cfg_from_ini(name);
        TrooperReserveConfig* cfg = find_or_create_trooper_cfg(name, false);
        uint64_t h = hash_trooper_equipment(activeTr);
        wchar_t csv[96], val[160];
        format_cfg_csv(cfg, csv, 96);
        _snwprintf(val, 159, L"%016llX|%ls", (unsigned long long)h, csv);
        val[159] = L'\0';
        WritePrivateProfileStringW(L"GmoPreset_Trooper", key, val, g_iniPath);
        g_api->Log("Saved GMO Trooper preset RAC counts for '%ls' (trooper='%s')", fileName, name);
    } else {
        void* sq = find_squad_for_trooper(activeTr);
        if (!sq) return;
        int32_t n = *(const int32_t*)((const uint8_t*)sq + g_offSquadNumRoster);
        if (n <= 0 || n > 32) return;
        const uint8_t* base = (const uint8_t*)sq + g_offSquadRoster;
        const char* activeCls = (g_offTrooperClassName >= 0) ? read_static_str48((const uint8_t*)activeTr + g_offTrooperClassName) : "";

        uint64_t aggHash = 14695981039346656037ull;
        wchar_t val[2048];
        val[0] = L'\0';
        int members = 0;
        for (int i = 0; i < n; ++i) {
            const uint8_t* m = base + (size_t)i * g_szRosterTrooper;
            if (scope == 1) {
                const char* cls = (g_offTrooperClassName >= 0) ? read_static_str48(m + g_offTrooperClassName) : "";
                if (!same_section_family(activeCls, cls)) continue;
            }
            uint64_t mh = hash_trooper_equipment(m);
            aggHash ^= mh;
            aggHash *= 1099511628211ull;
            const char* nm = get_trooper_name_from_roster(m);
            load_trooper_cfg_from_ini(nm);
            TrooperReserveConfig* cfg = find_or_create_trooper_cfg(nm, false);
            wchar_t csv[96];
            format_cfg_csv(cfg, csv, 96);
            if (members > 0) wcsncat(val, L";", 2047 - wcslen(val));
            wcsncat(val, csv, 2047 - wcslen(val));
            members++;
        }
        if (members > 0) {
            wchar_t full[2100];
            _snwprintf(full, 2099, L"%016llX|%d|%ls", (unsigned long long)aggHash, members, val);
            full[2099] = L'\0';
            WritePrivateProfileStringW(scope == 1 ? L"GmoPreset_Section" : L"GmoPreset_Unit", key, full, g_iniPath);
            g_api->Log("Saved GMO %s preset RAC counts for '%ls' (%d members)", scope == 1 ? "Section" : "Unit", fileName, members);
        }
    }
}

static bool try_restore_gmo_preset_by_hash(int scope, uint64_t targetHash, void* sq, const char* activeCls, void* activeTr) {
    if (!g_iniPath[0] || targetHash == 0) return false;
    const wchar_t* sec = (scope == 0) ? L"GmoPreset_Trooper" : (scope == 1 ? L"GmoPreset_Section" : L"GmoPreset_Unit");
    wchar_t keys[4096];
    memset(keys, 0, sizeof(keys));
    DWORD got = GetPrivateProfileStringW(sec, NULL, L"", keys, 4095, g_iniPath);
    if (got == 0) return false;

    wchar_t targetHex[20];
    _snwprintf(targetHex, 19, L"%016llX", (unsigned long long)targetHash);
    targetHex[19] = L'\0';

    for (const wchar_t* k = keys; *k; k += wcslen(k) + 1) {
        wchar_t val[2100];
        memset(val, 0, sizeof(val));
        if (GetPrivateProfileStringW(sec, k, L"", val, 2099, g_iniPath) == 0) continue;
        if (_wcsnicmp(val, targetHex, 16) != 0 || val[16] != L'|') continue;

        if (scope == 0) {
            int parsed[11];
            if (parse_cfg_csv(val + 17, parsed) && activeTr) {
                const char* name = get_trooper_name_from_roster(activeTr);
                push_preset_undo(name);
                apply_vals_to_trooper(name, parsed);
                g_api->Log("Restored GMO Trooper preset RAC counts '%ls' -> trooper='%s'", k, name);
                return true;
            }
        } else if (sq) {
            const wchar_t* p = val + 17;
            int expectedMembers = (int)wcstol(p, NULL, 10);
            const wchar_t* bar = wcschr(p, L'|');
            if (!bar || expectedMembers <= 0) continue;
            p = bar + 1;

            int32_t n = *(const int32_t*)((const uint8_t*)sq + g_offSquadNumRoster);
            if (n <= 0 || n > 32) return false;
            const uint8_t* base = (const uint8_t*)sq + g_offSquadRoster;
            int applied = 0;
            for (int i = 0; i < n && p && *p; ++i) {
                const uint8_t* m = base + (size_t)i * g_szRosterTrooper;
                if (scope == 1) {
                    const char* cls = (g_offTrooperClassName >= 0) ? read_static_str48(m + g_offTrooperClassName) : "";
                    if (!same_section_family(activeCls, cls)) continue;
                }
                int parsed[11];
                if (parse_cfg_csv(p, parsed)) {
                    const char* nm = get_trooper_name_from_roster(m);
                    apply_vals_to_trooper(nm, parsed);
                    applied++;
                }
                const wchar_t* semi = wcschr(p, L';');
                p = semi ? (semi + 1) : NULL;
            }
            if (applied > 0) {
                g_api->Log("Restored GMO %s preset RAC counts '%ls' (%d members)", scope == 1 ? "Section" : "Unit", k, applied);
                return true;
            }
        }
    }
    return false;
}

static void poll_gmo_preset_saves(void* activeTr) {
    if (!g_gmoPresetRoot[0] || !activeTr) return;
    DWORD nowTick = GetTickCount();
    if (g_gmoWatchInit && (nowTick - g_gmoLastPollTick) < 300u) return;
    g_gmoLastPollTick = nowTick;

    static const wchar_t* kSubDirs[3] = { L"trooper", L"section", L"unit" };
    for (int sc = 0; sc < 3; ++sc) {
        wchar_t pattern[4200];
        _snwprintf(pattern, 4199, L"%ls\\%ls\\*.ini", g_gmoPresetRoot, kSubDirs[sc]);
        pattern[4199] = L'\0';
        WIN32_FIND_DATAW fd;
        HANDLE hFind = FindFirstFileW(pattern, &fd);
        if (hFind == INVALID_HANDLE_VALUE) continue;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            uint64_t wt = ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | (uint64_t)fd.ftLastWriteTime.dwLowDateTime;
            int found = -1;
            for (int i = 0; i < g_gmoWatchCount; ++i) {
                if (g_gmoWatch[i].scope == sc && _wcsicmp(g_gmoWatch[i].fileName, fd.cFileName) == 0) {
                    found = i;
                    break;
                }
            }
            if (found < 0) {
                if (g_gmoWatchCount < MAX_GMO_PRESETS) {
                    GmoPresetWatchEntry* e = &g_gmoWatch[g_gmoWatchCount++];
                    e->scope = sc;
                    wcsncpy(e->fileName, fd.cFileName, 127);
                    e->fileName[127] = L'\0';
                    e->writeTime = wt;
                }
                if (g_gmoWatchInit) {
                    save_gmo_preset_sidecar(sc, fd.cFileName, activeTr);
                }
            } else if (g_gmoWatch[found].writeTime != wt) {
                g_gmoWatch[found].writeTime = wt;
                if (g_gmoWatchInit) {
                    save_gmo_preset_sidecar(sc, fd.cFileName, activeTr);
                }
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }
    g_gmoWatchInit = true;
}

/* --- Hook: Roster::Save (Detect GMO Trooper/Section/Unit Preset Apply) --- */

static void hook_roster_save_post(DK2ML_Regs* regs, void* user) {
    (void)regs;
    (void)user;
    if (!g_optEnabled) return;
    void* activeTr = get_active_customize_trooper();
    if (!activeTr) return;
    void* sq = find_squad_for_trooper(activeTr);
    if (!sq || sq != g_squadSnap.squadPtr) {
        refresh_squad_snapshot(activeTr);
        return;
    }

    int32_t n = *(const int32_t*)((const uint8_t*)sq + g_offSquadNumRoster);
    if (n <= 0 || n > 32 || n != g_squadSnap.count) {
        refresh_squad_snapshot(activeTr);
        return;
    }

    const uint8_t* base = (const uint8_t*)sq + g_offSquadRoster;
    const char* activeCls = (g_offTrooperClassName >= 0) ? read_static_str48((const uint8_t*)activeTr + g_offTrooperClassName) : "";
    int changedTotal = 0;
    int changedOtherSec = 0;
    for (int i = 0; i < n; ++i) {
        const uint8_t* m = base + (size_t)i * g_szRosterTrooper;
        uint64_t h = hash_trooper_equipment(m);
        if (is_trooper_managed_paste(m)) {
            /* Trooper is under an active or recently-ended managed paste (e.g. GMO):
             * sync snapshot hash and skip automatic whole-loadout count copying. */
            g_squadSnap.hashes[i] = h;
            continue;
        }
        if (h != g_squadSnap.hashes[i]) {
            changedTotal++;
            const char* cls = (g_offTrooperClassName >= 0) ? read_static_str48(m + g_offTrooperClassName) : "";
            if (!same_section_family(activeCls, cls)) changedOtherSec++;
        }
    }

    if (changedTotal > 0) {
        bool restored = false;
        if (changedOtherSec > 0) {
            uint64_t unitHash = 14695981039346656037ull;
            for (int i = 0; i < n; ++i) {
                unitHash ^= hash_trooper_equipment(base + (size_t)i * g_szRosterTrooper);
                unitHash *= 1099511628211ull;
            }
            restored = try_restore_gmo_preset_by_hash(2, unitHash, sq, activeCls, activeTr);
        }
        if (!restored && changedTotal > 1) {
            uint64_t secHash = 14695981039346656037ull;
            for (int i = 0; i < n; ++i) {
                const uint8_t* m = base + (size_t)i * g_szRosterTrooper;
                const char* cls = (g_offTrooperClassName >= 0) ? read_static_str48(m + g_offTrooperClassName) : "";
                if (!same_section_family(activeCls, cls)) continue;
                secHash ^= hash_trooper_equipment(m);
                secHash *= 1099511628211ull;
            }
            restored = try_restore_gmo_preset_by_hash(1, secHash, sq, activeCls, activeTr);
        }
        if (!restored) {
            uint64_t trHash = hash_trooper_equipment(activeTr);
            restored = try_restore_gmo_preset_by_hash(0, trHash, sq, activeCls, activeTr);
        }
        /* Modded Paste-All fallback (e.g. GMO / Trooper Toolbox / era's UI bulk paste):
         * when multiple troopers changed and no saved GMO preset hash matched, copy RAC counts
         * from the copied/active source trooper to changed squadmates with matching equipment. */
        if (!restored && changedTotal >= 2) {
            void* gameGui = g_ppGameGUI ? *g_ppGameGUI : NULL;
            void* copiedTr = (gameGui && g_offGameGuiCustCopied >= 0) ? *(void**)((uint8_t*)gameGui + g_offGameGuiCustCopied) : NULL;
            void* srcTr = (copiedTr && find_squad_for_trooper(copiedTr) == sq) ? copiedTr : activeTr;
            const char* srcName = get_trooper_name_from_roster(srcTr);
            if (srcName[0]) {
                uint64_t srcHash = hash_trooper_equipment(srcTr);
                const char* srcCls = (g_offTrooperClassName >= 0) ? read_static_str48((const uint8_t*)srcTr + g_offTrooperClassName) : "";
                int pasted = 0;
                for (int i = 0; i < n; ++i) {
                    const uint8_t* m = base + (size_t)i * g_szRosterTrooper;
                    if ((const void*)m == srcTr) continue;
                    if (is_trooper_managed_paste(m)) continue;
                    uint64_t mh = hash_trooper_equipment(m);
                    if (mh == g_squadSnap.hashes[i]) continue;
                    const char* mCls = (g_offTrooperClassName >= 0) ? read_static_str48(m + g_offTrooperClassName) : "";
                    if (mh == srcHash || same_section_family(srcCls, mCls)) {
                        const char* mName = get_trooper_name_from_roster(m);
                        if (mName[0]) {
                            copy_trooper_cfg(srcName, mName);
                            pasted++;
                        }
                    }
                }
                if (pasted > 0) {
                    restored = true;
                    g_api->Log("Roster::Save bulk Paste-All synced RAC counts from '%s' to %d troopers", srcName, pasted);
                }
            }
        }
        if (restored) {
            refresh_loadout_value_texts(activeTr);
            g_pendingStatsRefresh = true;
        }
        refresh_squad_snapshot(activeTr);
    }
}

/* --- Hook: GUI::sAction::Execute (era's UI Enhancements Loadout Preset Save/Load/Erase/Undo) --- */

static int hook_gui_action_execute_pre(DK2ML_Regs* regs, void* user) {
    (void)user;
    regs->scratch[0] = g_optEnabled ? DK2ML_Arg(regs, 0) : 0;
    return DK2ML_CALL_ORIGINAL;
}

static void hook_gui_action_execute_post(DK2ML_Regs* regs, void* user) {
    (void)user;
    const uint8_t* act = (const uint8_t*)(uintptr_t)regs->scratch[0];
    if (!act || !g_optEnabled || !g_iniPath[0]) return;

    int32_t actType = *(const int32_t*)(act + g_offGuiActionType);
    const char* targetName = *(const char* const*)(act + g_offGuiActionTargetName);
    void* owner = *(void* const*)(act + g_offGuiActionOwner);
    if (!targetName || !targetName[0]) return;

    if (actType == (int32_t)g_guiActPlaySound) {
        if (strcmp(targetName, "gui_customize_equip") == 0) {
            g_lastEquipSoundOwner = owner;
            g_lastEquipSoundTick = GetTickCount();
        }
        return;
    }

    if (actType != (int32_t)g_guiActCallback) return;
    if (strncmp(targetName, "#dk2ml_lo_", 10) != 0) return;

    void* tr = get_active_customize_trooper();
    if (!tr) return;
    const char* name = get_trooper_name_from_roster(tr);
    if (!name[0]) return;
    const char* unit = (g_offTrooperUnit >= 0) ? read_static_str48((const uint8_t*)tr + g_offTrooperUnit) : "";
    if (!unit[0]) unit = "default";

    const char* suf = targetName + 10;

    if (strcmp(suf, "undo") == 0) {
        if (pop_preset_undo(name)) {
            refresh_loadout_value_texts(tr);
            g_pendingStatsRefresh = true;
        }
        return;
    }

    if (strcmp(suf, "my_default") == 0) {
        if (owner == g_lastEquipSoundOwner && (GetTickCount() - g_lastEquipSoundTick) < 120u) {
            push_preset_undo(name);
            int defVals[11] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
            apply_vals_to_trooper(name, defVals);
            refresh_loadout_value_texts(tr);
            g_pendingStatsRefresh = true;
            g_api->Log("Era preset default clicked -> reset RAC counts for '%s'", name);
        }
        return;
    }

    bool isTeam = false;
    int slotNum = 0;
    const char* tail = NULL;
    if (strncmp(suf, "my_", 3) == 0 && suf[3] >= '1' && suf[3] <= '5') {
        isTeam = false;
        slotNum = suf[3] - '0';
        tail = suf + 4;
    } else if (strncmp(suf, "team_", 5) == 0 && suf[5] >= '1' && suf[5] <= '5') {
        isTeam = true;
        slotNum = suf[5] - '0';
        tail = suf + 6;
    } else {
        return;
    }

    const wchar_t* sec = isTeam ? L"EraPreset_Team" : L"EraPreset_My";
    wchar_t baseKey[64], fullKey[80];
    sanitize_ini_key(isTeam ? unit : name, baseKey, 64);
    _snwprintf(fullKey, 79, L"%ls_%d", baseKey, slotNum);
    fullKey[79] = L'\0';

    if (strcmp(tail, "_save") == 0) {
        load_trooper_cfg_from_ini(name);
        TrooperReserveConfig* cfg = find_or_create_trooper_cfg(name, false);
        wchar_t csv[96];
        format_cfg_csv(cfg, csv, 96);
        WritePrivateProfileStringW(sec, fullKey, csv, g_iniPath);
        g_api->Log("Saved Era %s preset #%d RAC counts for '%s' (%ls)", isTeam ? "Team" : "My", slotNum, name, csv);
    } else if (strcmp(tail, "_erase") == 0) {
        WritePrivateProfileStringW(sec, fullKey, NULL, g_iniPath);
        g_api->Log("Erased Era %s preset #%d RAC counts", isTeam ? "Team" : "My", slotNum);
    } else if (tail[0] == '\0') {
        /* Genuine click (not hover/hoverEnd): verified by gui_customize_equip sound right before Callback */
        if (owner == g_lastEquipSoundOwner && (GetTickCount() - g_lastEquipSoundTick) < 120u) {
            wchar_t buf[96] = {0};
            if (GetPrivateProfileStringW(sec, fullKey, L"", buf, 95, g_iniPath) > 0) {
                int parsed[11];
                if (parse_cfg_csv(buf, parsed)) {
                    push_preset_undo(name);
                    apply_vals_to_trooper(name, parsed);
                    refresh_loadout_value_texts(tr);
                    g_pendingStatsRefresh = true;
                    g_api->Log("Loaded Era %s preset #%d RAC counts for '%s' (%ls)", isTeam ? "Team" : "My", slotNum, name, buf);
                }
            }
        }
    }
}

/* --- Frame Event: Keep Native Loadout Widgets Positioned & Synced --- */

static void on_frame(const DK2ML_Event* ev, void* user) {
    (void)ev;
    (void)user;
    ensure_gui_widgets_bound();
    coop_tick_sync();
    if (!g_guiAttached) return;

    void* tr = g_optEnabled ? get_active_customize_trooper() : NULL;
    if (!tr) {
        if (g_uiPriRoot) g_api->GuiShow(g_uiPriRoot, 0);
        if (g_uiGlRoot)  g_api->GuiShow(g_uiGlRoot,  0);
        if (g_uiSecRoot) g_api->GuiShow(g_uiSecRoot, 0);
        if (g_uiUp1Root) g_api->GuiShow(g_uiUp1Root, 0);
        if (g_uiUp2Root) g_api->GuiShow(g_uiUp2Root, 0);
        if (g_uiSg1Root) g_api->GuiShow(g_uiSg1Root, 0);
        if (g_uiSg2Root) g_api->GuiShow(g_uiSg2Root, 0);
        if (g_uiSg3Root) g_api->GuiShow(g_uiSg3Root, 0);
        return;
    }

    if (g_squadSnap.squadPtr == NULL || find_squad_for_trooper(tr) != g_squadSnap.squadPtr) {
        refresh_squad_snapshot(tr);
    }
    poll_gmo_preset_saves(tr);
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

    /* Works cleanly in both vanilla DK2 (all other mods disabled) and UI overhauls,
     * even on weapons with no alternate ammo types where PrimaryWeaponAmmo is hidden. */
    bool showPri = priWeapon && is_gui_item_visible(priWeapon) && g_custCache.primaryValid;
    bool showGl  = showPri && g_custCache.primaryHasGl;
    bool showSec = secWeapon && is_gui_item_visible(secWeapon) && g_custCache.secondaryValid;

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
        bool hasItem = (g == 2 && g_custCache.supGun[0].valid) || (g_custCache.gear[g].kind != GEAR_NONE);
        bool showGear = card && is_gui_item_visible(card) && hasItem;
        if (showGear) {
            position_gear_widget_in_card(gearRoots[g], card, g);
            g_api->GuiShow(gearRoots[g], 1);
        } else {
            g_api->GuiShow(gearRoots[g], 0);
        }
    }

    static const char* kSupExtraNames[2] = { "SupportGear2", "SupportGear3" };
    void* supExtraRoots[2] = { g_uiSg2Root, g_uiSg3Root };
    for (int s = 0; s < 2; ++s) {
        if (!supExtraRoots[s]) continue;
        void* card = g_api->GuiFind(custScreen, kSupExtraNames[s]);
        bool hasSupItem = g_custCache.supGun[s + 1].valid || (g_custCache.gear[s + 3].kind != GEAR_NONE);
        bool showSup = card && is_gui_item_visible(card) && hasSupItem;
        if (showSup) {
            position_gear_widget_in_card(supExtraRoots[s], card, s + 3);
            g_api->GuiShow(supExtraRoots[s], 1);
        } else {
            g_api->GuiShow(supExtraRoots[s], 0);
        }
    }

    refresh_loadout_value_texts(tr);
}

/* --- Loader Lifecycle Events --- */

static void on_gui_loaded(const DK2ML_Event* ev, void* user) {
    (void)ev;
    (void)user;
    g_hidHudCurrentAmmo = false;
    reset_gui_handles();
    ensure_gui_widgets_bound();
}

static void on_state_changed(const DK2ML_Event* ev, void* user) {
    (void)user;
    if (!ev) return;
    if (ev->newState != g_gameStateRunning) {
        g_hidHudCurrentAmmo = false;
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
    g_hidHudCurrentAmmo = false;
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
    g_vtHumanTemplate = g_api->ResolveSymbol("Human_Template::`vftable'");
    g_pRosterSquads = g_api->ResolveSymbol("Roster::m_squads");

    /* Functions (exact PDB-verified signatures; optional ones fall back gracefully when inlined) */
    g_fnFirearmCancelReload = (FnFirearmCancelReload)g_api->ResolveSymbol("Firearm::CancelReload");
    if (!req_sym("GUI::StaticText::ChangeText", &tmp)) return false;
    g_fnStaticTextChangeText = (FnStaticTextChangeText)tmp;
    if (!req_sym("?GetEquipment_NoError@ObjectLibrary@@QEBAPEBVEquipment_Template@@I@Z", &tmp)) return false;
    g_fnObjLibGetEqpByHash = (FnObjLibGetEqpByHash)tmp;
    if (!req_sym("?GetEquipment@ObjectLibrary@@QEBAPEBVEquipment_Template@@PEBD@Z", &tmp)) return false;
    g_fnObjLibGetEqpByName = (FnObjLibGetEqpByName)tmp;
    g_fnObjLibGetEntityByName = (FnObjLibGetEntityByName)g_api->ResolveSymbol("?GetEntity@ObjectLibrary@@QEAAPEBVEntity_Template@@PEBD@Z");
    g_fnEquipmentNew = (FnEquipmentNew)g_api->ResolveSymbol("?New@Equipment@@SAPEAV1@PEBD@Z");
    g_fnInvEquip = (FnInvEquip)g_api->ResolveSymbol("?Equip@Inventory_Server@@QEAAXPEAVEquipment@@W4eType@Inventory@@PEAVHuman_Server@@@Z");
    g_fnInvUnequip = g_api->ResolveSymbol("?Unequip@Inventory_Server@@QEAAXW4eType@Inventory@@@Z");
    g_fnHumanSetEquippedItem = (FnHumanSetEquippedItem)g_api->ResolveSymbol("?SetEquippedItem@Human_Server@@AEAAXW4eType@Inventory@@@Z");
    g_fnProcessCmdDiscardWeapon = g_api->ResolveSymbol("Human_Server::ProcessCmdDiscardWeapon");
    if (!req_sym("?Net_SendChatMessage@GameClient@@AEAAXPEBD@Z", &tmp)) return false;
    g_fnNetSendChatMessage = (FnNetSendChatMessage)tmp;
    if (!req_sym("Human_Client::Net_CanLocalClientControl", &tmp)) return false;
    g_fnCanLocalClientControl = (FnCanLocalClientControl)tmp;
    if (!req_sym("?Customize_OnEvent@GameGUI@@AEAA_NIPEBUsEventParams@GUI@@@Z", &tmp)) return false;
    g_fnCustomizeOnEventCall = (FnCustomizeOnEvent)tmp;
    g_fnCustomizeUpdateEqpStats = (FnCustomizeUpdateEqpStats)g_api->ResolveSymbol("Customize_UpdateEquipmentRelatedStats");
    g_fnCustomizeOnTrooperSelectedCall = (FnCustomizeOnTrooperSelected)g_api->ResolveSymbol("?Customize_OnTrooperSelected@GameGUI@@AEAAXPEBUTrooper@Roster@@@Z");
    if (!req_sym("?GetTrooper@sDeploySlot@GameGUI@@QEBAPEBUTrooper@Roster@@XZ", &tmp)) return false;
    g_fnDeploySlotGetTrooper = (FnDeploySlotGetTrooper)tmp;

    /* Hook targets */
    if (!req_sym("Human_Server::Update", &g_fnHumanServerUpdate)) return false;
    if (!req_sym("Firearm::Reload", &g_fnFirearmReload)) return false;
    if (!req_sym("Firearm::Update", &g_fnFirearmUpdate)) return false;
    if (!req_sym("Firearm::IsMagazineFull", &g_fnFirearmIsMagazineFull)) return false;
    g_fnInvGetMobilityModifiers = g_api->ResolveSymbol("Inventory_Server::GetMobilityModifiers");
    g_fnHumanGetDefaultMoveSpeed = g_api->ResolveSymbol("?GetDefaultMoveSpeed@Human_Server@@QEBAMXZ");
    g_fnHumanGetTurnSpeed = g_api->ResolveSymbol("?GetTurnSpeed@Human_Server@@QEBAMXZ");
    if (!g_fnInvGetMobilityModifiers && (!g_fnHumanGetDefaultMoveSpeed || !g_fnHumanGetTurnSpeed)) {
        g_api->Log("missing symbol: Inventory_Server::GetMobilityModifiers and Human_Server move/turn speed fallback");
        return false;
    }
    if (!req_sym("Human_Server::UpdateConcealmentFactor", &g_fnHumanUpdateConcealment)) return false;
    g_fnHumanUpdateConcealmentCall = (FnHumanUpdateConcealment)g_fnHumanUpdateConcealment;
    g_fnEqpGetTotalMobilityPct = g_api->ResolveSymbol("EquipmentHelpers::GetTotalMobilityPercent");
    g_fnUpdateStatsBar = g_api->ResolveSymbol("UpdateStatsBar");
    if (!g_fnEqpGetTotalMobilityPct && !g_fnUpdateStatsBar) {
        g_api->Log("missing symbol: EquipmentHelpers::GetTotalMobilityPercent and UpdateStatsBar fallback");
        return false;
    }
    if (!req_sym("EquipmentHelpers::WorkOutConcealmentFactor", &g_fnEqpWorkOutConcealment)) return false;
    if (!req_sym("GameGUI::UpdateTrooperProfiles", &g_fnUpdateTrooperProfiles)) return false;
    if (!req_sym("GameGUI::Customize_OnPasteLoadout", &g_fnCustomizeOnPaste)) return false;
    if (!req_sym("GameGUI::OpenWaypointMenu", &g_fnOpenWaypointMenu)) return false;
    if (!req_sym("GameGUI::Deploy_UpdateTooltip", &g_fnDeployUpdateTooltip)) return false;
    if (!req_sym("GameGUI::UpdateEntityTooltip", &g_fnUpdateEntityTooltip)) return false;
    if (!req_sym("?OnNewStateReceived@Human_Client@@AEAAXAEBUsHumanState@@@Z", &g_fnHumanClientOnNewState)) return false;
    if (!req_sym("Human_Client::Net_SerializeStateRead", &g_fnHumanClientNetRead)) return false;
    if (!req_sym("Human_Server::Deploy", &g_fnHumanServerDeploy)) return false;
    if (!req_sym("GameServer::OnDeployFinished", &g_fnServerOnDeployFinished)) return false;
    if (!req_sym("?Net_ProcessCommand@GameClient@@AEAAXW4eServerCommand@@IAEBVBitPacker@@D@Z", &g_fnNetProcessCommand)) return false;
    if (!req_sym("?Execute@sAction@GUI@@QEAAXXZ", &g_fnGuiActionExecute)) return false;
    if (!req_sym("Roster::Save", &g_fnRosterSave)) return false;

    /* Sizes */
    if (!req_size("StaticString<48>", &g_szStaticStr48)) return false;
    if (!req_size("ModifiableParamsList::sValue", &g_szModVal)) return false;
    if (!req_size("GUI::Item::sItemEventProperties", &g_szItemEventProps)) return false;
    if (!req_size("Equipment_Client", &g_szEqpClient)) return false;
    if (!req_size("GameClient::MultiplayerChatMsg", &g_szChatMsg)) return false;
    if (!req_size("sClient", &g_szServerClient)) return false;
    if (!req_size("Roster::Trooper", &g_szRosterTrooper)) return false;

    /* Field offsets */
    if (!req_field("GameCommon", "m_entityPool", &g_offEntityPool)) return false;
    if (!req_field("GameCommon", "m_gameTime", &g_offGameCommonTime)) return false;
    if (!req_field("Entity_Common", "m_id", &g_offEntityId)) return false;
    g_offCmdInvItem = g_api->GetFieldOffset("Human_Server::sCommand", "inventoryItem");

    if (!req_field("Human_Server", "m_humanType", &g_offHumanServerType)) return false;
    g_offHumanServerExpendable = g_api->GetFieldOffset("Human_Server", "m_expendable");
    if (!req_field("sMobilityModifiers", "moveSpeedModifierPercent", &g_offMobModMove)) return false;
    if (!req_field("sMobilityModifiers", "turnSpeedModifierPercent", &g_offMobModTurn)) return false;
    if (!req_field("Human_Server", "m_inventory", &g_offHumanServerInventory)) return false;
    if (!req_field("Human_Server", "m_pEquippedItem", &g_offHumanServerEquipped)) return false;
    if (!req_field("Human_Server", "m_specs", &g_offHumanServerSpecs)) return false;
    if (!req_field("HumanSpecs", "concealmentFactor", &g_offHumanSpecsConcealment)) return false;

    if (!req_field("Human_Client", "m_humanId", &g_offHumanClientHumanId)) return false;
    if (!req_field("Human_Client", "m_inventory", &g_offHumanClientInventory)) return false;
    if (!req_field("Human_Client", "m_equippedInventorySlot", &g_offHumanClientEqpSlot)) return false;
    if (!req_field("Equipment_Client", "pItem", &g_offEqpClientItem)) return false;
    if (!req_field("Equipment_Client", "quantity", &g_offEqpClientQty)) return false;

    if (!req_field("GameClient", "m_server", &g_offGameClientServer)) return false;
    if (!req_field("GameClient", "m_chatMsgs", &g_offGameClientChatMsgs)) return false;
    if (!req_field("GameClient", "m_numChatMsgs", &g_offGameClientNumChatMsgs)) return false;
    if (!req_field("GameClient::Server", "state", &g_offGcServerState)) return false;
    if (!req_field("GameClient::Server", "clientIndex", &g_offGcServerClientIndex)) return false;
    if (!req_field("GameClient::MultiplayerChatMsg", "txt", &g_offChatMsgTxt)) return false;
    if (!req_field("GameServer", "m_clients", &g_offGameServerClients)) return false;
    if (!req_field("sClient", "state", &g_offServerClientState)) return false;

    if (!req_field("GUI::sAction", "owner", &g_offGuiActionOwner)) return false;
    if (!req_field("GUI::sAction", "action", &g_offGuiActionType)) return false;
    if (!req_field("GUI::sAction", "targetName", &g_offGuiActionTargetName)) return false;

    if (!req_field("List<Roster::Squad *>", "m_list", &g_offListSquadPtr)) return false;
    if (!req_field("List<Roster::Squad *>", "m_elements", &g_offListSquadElements)) return false;
    if (!req_field("Roster::Squad", "numInRoster", &g_offSquadNumRoster)) return false;
    if (!req_field("Roster::Squad", "roster", &g_offSquadRoster)) return false;
    if (!req_field("Roster::Trooper", "unit", &g_offTrooperUnit)) return false;
    if (!req_field("Roster::Trooper", "className", &g_offTrooperClassName)) return false;
    if (!req_field("sHumanId", "name", &g_offHumanIdName)) return false;
    if (!req_field("StaticString<48>", "m_szString", &g_offStaticStr48Buf)) return false;
    if (!req_field("StaticString<48>", "m_hash", &g_offStaticStr48Hash)) return false;
    if (!req_field("StaticString<32>", "m_szString", &g_offStaticStr32Buf)) return false;

    if (!req_field("Inventory_Server", "m_equipment", &g_offInvEquipment)) return false;
    if (!req_field("Equipment", "m_pTemplate", &g_offEqpTemplate)) return false;
    if (!req_field("Equipment", "m_state", &g_offEqpState)) return false;
    if (!req_field("Equipment", "m_stateNext", &g_offEqpStateNext)) return false;
    if (!req_field("Equipment", "m_stateTimer", &g_offEqpStateTimer)) return false;
    if (!req_field("Equipment", "m_quantity", &g_offEqpQuantity)) return false;
    if (!req_field("Equipment_Template", "type", &g_offEqpTmplType)) return false;
    if (!req_field("Equipment_Template", "name", &g_offEqpTmplName)) return false;
    if (!req_field("Equipment_Template", "category", &g_offEqpTmplCategory)) return false;
    g_offEqpTmplDiscardEntity = g_api->GetFieldOffset("Equipment_Template", "discardWithEntityWhenEmpty");
    if (!req_field("Equipment_Template", "quantity", &g_offEqpTmplQuantity)) return false;
    if (!req_field("Equipment_Template", "mobilityModifiers", &g_offEqpTmplMobility)) return false;
    if (!req_field("Equipment_Template", "concealmentModifier", &g_offEqpTmplConcealment)) return false;
    if (!req_field("HashedString", "m_pString", &g_offHashedStrPtr)) return false;

    if (!req_field("ModifiableParamsList", "params", &g_offModParamsList)) return false;
    if (!req_field("List<ModifiableParamsList::sValue>", "m_list", &g_offListValPtr)) return false;
    if (!req_field("List<ModifiableParamsList::sValue>", "m_elements", &g_offListValElements)) return false;
    if (!req_field("ModifiableParamsList::sValue", "name", &g_offModValName)) return false;
    if (!req_field("ModifiableParamsList::sValue", "val", &g_offModValFloat)) return false;

    if (!req_field("Firearm", "m_closedBolt", &g_offFirearmClosedBolt)) return false;
    if (!req_field("Firearm", "m_isCurrentlyCyclicReloading", &g_offFirearmCyclicReloading)) return false;
    if (!req_field("Firearm", "m_magSizeBullets", &g_offFirearmMagSize)) return false;
    if (!req_field("Firearm", "m_magSizeProjectiles", &g_offFirearmMagSizeProj)) return false;
    if (!req_field("EqpFirearm_Template", "pProjectileParams", &g_offFirearmTmplProjParams)) return false;
    g_offProjParamsMaxVelocity = g_api->GetFieldOffset("ProjectileParams", "maxVelocity");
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
    if (!req_enum("Inventory::eType", "SUPPORT_GEAR2", &g_slotSupport2)) return false;
    if (!req_enum("Inventory::eType", "SUPPORT_GEAR3", &g_slotSupport3)) return false;
    if (!req_enum("eEquipmentState", "EQUIPMENT_STATE_HOLSTERED", &g_stateHolstered)) return false;
    if (!req_enum("eEquipmentState", "FIREARM_STATE_RELOADING", &g_stateReloading)) return false;
    if (!req_enum("eEquipmentState", "FIREARM_STATE_READIED", &g_stateReadied)) return false;
    if (!req_enum("eEquipmentState", "FIREARM_STATE_RELOADING_TO_READIED", &g_stateReloadToReadied)) return false;
    if (!req_enum("GUI::Item::eItemEventType", "EVENT_CLICK", &g_guiEventClick)) return false;
    if (!req_enum("GUI::Events::eEventType", "GUI_GAME_CUSTOMIZE_HOVER_LIST_ITEM_END", &g_guiEvHoverListEnd)) return false;
    if (!req_enum("eActionType", "ACTION_GRENADE_LAUNCHER", &g_actionGrenadeLauncher)) return false;
    if (!req_enum("eActionType", "ACTION_ROCKET_LAUNCHER", &g_actionRocketLauncher)) return false;
    if (!req_enum("eActionType", "ACTION_THROW_GRENADE", &g_actionThrowGrenade)) return false;
    if (!req_enum("eActionType", "ACTION_PLANT_EXPLOSIVES", &g_actionPlantExplosives)) return false;
    if (!req_enum("eActionType", "ACTION_BREACHER_SHOTGUN", &g_actionBreacherShotgun)) return false;
    if (!req_enum("eServerCommand", "SCMD_CHAT_MSG", &g_scmdChatMsg)) return false;
    if (!req_enum("GameClient::Server::eServerState", "STATE_CONNECTED", &g_gcServerConnected)) return false;
    if (!req_enum("sClient::eClientState", "STATE_CONNECTED", &g_srvClientConnected)) return false;
    if (!req_enum("GUI::eAction", "ACTION_PLAY_SOUND", &g_guiActPlaySound)) return false;
    if (!req_enum("GUI::eAction", "ACTION_CALLBACK", &g_guiActCallback)) return false;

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
#define RAC_HDR(lbl) { .structSize = sizeof(DK2ML_Option), .type = DK2ML_OPTION_HEADER, .label = (lbl) }
#define RAC_BOOL(lbl, tip, ptr) { .structSize = sizeof(DK2ML_Option), .type = DK2ML_OPTION_BOOL, .label = (lbl), .tooltip = (tip), .value = (ptr), .onChange = on_option_changed }
#define RAC_INT(lbl, tip, ptr, lo, hi, fmt) { .structSize = sizeof(DK2ML_Option), .type = DK2ML_OPTION_INT, .label = (lbl), .tooltip = (tip), .value = (ptr), .min = (lo), .max = (hi), .format = (fmt), .onChange = on_option_changed }
#define RAC_FLOAT(lbl, tip, ptr, hi, fmt) { .structSize = sizeof(DK2ML_Option), .type = DK2ML_OPTION_FLOAT, .label = (lbl), .tooltip = (tip), .value = (ptr), .min = 0.0f, .max = (hi), .format = (fmt), .onChange = on_option_changed }
#define RAC_RESET_BTN(id, tip) { .structSize = sizeof(DK2ML_Option), .type = DK2ML_OPTION_BUTTON, .label = "Set to Default", .tooltip = (tip), .onChange = on_reset_slider_default, .user = (void*)(uintptr_t)(id) }

    DK2ML_Option opts[] = {
        RAC_HDR("General"),
        RAC_BOOL("Enable Realistic Ammo Count", "Enforces finite reserve magazines/shells on Primary and Secondary firearms and customizable 40mm UBGL counts (DShK/mounted weapons excluded).", &g_optEnabled),
        RAC_BOOL("Simulated Separate Magazine Tracking", "ON (Realistic): first cycle loads initial reserve mags #1..#N in order and retains partial mags; after initial cycle, loads the fullest remaining mag. OFF (CoD Style): pooled reserve ammo.", &g_optSeparateMags),
        RAC_BOOL("Hide In-Game Current Mag Ammo UI", "Opt-in (default OFF): hides the current magazine round counter (e.g. 27/30) on the upper-left trooper HUD, in-mission hover card, and breaching shotgun radial counter.", &g_optHideHudCurrentAmmo),
        RAC_BOOL("Hide In-Game Reserve Mag / Ammo Pool UI", "Opt-in (default OFF): hides the reserve magazines [mags] / ammo pool (rounds) readout on the in-mission HUD and breaching shotgun counters.", &g_optHideHudReserve),

        RAC_HDR("Default Reserve Counts & Controls"),
        RAC_INT("Default Primary Reserve Mags", "Default reserve magazines carried for magazine-fed Primary weapons (0-30, in addition to 1 loaded in the gun).", &g_optDefaultPrimaryMags, 0.0f, (float)MAX_PRIMARY_MAGS, "%d mags"),
        RAC_RESET_BTN(RESET_DEF_PRI_MAGS, "Reset Default Primary Reserve Mags to 5 mags."),
        RAC_INT("Default Secondary Reserve Mags", "Default reserve magazines carried for magazine-fed Secondary weapons (0-30, in addition to 1 loaded in the gun).", &g_optDefaultSecondaryMags, 0.0f, (float)MAX_SECONDARY_MAGS, "%d mags"),
        RAC_RESET_BTN(RESET_DEF_SEC_MAGS, "Reset Default Secondary Reserve Mags to 3 mags."),
        RAC_INT("Default Reserve Shells (Shotguns / Revolvers)", "Default loose reserve shells carried for shell-by-shell (cyclic reload) weapons (0-48, in addition to loaded tube/cylinder).", &g_optDefaultShells, 0.0f, (float)MAX_RESERVE_SHELLS, "%d shells"),
        RAC_RESET_BTN(RESET_DEF_SHELLS, "Reset Default Reserve Shells to 16 shells."),
        RAC_INT("Shell Shift+Click Step", "Number of shells added or removed when Shift+clicking +/- on shell-by-shell weapons in the loadout screen (2-12, default 4).", &g_optShellShiftStep, 2.0f, 12.0f, "+/- %d"),
        RAC_RESET_BTN(RESET_SHELL_STEP, "Reset Shell Shift+Click Step to +/- 4."),

        RAC_HDR("Mobility Impact (Per Mag / Shell / GL / Gear)"),
        RAC_BOOL("Enable Mobility Impact (Penalties & Bonuses)", "OFF (default): mod does not modify Mobility (vanilla only). ON: applies the mod's per-item mobility penalties and bonuses.", &g_optMobImpact),
        RAC_FLOAT("Mobility per Primary Round", "Move speed % penalty/bonus based on total reserve Primary rounds (e.g. 6x30rd = 3x60rd). Specifically, you can modify per 30 reserve rounds impact relative to the 150-round baseline. 0.00% disables.", &g_optMobPerPriMag, 15.0f, "%.2f%%"),
        RAC_RESET_BTN(RESET_MOB_PRI_MAG, "Reset Mobility per Primary Round to 1.00% (per 30 rounds)."),
        RAC_FLOAT("Mobility per Secondary Round", "Move speed % penalty/bonus based on total reserve Secondary rounds (e.g. 6x15rd = 3x30rd). Specifically, you can modify per 15 reserve rounds impact relative to the 45-round baseline. 0.00% disables.", &g_optMobPerSecMag, 10.0f, "%.2f%%"),
        RAC_RESET_BTN(RESET_MOB_SEC_MAG, "Reset Mobility per Secondary Round to 0.50% (per 15 rounds)."),
        RAC_FLOAT("Mobility per Shotgun Shell", "Move speed % penalty per extra shell-by-shell round above baseline (and bonus below baseline). 0.00% disables.", &g_optMobPerShell, 8.0f, "%.2f%%"),
        RAC_RESET_BTN(RESET_MOB_SHELL, "Reset Mobility per Shotgun Shell to 0.25%."),
        RAC_FLOAT("Mobility per 40mm UBGL Round", "Move speed % penalty per extra underbarrel grenade launcher round above weapon default (and bonus below). 0.00% disables.", &g_optMobPerGl, 15.0f, "%.2f%%"),
        RAC_RESET_BTN(RESET_MOB_UBGL, "Reset Mobility per 40mm UBGL Round to 0.50%."),
        RAC_FLOAT("Mobility per Explosive", "Move speed % penalty per extra explosive charge above item default (Breaching Charges/C4 = 1.0x, Slap Charges = 0.75x). 0.00% disables.", &g_optMobPerExplosive, 15.0f, "%.2f%%"),
        RAC_RESET_BTN(RESET_MOB_EXPLOSIVE, "Reset Mobility per Explosive to 1.50%."),
        RAC_FLOAT("Mobility per Handheld", "Move speed % penalty per handheld grenade carried (pack-size XML differences normalized). Mini/V40 = 0.60x, Flashbang/Smoke = 1.0x, Frag/Lethal = 1.30x; glowsticks excluded. 0.00% disables.", &g_optMobPerHandheld, 15.0f, "%.2f%%"),
        RAC_RESET_BTN(RESET_MOB_HANDHELD, "Reset Mobility per Handheld to 0.75%."),
        RAC_FLOAT("Mobility per Standalone GL Round", "Move speed % penalty per extra standalone grenade launcher round (M320/M79/MGL) above item default. 0.00% disables.", &g_optMobPerStdGl, 15.0f, "%.2f%%"),
        RAC_RESET_BTN(RESET_MOB_STD_GL, "Reset Mobility per Standalone GL Round to 0.50%."),
        RAC_FLOAT("Mobility per Rocket", "Move speed % penalty per extra rocket launcher round (AT4/RPG/Carl Gustaf) above item default. 0.00% disables.", &g_optMobPerRocket, 25.0f, "%.2f%%"),
        RAC_RESET_BTN(RESET_MOB_ROCKET, "Reset Mobility per Rocket to 3.00%."),

        RAC_HDR("Concealment Impact (Per Mag / Shell / GL / Gear)"),
        RAC_BOOL("Enable Concealment Impact (Penalties & Bonuses)", "OFF (default): mod does not modify Concealment (vanilla only). ON: applies the mod's per-item concealment penalties and bonuses.", &g_optConcealImpact),
        RAC_FLOAT("Concealment per Primary Round", "Concealment penalty/bonus based on total reserve Primary rounds (e.g. 6x30rd = 3x60rd). Specifically, you can modify per 30 reserve rounds impact relative to the 150-round baseline. 0.00 disables.", &g_optConcealPerPriMag, 6.0f, "%.2f"),
        RAC_RESET_BTN(RESET_CONCEAL_PRI_MAG, "Reset Concealment per Primary Round to 0.35 (per 30 rounds)."),
        RAC_FLOAT("Concealment per Secondary Round", "Concealment penalty/bonus based on total reserve Secondary rounds (e.g. 6x15rd = 3x30rd). Specifically, you can modify per 15 reserve rounds impact relative to the 45-round baseline. 0.00 disables.", &g_optConcealPerSecMag, 5.0f, "%.2f"),
        RAC_RESET_BTN(RESET_CONCEAL_SEC_MAG, "Reset Concealment per Secondary Round to 0.15 (per 15 rounds)."),
        RAC_FLOAT("Concealment per Shotgun Shell", "Concealment penalty per extra shell-by-shell round above baseline (and bonus below baseline). 0.00 disables.", &g_optConcealPerShell, 4.0f, "%.2f"),
        RAC_RESET_BTN(RESET_CONCEAL_SHELL, "Reset Concealment per Shotgun Shell to 0.10."),
        RAC_FLOAT("Concealment per 40mm UBGL Round", "Concealment penalty per extra underbarrel grenade launcher round above weapon default (and bonus below). 0.00 disables.", &g_optConcealPerGl, 6.0f, "%.2f"),
        RAC_RESET_BTN(RESET_CONCEAL_UBGL, "Reset Concealment per 40mm UBGL Round to 0.25."),
        RAC_FLOAT("Concealment per Explosive", "Concealment penalty per extra explosive charge above item default (Breaching Charges/C4 = 1.0x, Slap Charges = 0.75x). 0.00 disables.", &g_optConcealPerExplosive, 8.0f, "%.2f"),
        RAC_RESET_BTN(RESET_CONCEAL_EXPLOSIVE, "Reset Concealment per Explosive to 0.60."),
        RAC_FLOAT("Concealment per Handheld", "Concealment penalty per handheld grenade carried (pack-size XML differences normalized). Mini/V40 = 0.60x, Flashbang/Smoke = 1.0x, Frag/Lethal = 1.30x; glowsticks excluded. 0.00 disables.", &g_optConcealPerHandheld, 6.0f, "%.2f"),
        RAC_RESET_BTN(RESET_CONCEAL_HANDHELD, "Reset Concealment per Handheld to 0.30."),
        RAC_FLOAT("Concealment per Standalone GL Round", "Concealment penalty per extra standalone grenade launcher round above item default. 0.00 disables.", &g_optConcealPerStdGl, 6.0f, "%.2f"),
        RAC_RESET_BTN(RESET_CONCEAL_STD_GL, "Reset Concealment per Standalone GL Round to 0.25."),
        RAC_FLOAT("Concealment per Rocket", "Concealment penalty per extra rocket launcher round above item default. 0.00 disables.", &g_optConcealPerRocket, 10.0f, "%.2f"),
        RAC_RESET_BTN(RESET_CONCEAL_ROCKET, "Reset Concealment per Rocket to 1.50."),

        RAC_HDR("Reset All"),
        { .structSize = sizeof(DK2ML_Option), .type = DK2ML_OPTION_BUTTON, .label = "Reset All Sliders to Default",
          .tooltip = "Resets every reserve count, mobility, and concealment slider back to its default value.",
          .onChange = on_reset_slider_default, .user = (void*)(uintptr_t)RESET_ALL_SLIDERS },
    };
#undef RAC_HDR
#undef RAC_BOOL
#undef RAC_INT
#undef RAC_FLOAT
#undef RAC_RESET_BTN
    for (size_t i = 0; i < sizeof(opts) / sizeof(opts[0]); ++i) {
        if (g_api->AddOption(&opts[i]) != DK2ML_OK) {
            g_api->Log("AddOption failed for '%s'", opts[i].label);
            return false;
        }
    }
    return true;
}

/* --- Published Integration Interface: RAC.LoadoutCounts v1 --- */

static const void* rac_api_get_slot_template(const void* trooper, int32_t slot, const char** outItemId) {
    if (outItemId) *outItemId = "";
    if (!trooper || slot < 0 || slot >= 27 || g_offTrooperInventory < 0 || g_szStaticStr48 == 0) {
        return NULL;
    }
    const uint8_t* entry = (const uint8_t*)trooper + g_offTrooperInventory + (size_t)slot * g_szStaticStr48;
    const char* itemId = (const char*)(entry + g_offStaticStr48Buf);
    uint32_t itemHash = *(const uint32_t*)(entry + g_offStaticStr48Hash);
    if (!itemId || !itemId[0]) return NULL;
    if (outItemId) *outItemId = itemId;
    return lookup_equipment_template(itemHash, itemId);
}

static int rac_api_slot_to_gear_idx(int32_t slot) {
    if (slot == (int32_t)g_slotUtility1) return 0;
    if (slot == (int32_t)g_slotUtility2) return 1;
    if (slot == (int32_t)g_slotSupport1) return 2;
    if (slot == (int32_t)g_slotSupport2) return 3;
    if (slot == (int32_t)g_slotSupport3) return 4;
    return -1;
}

static bool rac_api_get_count(const void* trooper, int32_t slot, int32_t* count) {
    if (!trooper || !count) return false;
    const char* trooperName = get_trooper_name_from_roster(trooper);
    if (!trooperName || !trooperName[0]) return false;

    const char* itemId = NULL;
    const void* tmpl = rac_api_get_slot_template(trooper, slot, &itemId);
    if (!tmpl) return false;

    load_trooper_cfg_from_ini(trooperName);

    if (slot == (int32_t)g_slotPrimary || slot == (int32_t)g_slotSecondary) {
        if (*(const int32_t*)((const uint8_t*)tmpl + g_offEqpTmplType) != (int32_t)g_eqpTypeFirearm) {
            return false;
        }
        if (template_get_mag_size(tmpl) <= 0) return false;
        bool isPrimary = (slot == (int32_t)g_slotPrimary);
        bool isCyclic = template_is_cyclic_reload(tmpl);
        *count = (int32_t)get_trooper_reserve_count(trooperName, isPrimary, isCyclic);
        return true;
    }

    int gearIdx = rac_api_slot_to_gear_idx(slot);
    if (gearIdx < 0) return false;

    if (is_support_slot_enum(slot)) {
        int32_t magSz = 0;
        bool isCyclic = false;
        if (template_is_support_firearm(tmpl, &magSz, &isCyclic)) {
            *count = (int32_t)get_trooper_support_firearm_count(trooperName, isCyclic);
            return true;
        }
    }

    int32_t nativeTotal = 0;
    GearItemKind kind = classify_gear_template(tmpl, &nativeTotal);
    if (kind == GEAR_NONE || gear_max_for_kind(kind) <= 0) return false;
    *count = (int32_t)get_trooper_gear_ui_count(trooperName, gearIdx, kind, nativeTotal);
    return true;
}

static void rac_api_maybe_refresh_ui(void* trooper) {
    if (!trooper || is_trooper_managed_paste_active(trooper)) return;
    if (trooper == get_active_customize_trooper()) {
        refresh_loadout_value_texts(trooper);
        g_pendingStatsRefresh = true;
    }
}

static bool rac_api_set_count(void* trooper, int32_t slot, const char* expectedItemId, int32_t count) {
    if (!trooper || !expectedItemId || !expectedItemId[0] || count < 0) return false;
    const char* trooperName = get_trooper_name_from_roster(trooper);
    if (!trooperName || !trooperName[0]) return false;

    const char* itemId = NULL;
    const void* tmpl = rac_api_get_slot_template(trooper, slot, &itemId);
    if (!tmpl || !itemId || _stricmp(itemId, expectedItemId) != 0) return false;

    /* Ensure all other slots' persisted counts for this trooper are loaded before mutating one slot */
    load_trooper_cfg_from_ini(trooperName);

    if (slot == (int32_t)g_slotPrimary || slot == (int32_t)g_slotSecondary) {
        if (*(const int32_t*)((const uint8_t*)tmpl + g_offEqpTmplType) != (int32_t)g_eqpTypeFirearm) {
            return false;
        }
        if (template_get_mag_size(tmpl) <= 0) return false;
        bool isPrimary = (slot == (int32_t)g_slotPrimary);
        bool isCyclic = template_is_cyclic_reload(tmpl);
        set_trooper_reserve_count(trooperName, isPrimary, isCyclic, (int)count);
        rac_api_maybe_refresh_ui(trooper);
        return true;
    }

    int gearIdx = rac_api_slot_to_gear_idx(slot);
    if (gearIdx < 0) return false;

    if (is_support_slot_enum(slot)) {
        int32_t magSz = 0;
        bool isCyclic = false;
        if (template_is_support_firearm(tmpl, &magSz, &isCyclic)) {
            set_trooper_support_firearm_count(trooperName, isCyclic, (int)count);
            rac_api_maybe_refresh_ui(trooper);
            return true;
        }
    }

    int32_t nativeTotal = 0;
    GearItemKind kind = classify_gear_template(tmpl, &nativeTotal);
    if (kind == GEAR_NONE || gear_max_for_kind(kind) <= 0) return false;
    set_trooper_gear_count(trooperName, gearIdx, kind, (int)count);
    rac_api_maybe_refresh_ui(trooper);
    return true;
}

static bool rac_api_get_secondary_count(const void* trooper, int32_t slot, int32_t* count) {
    if (!trooper || !count || slot != (int32_t)g_slotPrimary) return false;
    const char* trooperName = get_trooper_name_from_roster(trooper);
    if (!trooperName || !trooperName[0]) return false;

    const char* itemId = NULL;
    const void* tmpl = rac_api_get_slot_template(trooper, slot, &itemId);
    if (!tmpl || *(const int32_t*)((const uint8_t*)tmpl + g_offEqpTmplType) != (int32_t)g_eqpTypeFirearm) {
        return false;
    }
    int32_t nativeGlMax = 0;
    if (!template_detect_ubgl(tmpl, &nativeGlMax)) return false;

    load_trooper_cfg_from_ini(trooperName);
    *count = (int32_t)get_trooper_gl_reserve(trooperName, nativeGlMax);
    return true;
}

static bool rac_api_set_secondary_count(void* trooper, int32_t slot, const char* expectedItemId, int32_t count) {
    if (!trooper || !expectedItemId || !expectedItemId[0] || count < 0 || slot != (int32_t)g_slotPrimary) {
        return false;
    }
    const char* trooperName = get_trooper_name_from_roster(trooper);
    if (!trooperName || !trooperName[0]) return false;

    const char* itemId = NULL;
    const void* tmpl = rac_api_get_slot_template(trooper, slot, &itemId);
    if (!tmpl || !itemId || _stricmp(itemId, expectedItemId) != 0) return false;
    if (*(const int32_t*)((const uint8_t*)tmpl + g_offEqpTmplType) != (int32_t)g_eqpTypeFirearm) {
        return false;
    }
    int32_t nativeGlMax = 0;
    if (!template_detect_ubgl(tmpl, &nativeGlMax)) return false;

    load_trooper_cfg_from_ini(trooperName);
    set_trooper_gl_count(trooperName, (int)count);
    rac_api_maybe_refresh_ui(trooper);
    return true;
}

static bool rac_api_begin_managed_paste(void* trooper) {
    if (!trooper) return false;
    uint32_t now = GetTickCount();
    int freeIdx = -1;
    for (int i = 0; i < MAX_MANAGED_PASTES; ++i) {
        if (g_managedPastes[i].trooper == trooper) {
            g_managedPastes[i].depth++;
            g_managedPastes[i].endTick = 0;
            return true;
        }
        if (freeIdx < 0) {
            bool expired = (g_managedPastes[i].trooper == NULL) ||
                           (g_managedPastes[i].depth <= 0 &&
                            (g_managedPastes[i].endTick == 0 ||
                             (uint32_t)(now - g_managedPastes[i].endTick) > MANAGED_PASTE_DEFERRED_MS));
            if (expired) freeIdx = i;
        }
    }
    if (freeIdx < 0) return false;
    g_managedPastes[freeIdx].trooper = trooper;
    g_managedPastes[freeIdx].depth = 1;
    g_managedPastes[freeIdx].endTick = 0;
    return true;
}

static void rac_api_end_managed_paste(void* trooper) {
    if (!trooper) return;
    uint32_t now = GetTickCount();
    if (now == 0) now = 1;
    for (int i = 0; i < MAX_MANAGED_PASTES; ++i) {
        if (g_managedPastes[i].trooper != trooper) continue;
        if (g_managedPastes[i].depth > 0) {
            g_managedPastes[i].depth--;
        }
        if (g_managedPastes[i].depth <= 0) {
            g_managedPastes[i].depth = 0;
            g_managedPastes[i].endTick = now;
            /* Sync squad snapshot now so any deferred Roster::Save sees no unmanaged diff */
            sync_squad_snapshot_for_trooper(trooper);
            if (trooper == get_active_customize_trooper()) {
                refresh_loadout_value_texts(trooper);
                g_pendingStatsRefresh = true;
            }
        }
        return;
    }
}

static const RAC_LoadoutCounts_V1 g_racLoadoutCountsApi = {
    sizeof(RAC_LoadoutCounts_V1),
    rac_api_get_count,
    rac_api_set_count,
    rac_api_begin_managed_paste,
    rac_api_end_managed_paste,
    rac_api_get_secondary_count,
    rac_api_set_secondary_count
};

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
    {
        wchar_t localApp[2048] = {0};
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, 2047) > 0) {
            _snwprintf(g_gmoPresetRoot, sizeof(g_gmoPresetRoot) / sizeof(g_gmoPresetRoot[0]) - 1,
                       L"%ls\\KillHouseGames\\DoorKickers2\\loadout_presets", localApp);
            g_gmoPresetRoot[sizeof(g_gmoPresetRoot) / sizeof(g_gmoPresetRoot[0]) - 1] = L'\0';
        }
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
    if (g_fnInvGetMobilityModifiers) {
        if (!install_hook(g_fnInvGetMobilityModifiers, hook_inv_get_mobility_pre, hook_inv_get_mobility_post, "Inventory_Server::GetMobilityModifiers")) return 1;
    } else {
        if (!install_hook(g_fnHumanGetDefaultMoveSpeed, hook_human_get_speed_pre, hook_human_get_move_speed_post, "Human_Server::GetDefaultMoveSpeed")) return 1;
        if (!install_hook(g_fnHumanGetTurnSpeed, hook_human_get_speed_pre, hook_human_get_turn_speed_post, "Human_Server::GetTurnSpeed")) return 1;
    }
    if (!install_hook(g_fnHumanUpdateConcealment, hook_human_update_concealment_pre, hook_human_update_concealment_post, "Human_Server::UpdateConcealmentFactor")) return 1;
    if (g_fnEqpGetTotalMobilityPct) {
        if (!install_hook(g_fnEqpGetTotalMobilityPct, hook_eqp_get_total_mobility_pre, hook_eqp_get_total_mobility_post, "EquipmentHelpers::GetTotalMobilityPercent")) return 1;
    } else if (g_fnUpdateStatsBar) {
        if (!install_hook(g_fnUpdateStatsBar, hook_update_stats_bar_pre, NULL, "UpdateStatsBar")) return 1;
    }
    if (!install_hook(g_fnEqpWorkOutConcealment, hook_eqp_workout_concealment_pre, hook_eqp_workout_concealment_post, "EquipmentHelpers::WorkOutConcealmentFactor")) return 1;
    if (!install_hook(g_fnUpdateTrooperProfiles, hook_update_trooper_profiles_pre, hook_update_trooper_profiles_post, "GameGUI::UpdateTrooperProfiles")) return 1;
    if (!install_hook(g_fnCustomizeOnPaste, hook_customize_on_paste_pre, hook_customize_on_paste_post, "GameGUI::Customize_OnPasteLoadout")) return 1;
    if (!install_hook(g_fnOpenWaypointMenu, hook_open_waypoint_menu_pre, hook_open_waypoint_menu_post, "GameGUI::OpenWaypointMenu")) return 1;
    if (!install_hook(g_fnDeployUpdateTooltip, hook_deploy_tooltip_pre, hook_human_tooltip_post, "GameGUI::Deploy_UpdateTooltip")) return 1;
    if (!install_hook(g_fnUpdateEntityTooltip, hook_entity_tooltip_pre, hook_human_tooltip_post, "GameGUI::UpdateEntityTooltip")) return 1;
    if (!install_hook(g_fnHumanClientOnNewState, hook_human_client_on_new_state_pre, hook_human_client_on_new_state_post, "Human_Client::OnNewStateReceived")) return 1;
    if (!install_hook(g_fnHumanClientNetRead, hook_human_client_on_new_state_pre, hook_human_client_on_new_state_post, "Human_Client::Net_SerializeStateRead")) return 1;
    if (!install_hook(g_fnHumanServerDeploy, hook_human_server_deploy_pre, hook_human_server_deploy_post, "Human_Server::Deploy")) return 1;
    if (!install_hook(g_fnServerOnDeployFinished, NULL, hook_server_on_deploy_finished_post, "GameServer::OnDeployFinished")) return 1;
    if (g_fnProcessCmdDiscardWeapon && !install_hook(g_fnProcessCmdDiscardWeapon, hook_process_cmd_discard_pre, hook_process_cmd_discard_post, "Human_Server::ProcessCmdDiscardWeapon")) return 1;
    if (g_fnInvUnequip && !install_hook(g_fnInvUnequip, hook_inv_unequip_pre, NULL, "Inventory_Server::Unequip")) return 1;
    if (!install_hook(g_fnNetProcessCommand, hook_net_process_command_pre, hook_net_process_command_post, "GameClient::Net_ProcessCommand")) return 1;
    if (!install_hook(g_fnGuiActionExecute, hook_gui_action_execute_pre, hook_gui_action_execute_post, "GUI::sAction::Execute")) return 1;
    if (!install_hook(g_fnRosterSave, NULL, hook_roster_save_post, "Roster::Save")) return 1;

    if (api->PublishInterface) {
        DK2ML_Status pubSt = api->PublishInterface(
            RAC_LOADOUT_COUNTS_INTERFACE_NAME,
            RAC_LOADOUT_COUNTS_INTERFACE_VERSION,
            &g_racLoadoutCountsApi);
        if (pubSt != DK2ML_OK) {
            api->Log("PublishInterface(%s v%u) failed (status=%d)",
                     RAC_LOADOUT_COUNTS_INTERFACE_NAME,
                     RAC_LOADOUT_COUNTS_INTERFACE_VERSION, (int)pubSt);
        }
    }

    api->Log("%s %s ready (game v%u, enabled=%d, separateMags=%d, defPri=%d, defSec=%d, defShells=%d[step=%d], mob[p=%.2f,s=%.2f,sh=%.2f,gl=%.2f], conceal[p=%.2f,s=%.2f,sh=%.2f,gl=%.2f], hideCur=%d, hideRes=%d)",
             MOD_NAME, MOD_VERSION, api->GetGameVersion(),
             g_optEnabled ? 1 : 0,
             g_optSeparateMags ? 1 : 0,
             g_optDefaultPrimaryMags,
             g_optDefaultSecondaryMags,
             g_optDefaultShells,
             g_optShellShiftStep,
             g_optMobPerPriMag, g_optMobPerSecMag, g_optMobPerShell, g_optMobPerGl,
             g_optConcealPerPriMag, g_optConcealPerSecMag, g_optConcealPerShell, g_optConcealPerGl,
             g_optHideHudCurrentAmmo ? 1 : 0,
             g_optHideHudReserve ? 1 : 0);
    return 0;
}
