#pragma once

#include "sead/math/seadQuat.h"

#include "game/Player/PlayerActorHakoniwa.h"
#include "game/Scene/StageScene.h"
#include "game/Sequence/HakoniwaSequence.h"

#include <cstdio>

#include "helpers/Singleton.h"
#include "imgui.h"
#include "src/settings/SettingsMgr.h"

class WorldTravelingNpc;

namespace btt {

class Menu {
    BTT_SINGLETON(Menu)

public:
    // Menu buttons and hotkeys that call into the game. On Switch 2 the menu runs on the render thread, so
    // they are only recorded there (requestActions) and carried out by runPendingHotkeys from
    // HakoniwaSequence::update, on the game thread, with the scene and player looked up there. On Switch 1
    // they run right away, as upstream BTT does.
    enum Action : u32 {
        Action_KillScene = 1 << 0,
        Action_Heal = 1 << 1,
        Action_FullHeal = 1 << 2,
        Action_LifeUp = 1 << 3,
        Action_PrevScene = 1 << 4,
        Action_AddCoins = 1 << 5,
        Action_DecCoins = 1 << 6,
        Action_WarpLastCp = 1 << 7,
        Action_KillMario = 1 << 8,
        Action_DamageMario = 1 << 9,
        Action_TpSave = 1 << 10, // tpStates[tpIndex]
        Action_TpLoad = 1 << 11,
        Action_SetOutfit = 1 << 12, // mSelectedBody / mSelectedCap, then reload the scene
        Action_RemoveCappy = 1 << 13,
    };

    void requestActions(u32 actions);

public:
    Menu() = default;
    void draw();
    void handleAlways();
    void drawInfoWindow();
    void drawPopup();
#if HK_PLATFORM_SWITCH2
    // Game thread, every frame (HakoniwaSequence::update): carries out the actions the menu and hotkeys
    // recorded, the reload-at-position teleport, and refreshes the info window's snapshot.
    void runPendingHotkeys(HakoniwaSequence* sequence);
    void drawInfoWindowS2(); // render thread: the snapshot runPendingHotkeys took

    // What the info window shows, copied on the game thread so the render thread never reads a player that is
    // being destroyed. Edits made in the window go back the same way (mInfoEdits).
    struct InfoSnapshot {
        bool valid = false;  // a HakoniwaSequence with game data
        bool player = false; // the fields below are set
        s32 jumps = 0, capThrows = 0, totalCoins = 0;
        u64 playTimeTotal = 0, playTimeAcrossFile = 0;
        sead::Vector3f trans = { 0, 0, 0 }, velocity = { 0, 0, 0 };
        sead::Quatf quat = { 0, 0, 0, 1 };
        float speedH = 0, speedV = 0, speed = 0;
    };

    enum InfoEdit : u32 { InfoEdit_Trans = 1, InfoEdit_Velocity = 2, InfoEdit_Quat = 4 };
#endif

    void setLatestMapTarget(void* target) { mLastMapTarget = target; }

    bool isPatternReverse();
    int getPatternTarget(int a);

    const char* getMoonRefreshText();
    void hideMenu();
    void showMenu();

public:
    struct TpState {
        bool saved;
        sead::Vector3f pos = { 0, 0, 0 };
        sead::Quatf quat = { 0, 0, 0, 0 };
        char stageName[0x40] = {};
    };

    TpState tpStates[0x8];

    bool mIsEnableNoclip = false;
    bool noGetPlayer = false;
    bool mIsEnabledMenu = true;
    bool mHideOverlay = false; // nothing of BTT is drawn (set while the custom boot screen is up)
    WorldTravelingNpc* mWorldTravelingNpc = nullptr;
    const char* mWorldTravelingStatus = nullptr;

private:
    void drawPageOptions();
    void drawPageInputDisplay();
    void drawPageHotkeys();
    void drawPageInfo();
    void drawPageMisc();
    void drawTeleportCat();
    void drawTimerCat();
    void drawMiscS2(); // Switch 2: the ported part of the Misc page
#if HK_PLATFORM_SWITCH2
    void tickGameThreadS2(HakoniwaSequence* sequence, StageScene* scene, PlayerActorHakoniwa* player);
    // debug page (src/s2/DebugPage.cpp): drawn from a snapshot updateDebugS2 takes on the game thread
    void drawDebugS2();
    void updateDebugS2(HakoniwaSequence* sequence, StageScene* scene, PlayerActorHakoniwa* player);
#endif

    void saveTeleport(TpState& state, StageScene* scene, PlayerActorHakoniwa* player);
    void loadTeleport(TpState& state, StageScene* scene, PlayerActorHakoniwa* player);
    void handleHotkeys();
    void runHotkeyActions(
        u32 actions, HakoniwaSequence* gameSeq, StageScene* stageScene, PlayerActorHakoniwa* playerHak
    );
    void handlePopup();

    void setPopupText(const char* fmt, ...) {
        va_list args;
        va_start(args, fmt);
        vsnprintf(popupText, sizeof(popupText), fmt, args);
        va_end(args);
        mIsPopup = true;
        popupTimer = 0;
    }

    bool isHotkey(SettingsMgr::SettingsHotkey key);

    ImVec2 getCornerPos(int corner);

    void drawComplexHeapTreeItem(sead::Heap* heap);

private:
    ImVec2 mWindowSize = ImVec2(500, 400);
    ImGuiID prevNavId = 0;
    u64 menuTimer = 0;
    u64 popupTimer = 0;

    HakoniwaSequence* gameSeq;
    StageScene* stageScene;
    PlayerActorHakoniwa* playerHak;
    SettingsMgr* set;

    void* mLastMapTarget = nullptr;
    u32 mPendingHotkeys = 0; // Switch 2: HotkeyAction bits waiting for the game thread

    bool mIsPopup = false;
    bool prevMouseDis = true;
    bool wasMenuDisabled = false;
    bool isEnableInfoWindow = false;
    bool isEnablePlayerInfo = false;
    bool mIsReloadPos = false;
    int reloadPosTimer = -1;
    int mSelectedBody = 0;
    int mSelectedCap = 0;
    int tpIndex = 0;
    sead::Vector3f reloadStagePos = { 0, 0, 0 };
    sead::Quatf reloadStageQuat = { 0, 0, 0, 0 };
#if HK_PLATFORM_SWITCH2
    bool mDebugOpen = false; // the debug page is expanded: snapshot it on the game thread
    int mCamSnapFrames = 0;  // game thread: frames left to cancel camera interpolation (after a teleport)
    InfoSnapshot mInfo;
    u32 mInfoEdits = 0; // InfoEdit bits set by the info window, applied on the game thread
    sead::Vector3f mEditTrans = { 0, 0, 0 }, mEditVelocity = { 0, 0, 0 };
    sead::Quatf mEditQuat = { 0, 0, 0, 1 };
#endif

    char popupText[0x40] = "Input Disabled";

    constexpr static const char* Corners[4] { "Top Left", "Top Right", "Bottom Left", "Bottom Right" };
    constexpr static const char* MoonRefreshTexts[] {
        "BTT Studio", "BTT", "Hi BTT", "I am Cool", "Super Mario Odyssey", "Entrance to Shiveria", "<blank>"
    };
    constexpr static const char* WigglerPatterns[23] { "Random",  "Ghost",    "Nose",  "C",    "W",
                                                       "J",       "Medal",    "Plane", "5",    "Hangman",
                                                       "Spanish", "Siblings", "Snake", "8",    "Mushroom",
                                                       "Z",       "Tetris",   "Ear",   "Bomb", "Bird",
                                                       "L",       "O",        "Star" };
    constexpr static const char* worldTravelingStatus[] = { "<Normal>", "First Talk", "Metro",
                                                            "Cascade",  "Luncheon",   "Moon",
                                                            "Mushroom", "Last Talk",  "After Last Talk" };

    constexpr static const char* Keys[] {
        "Disabled", "None", "L", "R", "ZL", "ZR", "L + R", "L + ZL", "L + ZR", "R + ZL", "R + ZR",
    };
    constexpr static const char* MenuKeys[] { "LStick",     "RStick",    "L + DLeft",
                                              "L + DRight", "R + DLeft", "R + DRight" };

    constexpr static const char* bodyNames[] = {
        "Mario",          "Mario64",         "Mario64Metal",      "MarioAloha",
        "MarioArmor",     "MarioBone",       "MarioClown",        "MarioColorClassic",
        "MarioColorGold", "MarioColorLuigi", "MarioColorWaluigi", "MarioColorWario",
        "MarioCook",      "MarioDiddyKong",  "MarioDoctor",       "MarioExplorer",
        "MarioFootball",  "MarioGolf",       "MarioGunman",       "MarioHakama",
        "MarioHappi",     "MarioKing",       "MarioKoopa",        "MarioMaker",
        "MarioMechanic",  "MarioNew3DS",     "MarioPainter",      "MarioPeach",
        "MarioPilot",     "MarioPirate",     "MarioPoncho",       "MarioPrimitiveMan",
        "MarioSailor",    "MarioScientist",  "MarioShopman",      "MarioSnowSuit",
        "MarioSpaceSuit", "MarioSuit",       "MarioSwimwear",     "MarioTailCoat",
        "MarioTuxedo",    "MarioUnderwear"
    };

    constexpr static const char* capNames[] = {
        "Mario",          "Mario64",         "Mario64Metal",      "MarioAloha",
        "MarioArmor",     "MarioBone",       "MarioClown",        "MarioColorClassic",
        "MarioColorGold", "MarioColorLuigi", "MarioColorWaluigi", "MarioColorWario",
        "MarioCook",      "MarioDiddyKong",  "MarioDoctor",       "MarioExplorer",
        "MarioFootball",  "MarioGolf",       "MarioGunman",       "MarioHakama",
        "MarioHappi",     "MarioKing",       "MarioKoopa",        "MarioMaker",
        "MarioMechanic",  "MarioNew3DS",     "MarioPainter",      "MarioPeach",
        "MarioPilot",     "MarioPirate",     "MarioPoncho",       "MarioPrimitiveMan",
        "MarioSailor",    "MarioScientist",  "MarioShopman",      "MarioSnowSuit",
        "MarioSpaceSuit", "MarioSuit",       "MarioSwimwear",     "MarioTailCoat",
        "MarioTuxedo",    "MarioInvisible"
    };

    constexpr static const char* TimerHookTypes[] = {
        "None",
        "Shine Grab (Kinda Broken)",
        "Shine Tick",
        "Game Start (Not Implemented)",
        "Escape Wire (Not Implemented)",
        "Capture Glow (Not Implemented)",
    };
};
} // namespace btt
