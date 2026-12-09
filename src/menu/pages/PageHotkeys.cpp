#include "hk/sail/detail.h"

#include "al/Library/LiveActor/ActorPoseUtil.h"
#include "al/Library/Nerve/Nerve.h"
#include "al/Library/Nerve/NerveKeeper.h"
#include "al/Library/Nerve/NerveStateCtrl.h"
#include "al/Library/Nerve/NerveUtil.h"

#include "game/MapObj/ChangeStageInfo.h"
#include "game/Player/PlayerFunction.h"
#include "game/Scene/StageSceneStateStageMap.h"
#include "game/System/GameDataFunction.h"

#include <cxxabi.h>
#include <typeinfo>

#include "helpers/getHelper.h"
#include "helpers/InputHelper.h"
#include "imgui.h"
#include "menu/Menu.h"
#include "src/settings/SettingsMgr.h"

using namespace btt;
using Hotkey = SettingsMgr::SettingsHotkey;

void Menu::drawPageHotkeys() {
    if (ImGui::CollapsingHeader("Hotkeys")) {
        static int killKey = (u8)set->getSettings()->mKillSceneKey;
        static int healKey = (u8)set->getSettings()->mHealMarioKey;
        static int fullHealKey = (u8)set->getSettings()->mFullHealMarioKey;
        static int lifeupKey = (u8)set->getSettings()->mLifeUpKey;
        static int prevSceneKey = (u8)set->getSettings()->mPrevSceneKey;
        static int inctpKey = (u8)set->getSettings()->mIncTpIndexKey;
        static int dectpKey = (u8)set->getSettings()->mDecTpIndexKey;
        static int addCoinsKey = (u8)set->getSettings()->mAddCoinsKey;
        static int decCoinsKey = (u8)set->getSettings()->mDecCoinsKey;
        static int incPatternKey = (u8)set->getSettings()->mIncPatternKey;
        static int decPatternKey = (u8)set->getSettings()->mDecPatternKey;
        static int warpCpKey = (u8)set->getSettings()->mWarpLastCpKey;
        static int timerStartKey = (u8)set->getSettings()->mTimerStartKey;
        static int timerEndKey = (u8)set->getSettings()->mTimerEndKey;
        static int timerResetKey = (u8)set->getSettings()->mTimerResetKey;

        ImGui::Indent();
        ImGui::Text("Usage: Hold Hotkey + Press DPad-Up");
        ImGui::PushItemWidth(200);
        if (ImGui::Combo("Kill Scene##Key", &killKey, Keys, IM_ARRAYSIZE(Keys)))
            set->getSettings()->mKillSceneKey = (Hotkey)killKey;
        if (ImGui::Combo("Heal Mario##Key", &healKey, Keys, IM_ARRAYSIZE(Keys)))
            set->getSettings()->mHealMarioKey = (Hotkey)healKey;
        if (ImGui::Combo("Full Heal Mario##Key", &fullHealKey, Keys, IM_ARRAYSIZE(Keys)))
            set->getSettings()->mFullHealMarioKey = (Hotkey)fullHealKey;

        if (ImGui::Combo("Life Up Heart##Key", &lifeupKey, Keys, IM_ARRAYSIZE(Keys)))
            set->getSettings()->mLifeUpKey = (Hotkey)lifeupKey;
        if (ImGui::Combo("Prev Scene##Key", &prevSceneKey, Keys, IM_ARRAYSIZE(Keys)))
            set->getSettings()->mPrevSceneKey = (Hotkey)prevSceneKey;
        if (ImGui::Combo("Increment Tp Index##Key", &inctpKey, Keys, IM_ARRAYSIZE(Keys)))
            set->getSettings()->mIncTpIndexKey = (Hotkey)inctpKey;
        if (ImGui::Combo("Decrement Tp Index##Key", &dectpKey, Keys, IM_ARRAYSIZE(Keys)))
            set->getSettings()->mDecTpIndexKey = (Hotkey)dectpKey;
        if (ImGui::Combo("Add 1000 Coins##Key", &addCoinsKey, Keys, IM_ARRAYSIZE(Keys)))
            set->getSettings()->mAddCoinsKey = (Hotkey)addCoinsKey;
        if (ImGui::Combo("Remove 1000 Coins##Key", &decCoinsKey, Keys, IM_ARRAYSIZE(Keys)))
            set->getSettings()->mDecCoinsKey = (Hotkey)decCoinsKey;
        if (ImGui::Combo("Next Wiggler Pattern##Key", &incPatternKey, Keys, IM_ARRAYSIZE(Keys)))
            set->getSettings()->mIncPatternKey = (Hotkey)incPatternKey;
        if (ImGui::Combo("Prev Wiggler Pattern##Key", &decPatternKey, Keys, IM_ARRAYSIZE(Keys)))
            set->getSettings()->mDecPatternKey = (Hotkey)decPatternKey;
        if (ImGui::Combo("Warp to last Checkpoint##Key", &warpCpKey, Keys, IM_ARRAYSIZE(Keys)))
            set->getSettings()->mWarpLastCpKey = (Hotkey)warpCpKey;
        if (ImGui::Combo("Start Timer##Key", &timerStartKey, Keys, IM_ARRAYSIZE(Keys)))
            set->getSettings()->mTimerStartKey = (Hotkey)timerStartKey;
        if (ImGui::Combo("End Timer##Key", &timerEndKey, Keys, IM_ARRAYSIZE(Keys)))
            set->getSettings()->mTimerEndKey = (Hotkey)timerEndKey;
        if (ImGui::Combo("Reset Timer##Key", &timerResetKey, Keys, IM_ARRAYSIZE(Keys)))
            set->getSettings()->mTimerResetKey = (Hotkey)timerResetKey;

        ImGui::PopItemWidth();
        ImGui::Unindent();
    }
}

bool Menu::isHotkey(Hotkey key) {
    bool isAllowInput = !InputHelper::isInputToggled() || !mIsEnabledMenu;
    bool Up = InputHelper::isPressPadUp();
    bool L = InputHelper::isHoldL();
    bool R = InputHelper::isHoldR();
    bool ZL = InputHelper::isHoldZL();
    bool ZR = InputHelper::isHoldZR();
    switch (key) {
    case Hotkey::None: return Up && !L && !R && !ZL && !ZR && isAllowInput;
    case Hotkey::L: return Up && L && !R && !ZL && !ZR && isAllowInput;
    case Hotkey::R: return Up && R && !L && !ZL && !ZR && isAllowInput;
    case Hotkey::ZL: return Up && ZL && !L && !R && !ZR && isAllowInput;
    case Hotkey::ZR: return Up && ZR && !L && !R && !ZL && isAllowInput;
    case Hotkey::LR: return Up && L && R && !ZL && !ZR && isAllowInput;
    case Hotkey::LZL: return Up && L && ZL && !R && !ZR && isAllowInput;
    case Hotkey::LZR: return Up && L && ZR && !R && !ZL && isAllowInput;
    case Hotkey::RZL: return Up && R && ZL && !L && !ZR && isAllowInput;
    case Hotkey::RZR: return Up && R && ZR && !L && !ZL && isAllowInput;
    default: return false;
    }
}

void Menu::handleHotkeys() {
    u32 actions = 0;
#if BTT_GAME_FEATURES || BTT_FEATURE_PLAYER
    bool isAllowTP =
        set->getSettings()->mIsEnableTpHotkeys && (!InputHelper::isInputToggled() || !mIsEnabledMenu);

    if (InputHelper::isPressPadLeft() && isAllowTP) {
        actions |= Action_TpSave;
    } else if (InputHelper::isPressPadRight() && isAllowTP) {
        actions |= Action_TpLoad;
    }
#endif

    if (isHotkey(set->getSettings()->mKillSceneKey)) actions |= Action_KillScene;
    if (isHotkey(set->getSettings()->mHealMarioKey)) actions |= Action_Heal;
    if (isHotkey(set->getSettings()->mFullHealMarioKey)) actions |= Action_FullHeal;
    if (isHotkey(set->getSettings()->mLifeUpKey)) actions |= Action_LifeUp;
    if (isHotkey(set->getSettings()->mPrevSceneKey)) actions |= Action_PrevScene;
    if (isHotkey(set->getSettings()->mAddCoinsKey)) actions |= Action_AddCoins;
    if (isHotkey(set->getSettings()->mDecCoinsKey)) actions |= Action_DecCoins;
#if BTT_GAME_FEATURES || BTT_FEATURE_PLAYER
    if (isHotkey(set->getSettings()->mWarpLastCpKey)) actions |= Action_WarpLastCp;
#endif

    if (isHotkey(set->getSettings()->mIncTpIndexKey)) {
        tpIndex++;
        if (tpIndex >= hk::util::arraySize(tpStates)) tpIndex = 0;
        setPopupText("Tp Index: %d", tpIndex);
    }
    if (isHotkey(set->getSettings()->mDecTpIndexKey)) {
        tpIndex--;
        if (tpIndex < 0) tpIndex = hk::util::arraySize(tpStates) - 1;
        setPopupText("Tp Index: %d", tpIndex);
    }
    if (isHotkey(set->getSettings()->mIncPatternKey)) {
        set->getSettings()->mWigglerPattern++;
        if (set->getSettings()->mWigglerPattern >= hk::util::arraySize(WigglerPatterns))
            set->getSettings()->mWigglerPattern = 0;
        setPopupText("Wiggler Pattern: %s", WigglerPatterns[set->getSettings()->mWigglerPattern]);
    }
    if (isHotkey(set->getSettings()->mDecPatternKey)) {
        set->getSettings()->mWigglerPattern--;
        if (set->getSettings()->mWigglerPattern < 0)
            set->getSettings()->mWigglerPattern = hk::util::arraySize(WigglerPatterns) - 1;
        setPopupText("Wiggler Pattern: %s", WigglerPatterns[set->getSettings()->mWigglerPattern]);
    }
    if (isHotkey(set->getSettings()->mTimerStartKey)) {
        if (Timer::sInstance) {
            Timer::sInstance->start();
            setPopupText("Timer started");
        }
    }
    if (isHotkey(set->getSettings()->mTimerEndKey)) {
        if (Timer::sInstance) {
            Timer::sInstance->stop();
            setPopupText("Timer stopped");
        }
    }
    if (isHotkey(set->getSettings()->mTimerResetKey)) {
        if (Timer::sInstance) {
            Timer::sInstance->reset();
            setPopupText("Timer reset");
        }
    }

    if (actions) requestActions(actions);
}

void Menu::requestActions(u32 actions) {
#if HK_PLATFORM_SWITCH2
    __atomic_fetch_or(&mPendingHotkeys, actions, __ATOMIC_RELEASE);
#else
    runHotkeyActions(actions, gameSeq, stageScene, playerHak);
#endif
}

#if HK_PLATFORM_SWITCH2
void Menu::runPendingHotkeys(HakoniwaSequence* sequence) {
    u32 actions = __atomic_exchange_n(&mPendingHotkeys, 0, __ATOMIC_ACQ_REL);
    if (!sequence) return;
    bool needPlayer = actions || reloadPosTimer != -1 || mCamSnapFrames > 0 || isEnableInfoWindow ||
                      mDebugOpen || __atomic_load_n(&mInfoEdits, __ATOMIC_ACQUIRE);
    StageScene* scene = needPlayer ? helpers::tryGetStageScene(sequence) : nullptr;
    PlayerActorHakoniwa* player = scene ? helpers::tryGetPlayerActorHakoniwa(sequence) : nullptr;
    if (actions) runHotkeyActions(actions, sequence, scene, player);
    tickGameThreadS2(sequence, scene, player);
}
#endif

void Menu::runHotkeyActions(
    u32 actions, HakoniwaSequence* gameSeq, StageScene* stageScene, PlayerActorHakoniwa* playerHak
) {
    if (actions & Action_KillScene) {
        if (stageScene && playerHak) {
            al::NerveKeeper* sceneNerveKeeper = stageScene->getNerveKeeper();
            char* stateName = nullptr;
            char* stateNrvName = nullptr;
            char* stateNrvNameShort = nullptr;
            char* stateNameShort = nullptr;
            bool cmpNrv = false;
            bool cmpState = false;

            if (sceneNerveKeeper->mStateCtrl) {
                al::NerveStateCtrl::State* state = sceneNerveKeeper->mStateCtrl->mCurrentState;

                if (state) {
                    const al::Nerve* stateNerve = state->state->getNerveKeeper()->getCurrentNerve();
                    int status;
                    stateName = abi::__cxa_demangle(typeid(*state->state).name(), nullptr, nullptr, &status);
                    stateNameShort = stateName + strlen("StageSceneState");

                    if (stateName) {
                        stateNrvName =
                            abi::__cxa_demangle(typeid(*stateNerve).name(), nullptr, nullptr, &status);

                        if (stateNrvName) {
                            auto prefixLen2 = stateNrvName[0] == '(' ? strlen("(anonymous namespace)::") : 0;
                            stateNrvNameShort = stateNrvName + prefixLen2 + strlen(stateName) + strlen("nrv");

                            cmpNrv = strcmp(stateNrvNameShort, "SkipDemo") == 0 ||
                                     strcmp(stateNrvNameShort, "Skip") == 0;
                            cmpState = strcmp(stateNameShort, "PauseMenu") == 0 ||
                                       strcmp(stateNameShort, "SnapShot") == 0;
                        }
                    }
                }
                if (stateNrvName) free(stateNrvName);
                if (stateName) free(stateName);
                if (!(cmpNrv || cmpState || PlayerFunction::isPlayerDeadStatus(playerHak))) {
#if BTT_GAME_FEATURES || BTT_FEATURE_PLAYER
                    if (mIsReloadPos) {
                        reloadPosTimer = 0;
                        if (playerHak) {
                            reloadStagePos = al::getTrans(playerHak);
                            reloadStageQuat = al::getQuat(playerHak);
                        }
                        ChangeStageInfo info = ChangeStageInfo(
                            gameSeq->mGameDataHolderAccessor, "",
                            GameDataFunction::getCurrentStageName(gameSeq->mGameDataHolderAccessor), false,
                            -1, ChangeStageInfo::SubScenarioType::NO_SUB_SCENARIO
                        );
                        gameSeq->mGameDataHolderAccessor.mData->changeNextStage(&info, 0);
                    } else
#endif
                    {
                        stageScene->kill();
                    }
                }
            }
        }
    }
    if (actions & Action_Heal) {
        if (playerHak) GameDataFunction::recoveryPlayer(playerHak);
    }
    if (actions & Action_FullHeal) {
        if (playerHak)
            for (int i = 0; i < 6; i++)
                GameDataFunction::recoveryPlayer(playerHak);
    }
    if (actions & Action_PrevScene) {
        if (stageScene) GameDataHolderAccessor(stageScene)->returnPrevStage();
    }
    if (actions & Action_AddCoins) {
        if (stageScene) GameDataFunction::addCoin(GameDataHolderWriter(stageScene), 1000);
    }
    if (actions & Action_DecCoins) {
        if (stageScene) {
            int coinNum = GameDataFunction::getCoinNum(GameDataHolderAccessor(stageScene));
            if (coinNum < 1000) // remove what is there (upstream's hotkey subtracted 1000 - coinNum instead)
                GameDataFunction::addCoin(GameDataHolderWriter(stageScene), -coinNum);
            else
                GameDataFunction::addCoin(GameDataHolderWriter(stageScene), -1000);
        }
    }
    if (actions & Action_LifeUp) {
        if (playerHak) GameDataFunction::getLifeMaxUpItem(playerHak);
    }
    if (actions & Action_KillMario) {
        if (playerHak) GameDataFunction::killPlayer(GameDataHolderWriter(playerHak));
    }
    if (actions & Action_DamageMario) {
        if (playerHak) {
            bool tmpDamage = SettingsMgr::instance()->getSettings()->mIsEnableNoDamage;
            SettingsMgr::instance()->getSettings()->mIsEnableNoDamage = false;
            GameDataFunction::damagePlayer(GameDataHolderWriter(playerHak));
            SettingsMgr::instance()->getSettings()->mIsEnableNoDamage = tmpDamage;
        }
    }
#if BTT_GAME_FEATURES || BTT_FEATURE_PLAYER
    if (actions & Action_WarpLastCp) {
        if (stageScene) {
            if (mLastMapTarget) {
# if HK_PLATFORM_SWITCH2
                // SMO 1.4.1 moved StageScene::mStateCollectionList from 0x170 to 0x178
                // (StageScene::exeWarpToCheckpoint); the list's map state (+0x38) and its map target (+0x28)
                // are unchanged
                auto* list = *(StageSceneStateCollectionList**)((u8*)stageScene + 0x178);
                if (list && list->mStateStageMap) {
                    list->mStateStageMap->mMapThing = mLastMapTarget;
                    ptr addr = hk::sail::lookupSymbolFromDb<>("StageSceneNrvWarpToCheckpoint", false);
                    if (addr) al::setNerve(stageScene, (const al::Nerve*)addr);
                }
# else
                stageScene->mStateCollectionList->mStateStageMap->mMapThing = mLastMapTarget;
                ptr addr = hk::sail::lookupSymbolFromDb<>("StageSceneNrvWarpToCheckpoint");
                stageScene->getNerveKeeper()->setNerve((al::Nerve*)addr);
# endif
            }
        }
    }
    if (actions & Action_TpSave) saveTeleport(tpStates[tpIndex], stageScene, playerHak);
    if (actions & Action_TpLoad) loadTeleport(tpStates[tpIndex], stageScene, playerHak);
    if (actions & Action_SetOutfit) {
        if (gameSeq && gameSeq->mGameDataHolderAccessor.mData && stageScene) {
            GameDataFunction::wearCap(gameSeq->mGameDataHolderAccessor.mData, capNames[mSelectedCap]);
            GameDataFunction::wearCostume(gameSeq->mGameDataHolderAccessor.mData, bodyNames[mSelectedBody]);
            stageScene->kill();
        }
    }
    if (actions & Action_RemoveCappy) {
        if (playerHak) GameDataFunction::disableCapByPlacement((al::LiveActor*)playerHak->mHackCap);
    }
#endif
}
