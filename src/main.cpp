#if HK_PLATFORM_SWITCH2
// ---------------------------------------------------------------------------------------------------------------------
// Switch 2: Super Mario Odyssey 1.4.1 through kaiHEN.
//
// Every installAtSym below is baked into main/sdk by tools/s2/bake/make_hook_main.py (tools/s2/package.sh runs
// it), so adding a hook needs a re-package, not just a rebuild. 1.4.1's main is stripped: only functions it
// still exports (nnMain, nvnLoadCProcs, ...) and SDK functions can be hooked or called. BTT's game hooks
// (GameSystem::init/drawMain, HakoniwaSequence::update, the settings and timer hooks, custom boot) come back
// as their 1.4.1 addresses are found; until then BTT_GAME_FEATURES is 0 and the menu shows those features as
// not available yet.
// ---------------------------------------------------------------------------------------------------------------------

# include "hk/hook/Trampoline.h"

# include "nn/hid.h"

# include "helpers/InputHelper.h"
# include "ImGui.h"
# include "logger.h"
# include "menu/InputDisplay.h"
# include "menu/Menu.h"
# include "menu/stage_warp.h"
# include "menu/Timer.h"
# include "settings/SettingsHooks.h"
# include "settings/TimerHooks.h"
# include "src/s2/S2.h"
# include "src/settings/SettingsMgr.h"
# if BTT_FEATURE_BOOT
#  include "customBoot/BootHooks.hpp"
# endif

using namespace hk;

static void createBtt() {
    // No sead heap on 1.4.1 yet: the singletons live on the module's malloc heap (see helpers/Singleton.h).
    Logger* logger = Logger::createInstance(nullptr);
    logger->init(nullptr);

    btt::SettingsMgr::createInstance(nullptr);
    btt::Menu::createInstance(nullptr);
    new btt::Timer();
    logger->log(Logger::LogType::LogInfo, "BTT-Studio " VERSION SUBVER " (Switch 2, SMO 1.4.1) created");

    // Main menu, info window (a snapshot taken on the game thread) and popup
    btt::imgui::addDrawFunc([] {
        btt::Menu* menu = btt::Menu::instance();
        if (menu) {
            if (menu->mIsEnabledMenu) menu->draw();
            menu->drawInfoWindowS2();
            menu->drawPopup();
        }
    });
    // Input displays
    btt::imgui::addDrawFunc([] {
        if (btt::Menu::instance() && btt::SettingsMgr::instance()->getSettings()->mIsEnableInputDisplay) {
            btt::drawInputDisplay();
            if (btt::SettingsMgr::instance()->getSettings()->mIsEnableInput2P) btt::drawInputDisplayP2();
        }
    });
    // Timer
    btt::imgui::addDrawFunc([] {
        if (btt::Menu::instance() && btt::SettingsMgr::instance()->getSettings()->mIsEnableSegmentTimer) {
            btt::Timer* timer = btt::Timer::sInstance;
            if (timer) timer->draw();
        }
    });

    InputHelper::setDisableMouse(true);
}

// nnMain runs once, after every module is loaded and before the game's own setup: BTT's objects exist before
// the first frame is presented, and the UDP log thread starts here (it waits for the network in the
// background).
HkTrampoline nnMainHook = [](TrampolineStatic()) -> void {
    btt::s2::startLogThread();
    btt::s2::startSdCard();
    createBtt();
    orig();
};

// HakoniwaSequence::update (1.4.1 0x49fdc0, from syms/ @smo:141; make_hook_main bakes it with S2_SYMS): the
// game thread, once per frame. Stage changes chosen in the menu happen here, like on Switch 1.
HkTrampoline hakoniwaSequenceUpdate = [](TrampolineStatic(), HakoniwaSequence* sequence) -> void {
    runPendingWarp(sequence);
    if (btt::Menu::instance()) btt::Menu::instance()->runPendingHotkeys(sequence);
    btt::s2::settingsStoreTick();
    orig(sequence);
};

// Menu input lock: while the menu is open and input is toggled to it, the game reads empty controller states.
// SMO 1.4.1 reads controllers through the PUBLIC nn::hid::GetNpadState / GetNpadStates (singular and plural),
// not the nn::hid::detail::GetNpadStates that Switch 1 BTT hooks. InputHelper reads with isReadInputs() set,
// so the menu still gets real input through the same functions.
static void disableButtons(nn::hid::NpadBaseState* state) {
    if (!InputHelper::isReadInputs() && InputHelper::isInputToggled() && btt::Menu::instance() &&
        btt::Menu::instance()->mIsEnabledMenu) {
        state->mButtons = nn::hid::NpadButtonSet();
        state->mAnalogStickL = nn::hid::AnalogStickState();
        state->mAnalogStickR = nn::hid::AnalogStickState();
    }
}

# define BTT_NPAD_STATE_HOOK(NAME, STATE)                                                                    \
     HkTrampoline NAME = [](TrampolineStatic(), nn::hid::STATE* state, const unsigned int& port) -> void {   \
      orig(state, port);                                                                                     \
      disableButtons(state);                                                                                 \
     }
# define BTT_NPAD_STATES_HOOK(NAME, STATE)                                                                   \
     HkTrampoline NAME = [](TrampolineStatic(), nn::hid::STATE* states, int count,                           \
                            const unsigned int& port) -> int {                                               \
      int result = orig(states, count, port);                                                                \
      for (int i = 0; i < count; i++)                                                                        \
          disableButtons(&states[i]);                                                                        \
      return result;                                                                                         \
     }

BTT_NPAD_STATE_HOOK(DisableFullKeyState, NpadFullKeyState);
BTT_NPAD_STATE_HOOK(DisableHandheldState, NpadHandheldState);
BTT_NPAD_STATE_HOOK(DisableJoyDualState, NpadJoyDualState);
BTT_NPAD_STATE_HOOK(DisableJoyLeftState, NpadJoyLeftState);
BTT_NPAD_STATE_HOOK(DisableJoyRightState, NpadJoyRightState);
BTT_NPAD_STATES_HOOK(DisableFullKeyStates, NpadFullKeyState);
BTT_NPAD_STATES_HOOK(DisableHandheldStates, NpadHandheldState);
BTT_NPAD_STATES_HOOK(DisableJoyDualStates, NpadJoyDualState);
BTT_NPAD_STATES_HOOK(DisableJoyLeftStates, NpadJoyLeftState);
BTT_NPAD_STATES_HOOK(DisableJoyRightStates, NpadJoyRightState);

// Bisect switches (Makefile: S2_OVERLAY=OFF / S2_GAMEHOOKS=OFF, see CMakeLists.txt). A hook left out here is
// not baked into main/sdk at all (make_hook_main only patches the functions the module registers).
extern "C" void hkMain() {
    nnMainHook.installAtSym<"nnMain">();

# if BTT_S2_OVERLAY
    btt::imgui::installS2Overlay();
# endif

# if BTT_S2_GAMEHOOKS
    hakoniwaSequenceUpdate.installAtSym<"_ZN16HakoniwaSequence6updateEv">();
    btt::SettingsHooks::installSettingsHooks();
    btt::TimerHooks::installTimerHooks();
#  if BTT_FEATURE_BOOT
    customboot::installS2();
#  endif

    DisableFullKeyState.installAtSym<"_ZN2nn3hid12GetNpadStateEPNS0_16NpadFullKeyStateERKj">();
    DisableHandheldState.installAtSym<"_ZN2nn3hid12GetNpadStateEPNS0_17NpadHandheldStateERKj">();
    DisableJoyDualState.installAtSym<"_ZN2nn3hid12GetNpadStateEPNS0_16NpadJoyDualStateERKj">();
    DisableJoyLeftState.installAtSym<"_ZN2nn3hid12GetNpadStateEPNS0_16NpadJoyLeftStateERKj">();
    DisableJoyRightState.installAtSym<"_ZN2nn3hid12GetNpadStateEPNS0_17NpadJoyRightStateERKj">();
    DisableFullKeyStates.installAtSym<"_ZN2nn3hid13GetNpadStatesEPNS0_16NpadFullKeyStateEiRKj">();
    DisableHandheldStates.installAtSym<"_ZN2nn3hid13GetNpadStatesEPNS0_17NpadHandheldStateEiRKj">();
    DisableJoyDualStates.installAtSym<"_ZN2nn3hid13GetNpadStatesEPNS0_16NpadJoyDualStateEiRKj">();
    DisableJoyLeftStates.installAtSym<"_ZN2nn3hid13GetNpadStatesEPNS0_16NpadJoyLeftStateEiRKj">();
    DisableJoyRightStates.installAtSym<"_ZN2nn3hid13GetNpadStatesEPNS0_17NpadJoyRightStateEiRKj">();
# endif
}

#else
// ---------------------------------------------------------------------------------------------------------------------
// Switch 1: SMO 1.0.0-1.3.0 through Atmosphere (upstream BTT-Studio).
// ---------------------------------------------------------------------------------------------------------------------

# include "hk/gfx/ImGuiBackendNvn.h"
# include "hk/hook/Trampoline.h"

# include "nn/fs/fs_mount.h"

# include "al/Library/Memory/HeapUtil.h"
# include "al/Library/System/GameSystemInfo.h"

# include "sead/filedevice/seadFileDeviceMgr.h"
# include "sead/heap/seadExpHeap.h"

# include "game/Sequence/HakoniwaSequence.h"
# include "game/System/Application.h"
# include "game/System/GameSystem.h"

# include "customBoot/BootHooks.hpp"
# include "helpers/InputHelper.h"
# include "helpers/saveFileHelper.h"
# include "ImGui.h"
# include "logger.h"
# include "menu/InputDisplay.h"
# include "menu/Menu.h"
# include "menu/Timer.h"
# include "settings/SettingsHooks.h"
# include "settings/TimerHooks.h"

using namespace hk;

namespace btt {
sead::Heap* initializeHeap() {
    return sead::ExpHeap::create(
        2_MB, "BTTStudioHeap", al::getStationedHeap(), 8, sead::Heap::cHeapDirection_Forward, false
    );
}
} // namespace btt

HkTrampoline gameSystemInit = [](TrampolineStatic(), GameSystem* gameSystem) -> void {
    sead::Heap* heap = btt::initializeHeap();

    Logger* logger = Logger::createInstance(heap);

# ifdef BTTDEBUG
    logger->init(heap);
# endif

    btt::SettingsMgr::createInstance(heap);
    logger->log(Logger::LogType::LogInfo, "SettingsMgr instance created");

    btt::Menu* menu = btt::Menu::createInstance(heap);
    logger->log(Logger::LogType::LogInfo, "Menu instance created");

    btt::Timer* timer = new btt::Timer();
    logger->log(Logger::LogType::LogInfo, "Timer instance created");

    SaveFileHelper* save = SaveFileHelper::createInstance(heap);
    logger->log(Logger::LogType::LogInfo, "SaveFileHelper instance created");

    save->init(heap);
    logger->log(Logger::LogType::LogInfo, "SaveFileHelper initialized");

    save->loadSettings(heap);
    save->loadTeleport(menu->tpStates, hk::util::arraySize(menu->tpStates), heap);
    save->mSaveThread->start();
    logger->log(Logger::LogType::LogInfo, "SaveFileHelper setup done");

    btt::imgui::init(heap);
    logger->log(Logger::LogType::LogInfo, "ImGui initialized");

    btt::imgui::setupStyle();
    // Main menu + Popup and Info Window
    btt::imgui::addDrawFunc([] {
        btt::Menu* menu = btt::Menu::instance();
        if (menu) {
            if (menu->mIsEnabledMenu) menu->draw();
            menu->drawInfoWindow();
            menu->drawPopup();
        }
    });
    // Input Displays
    btt::imgui::addDrawFunc([] {
        if (btt::Menu::instance() && btt::SettingsMgr::instance()->getSettings()->mIsEnableInputDisplay) {
            btt::drawInputDisplay();
            if (btt::SettingsMgr::instance()->getSettings()->mIsEnableInput2P) btt::drawInputDisplayP2();
        }
    });
    // Timer
    btt::imgui::addDrawFunc([] {
        if (btt::Menu::instance() && btt::SettingsMgr::instance()->getSettings()->mIsEnableSegmentTimer) {
            btt::Timer* timer = btt::Timer::sInstance;
            if (timer) {
                timer->draw();
            }
        }
    });
    logger->log(Logger::LogType::LogInfo, "ImGui setup done");

    InputHelper::setDisableMouse(true);

    orig(gameSystem);

    logger->log(Logger::LogType::LogInfo, "GameSystem initialized");
};

HkTrampoline drawMainHook = [](TrampolineStatic(), GameSystem* gameSystem) -> void {
    orig(gameSystem);

    auto drawContext = Application::instance()->mDrawSystemInfo->drawContext;
    btt::imgui::draw(drawContext);
};

HkTrampoline fileDeviceMgrHook = [](TrampolineStatic(), sead::FileDeviceMgr* fileDeviceMgr) -> void {
    orig(fileDeviceMgr);

    fileDeviceMgr->mMountedSd = nn::fs::MountSdCardForDebug("sd") == 0;
};

int timer = 0;
HkTrampoline hakoniwaSequenceUpdate = [](TrampolineStatic(), HakoniwaSequence* hakoniwaSequence) -> void {
    orig(hakoniwaSequence);

    btt::Menu::instance()->handleAlways();
};

void disableButtons(nn::hid::NpadBaseState* state) {
    if (!InputHelper::isReadInputs() && InputHelper::isInputToggled() &&
        btt::Menu::instance()->mIsEnabledMenu) {
        // clear out the data within the state (except for the sampling number and attributes)
        state->mButtons = nn::hid::NpadButtonSet();
        state->mAnalogStickL = nn::hid::AnalogStickState();
        state->mAnalogStickR = nn::hid::AnalogStickState();
    }
}

HkTrampoline DisableFullKeyState = [](TrampolineStatic(), int* unkInt, nn::hid::NpadFullKeyState* state,
                                      int count, const unsigned int& port) -> int {
    int result = orig(unkInt, state, count, port);
    disableButtons(state);
    return result;
};

HkTrampoline DisableHandheldState = [](TrampolineStatic(), int* unkInt, nn::hid::NpadHandheldState* state,
                                       int count, const unsigned int& port) -> int {
    int result = orig(unkInt, state, count, port);
    disableButtons(state);
    return result;
};

HkTrampoline DisableJoyDualState = [](TrampolineStatic(), int* unkInt, nn::hid::NpadJoyDualState* state,
                                      int count, const unsigned int& port) -> int {
    int result = orig(unkInt, state, count, port);
    disableButtons(state);
    return result;
};

HkTrampoline DisableJoyLeftState = [](TrampolineStatic(), int* unkInt, nn::hid::NpadJoyLeftState* state,
                                      int count, const unsigned int& port) -> int {
    int result = orig(unkInt, state, count, port);
    disableButtons(state);
    return result;
};

HkTrampoline DisableJoyRightState = [](TrampolineStatic(), int* unkInt, nn::hid::NpadJoyRightState* state,
                                       int count, const unsigned int& port) -> int {
    int result = orig(unkInt, state, count, port);
    disableButtons(state);
    return result;
};

extern "C" void hkMain() {
    gameSystemInit.installAtSym<"_ZN10GameSystem4initEv">();
    drawMainHook.installAtSym<"_ZN10GameSystem8drawMainEv">();
    fileDeviceMgrHook.installAtSym<"_ZN4sead13FileDeviceMgrC1Ev">();
    hakoniwaSequenceUpdate.installAtSym<"_ZN16HakoniwaSequence6updateEv">();

    btt::SettingsHooks::installSettingsHooks();
    btt::TimerHooks::installTimerHooks();

    customboot::prepareCustomBootHook.installAtSym<"_ZN10BootLayoutC1ERKN2al14LayoutInitInfoE">();

    hk::gfx::ImGuiBackendNvn::instance()->installHooks(false);

    DisableFullKeyState.installAtSym<"_ZN2nn3hid6detail13GetNpadStatesEPiPNS0_16NpadFullKeyStateEiRKj">();
    DisableHandheldState.installAtSym<"_ZN2nn3hid6detail13GetNpadStatesEPiPNS0_17NpadHandheldStateEiRKj">();
    DisableJoyDualState.installAtSym<"_ZN2nn3hid6detail13GetNpadStatesEPiPNS0_16NpadJoyDualStateEiRKj">();
    DisableJoyLeftState.installAtSym<"_ZN2nn3hid6detail13GetNpadStatesEPiPNS0_16NpadJoyLeftStateEiRKj">();
    DisableJoyRightState.installAtSym<"_ZN2nn3hid6detail13GetNpadStatesEPiPNS0_17NpadJoyRightStateEiRKj">();
}

#endif
