#include "hk/sail/detail.h"

#include "al/Library/LiveActor/ActorFlagFunction.h"
#include "al/Library/LiveActor/ActorMovementFunction.h"
#include "al/Library/LiveActor/ActorPoseUtil.h"
#include "al/Library/Memory/HeapUtil.h"
#include "al/Library/Nerve/Nerve.h"
#include "al/Library/Nerve/NerveKeeper.h"
#include "al/Library/Nerve/NerveStateCtrl.h"

#include "custom/game/Scene/StageSceneStateStageMap.h"
#include "game/MapObj/ChangeStageInfo.h"
#include "game/Player/PlayerFunction.h"
#include "game/Player/PlayerHackKeeper.h"
#include "game/System/GameDataFile.h"
#include "game/System/GameDataFunction.h"

#include <cxxabi.h>
#include <typeinfo>

#include "helpers/getHelper.h"
#include "helpers/saveFileHelper.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "menu/Menu.h"
#include "menu/stage_warp.h"
#include "menu/Timer.h"
#if HK_PLATFORM_SWITCH2
# include "src/s2/S2.h"
#endif

using namespace btt;

#if BTT_GAME_FEATURES || BTT_FEATURE_PLAYER
void Menu::drawTeleportCat() {
    if (ImGui::CollapsingHeader("Teleport")) {
        ImGui::Indent();
        {
            ImGui::PushItemWidth(200);
            {
                ImGui::InputInt("Teleport Index", &tpIndex);
                if (tpIndex < 0) tpIndex = hk::util::arraySize(tpStates) - 1;
                if (tpIndex >= hk::util::arraySize(tpStates)) tpIndex = 0;
            }
            ImGui::PopItemWidth();

            if (ImGui::Button("Save")) requestActions(Action_TpSave);
            ImGui::SameLine();
            if (ImGui::Button("Load")) requestActions(Action_TpLoad);
            ImGui::SameLine();

            ImGui::PushID("TpHotkeys");
            ImGui::Checkbox("Hotkeys", &set->getSettings()->mIsEnableTpHotkeys);
            ImGui::PopID();
            ImGui::SameLine();

            ImGui::BeginDisabled();
            {
                ImGui::Checkbox("Saved", &tpStates[tpIndex].saved);
                ImGui::Text("Stage: %s", tpStates[tpIndex].stageName);
            }
            ImGui::EndDisabled();

# if HK_PLATFORM_SWITCH2
            // Switch 2: sdmc:/BTT-Studio/Teleport-States.bin (or the save data without SD access;
            // SettingsStore.cpp)
            if (ImGui::Button("Save To File")) s2::requestTeleportStore();
            ImGui::SameLine();
            if (ImGui::Button("Load From File")) s2::requestTeleportLoad();
# else
            if (ImGui::Button("Save To File")) {
                SaveFileHelper::instance()->saveTeleport(tpStates, hk::util::arraySize(tpStates));
            }

            ImGui::SameLine();
            if (ImGui::Button("Load From File")) {
                SaveFileHelper::instance()->loadTeleport(
                    tpStates, hk::util::arraySize(tpStates), al::getStationedHeap()
                );
            }
# endif
        }
        ImGui::Unindent();
    }
}

# if HK_PLATFORM_SWITCH2
#  define resetCamAfterTeleport() (mCamSnapFrames = 5)
# else
#  define resetCamAfterTeleport() (menuTimer = 0)
# endif

// Game thread (Switch 2: from runHotkeyActions; Switch 1: the menu, which runs on the game thread there)
void Menu::saveTeleport(TpState& state, StageScene* stageScene, PlayerActorHakoniwa* playerHak) {
    if (!stageScene || !playerHak) return;

    state.saved = true;
    state.pos = al::getTrans(playerHak);
    state.quat = al::getQuat(playerHak);
    strcpy(
        state.stageName,
        getEnglishName(GameDataFunction::getCurrentStageName(GameDataHolderAccessor(stageScene)))
    );
}

void Menu::loadTeleport(TpState& state, StageScene* stageScene, PlayerActorHakoniwa* playerHak) {
    if (!stageScene || !playerHak) return;
    al::LiveActor* hack = playerHak->mHackKeeper->mHackActor;

    if (hack) {
        al::offCollide(hack);
        al::setTrans(hack, state.pos);
        al::updatePoseQuat(hack, state.quat);
        al::setVelocityZero(hack);
        al::onCollide(hack);
        resetCamAfterTeleport();
        return;
    }

    if ((set->getSettings()->mIsEnableDisableTpPuppet && helpers::isGetShineState(stageScene)) ||
        helpers::isBindState(stageScene)) {
        al::setTrans(playerHak, state.pos);
        al::updatePoseQuat(playerHak, state.quat);
        resetCamAfterTeleport();
    } else {
        playerHak->startDemoPuppetable();
        al::setTrans(playerHak, state.pos);
        al::updatePoseQuat(playerHak, state.quat);
        playerHak->endDemoPuppetable();
        resetCamAfterTeleport();
    }
}

#endif

void Menu::drawTimerCat() {
    if (ImGui::CollapsingHeader("Segment Timer")) {
        ImGui::Indent();
        ImGui::Checkbox("Enable", &set->getSettings()->mIsEnableSegmentTimer);
        ImGui::SameLine();
        if (ImGui::Button("Start")) {
            btt::Timer::sInstance->start();
        }
        ImGui::SameLine();
        if (ImGui::Button("Stop")) {
            btt::Timer::sInstance->stop();
        }
        ImGui::SameLine();
        if (ImGui::Button("Reset")) {
            btt::Timer::sInstance->reset();
        }
        static int startType = (u8)set->getSettings()->mTimerStartType;
        static int endType = (u8)set->getSettings()->mTimerEndType;

        if (ImGui::Combo("Start Type", &startType, TimerHookTypes, IM_ARRAYSIZE(TimerHookTypes)))
            set->getSettings()->mTimerStartType = (TimerHookType)startType;
        if (ImGui::Combo("End Type", &endType, TimerHookTypes, IM_ARRAYSIZE(TimerHookTypes)))
            set->getSettings()->mTimerEndType = (TimerHookType)endType;
        static int posX = set->getSettings()->mTimerPos.x;
        static int posY = set->getSettings()->mTimerPos.y;
        ImGui::PushItemWidth(200);
        if (ImGui::InputInt("Timer X", &posX, 5)) set->getSettings()->mTimerPos.x = posX;
        if (ImGui::InputInt("Timer Y", &posY, 5)) set->getSettings()->mTimerPos.y = posY;
        ImGui::PopItemWidth();
        ImGui::Unindent();
    }
}

void Menu::drawPageMisc() {
    if (ImGui::CollapsingHeader("Misc##page")) {
        ImGui::Indent();
#if BTT_GAME_FEATURES
        drawTeleportCat();
        if (ImGui::CollapsingHeader("Outfit")) {
            ImGui::Indent();
            ImGui::Combo("Body", &mSelectedBody, bodyNames, IM_ARRAYSIZE(bodyNames));
            ImGui::Combo("Cap", &mSelectedCap, capNames, IM_ARRAYSIZE(capNames));
            if (ImGui::Button("Set Outfit")) {
                if (gameSeq->mGameDataHolderAccessor.mData && stageScene) {
                    GameDataFunction::wearCap(gameSeq->mGameDataHolderAccessor.mData, capNames[mSelectedCap]);
                    GameDataFunction::wearCostume(
                        gameSeq->mGameDataHolderAccessor.mData, bodyNames[mSelectedBody]
                    );
                    stageScene->kill();
                }
            }
            ImGui::Unindent();
        }
#endif
        drawTimerCat();
#if !BTT_GAME_FEATURES && BTT_FEATURE_OPTIONS
# if BTT_FEATURE_PLAYER
        drawTeleportCat();
# endif
        drawMiscS2();
#endif
#if BTT_GAME_FEATURES
        if (ImGui::CollapsingHeader("Pipe Randomizer Override")) {
            static int pipe1 = set->getSettings()->mPipeRando1;
            static int pipe2 = set->getSettings()->mPipeRando2;
            static int pipe3 = set->getSettings()->mPipeRando3;
            ImGui::Checkbox("Enabled", &set->getSettings()->mIsEnablePipeMazeOverride);

            if (ImGui::InputInt("2 Pipes", &pipe1)) {
                if (pipe1 < 0) pipe1 = 1;
                if (pipe1 > 1) pipe1 = 0;
                set->getSettings()->mPipeRando1 = pipe1;
            }
            if (ImGui::InputInt("3 Pipes", &pipe2)) {
                if (pipe2 < 0) pipe2 = 2;
                if (pipe2 > 2) pipe2 = 0;
                set->getSettings()->mPipeRando2 = pipe2;
            }
            if (ImGui::InputInt("5 Pipes", &pipe3)) {
                if (pipe3 < 0) pipe3 = 4;
                if (pipe3 > 4) pipe3 = 0;
                set->getSettings()->mPipeRando3 = pipe3;
            }
        }
        if (GImGui->NavId == ImGui::GetID("Pipe Randomizer Override")) {
            ImGui::SetTooltip("For changes to take effect \nreload the scene");
        }

        ImGui::PushItemWidth(200);
        static int pattern = set->getSettings()->mWigglerPattern;
        static int status = set->getSettings()->mWorldTravelingStatus;
        if (ImGui::Combo("Wiggler Pattern", &pattern, WigglerPatterns, IM_ARRAYSIZE(WigglerPatterns)))
            set->getSettings()->mWigglerPattern = pattern;
        if (ImGui::Combo("Tourist Status", &status, worldTravelingStatus, IM_ARRAYSIZE(worldTravelingStatus)))
            set->getSettings()->mWorldTravelingStatus = status;
        ImGui::PopItemWidth();

        if (ImGui::Button("Kill Mario")) {
            if (playerHak) GameDataFunction::killPlayer(GameDataHolderWriter(playerHak));
        }
        ImGui::SameLine();
        if (ImGui::Button("Damage Mario")) {
            if (playerHak) {
                bool tmpDamage = SettingsMgr::instance()->getSettings()->mIsEnableNoDamage;
                SettingsMgr::instance()->getSettings()->mIsEnableNoDamage = false;
                GameDataFunction::damagePlayer(GameDataHolderWriter(playerHak));
                SettingsMgr::instance()->getSettings()->mIsEnableNoDamage = tmpDamage;
            }
        }
        if (ImGui::Button("Life Up Heart")) {
            if (playerHak) GameDataFunction::getLifeMaxUpItem(playerHak);
        }
        ImGui::SameLine();
        if (ImGui::Button("Heal Mario")) {
            if (playerHak) GameDataFunction::recoveryPlayer(playerHak);
        }
        ImGui::SameLine();
        if (ImGui::Button("Full Heal Mario")) {
            if (playerHak) {
                for (int i = 0; i < 6; i++)
                    GameDataFunction::recoveryPlayer(playerHak);
            }
        }
        if (ImGui::Button("Add 1000 coins")) {
            if (stageScene) GameDataFunction::addCoin(GameDataHolderWriter(stageScene), 1000);
        }
        ImGui::SameLine();
        if (ImGui::Button("Remove 1000 coins")) {
            if (stageScene) {
                int coinNum = GameDataFunction::getCoinNum(GameDataHolderAccessor(stageScene));
                if (coinNum < 1000)
                    GameDataFunction::addCoin(GameDataHolderWriter(stageScene), -coinNum);
                else
                    GameDataFunction::addCoin(GameDataHolderWriter(stageScene), -1000);
            }
        }
        if (ImGui::Button("Remove Cappy")) {
            if (playerHak) GameDataFunction::disableCapByPlacement((al::LiveActor*)playerHak->mHackCap);
        }
        ImGui::SameLine();
        if (ImGui::Button("Kill Scene")) {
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
                        stateName =
                            abi::__cxa_demangle(typeid(*state->state).name(), nullptr, nullptr, &status);
                        stateNameShort = stateName + strlen("StageSceneState");

                        if (stateName) {
                            stateNrvName =
                                abi::__cxa_demangle(typeid(*stateNerve).name(), nullptr, nullptr, &status);

                            if (stateNrvName) {
                                auto prefixLen2 =
                                    stateNrvName[0] == '(' ? strlen("(anonymous namespace)::") : 0;
                                stateNrvNameShort =
                                    stateNrvName + prefixLen2 + strlen(stateName) + strlen("nrv");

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
                        if (mIsReloadPos) {
                            reloadPosTimer = 0;
                            reloadStagePos = al::getTrans(playerHak);
                            reloadStageQuat = al::getQuat(playerHak);
                            ChangeStageInfo info = ChangeStageInfo(
                                gameSeq->mGameDataHolderAccessor, "",
                                GameDataFunction::getCurrentStageName(gameSeq->mGameDataHolderAccessor),
                                false, -1, ChangeStageInfo::SubScenarioType::NO_SUB_SCENARIO
                            );
                            gameSeq->mGameDataHolderAccessor.mData->changeNextStage(&info, 0);
                        } else {
                            stageScene->kill();
                        }
                    }
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Previous Scene")) {
            if (stageScene) GameDataHolderAccessor(stageScene)->returnPrevStage();
        }
        if (ImGui::Button("Warp to Last Checkpoint")) {
            if (stageScene) {
                if (mLastMapTarget) {
                    stageScene->mStateCollectionList->mStateStageMap->mMapThing = mLastMapTarget;
                    ptr addr = hk::sail::lookupSymbolFromDb<>("StageSceneNrvWarpToCheckpoint");
                    stageScene->getNerveKeeper()->setNerve((al::Nerve*)addr);
                }
            }
        }
        ImGui::Checkbox("Noclip", &mIsEnableNoclip);
        ImGui::SameLine();
        ImGui::Checkbox("Reload Scene at Pos", &mIsReloadPos);
        if (GImGui->NavId == ImGui::GetID("Reload Scene at Pos")) {
            ImGui::SetTooltip("Doesn't save!!!\nWill break normal reload\n(To fix: re enter stage)");
        }
#endif
        ImGui::PushItemWidth(200);
        static int txt = set->getSettings()->mMoonRefreshText;
        static int corner = set->getSettings()->mMenuCorner;
        static int key = set->getSettings()->mMenuKey;
#if HK_PLATFORM_SWITCH2
        ImGui::BeginDisabled(); // it rewrites a game string in rodata, which cannot be written at runtime
                                // there
#endif
        if (ImGui::Combo("Moon Refresh Text", &txt, MoonRefreshTexts, IM_ARRAYSIZE(MoonRefreshTexts)))
            set->getSettings()->mMoonRefreshText = txt;
#if HK_PLATFORM_SWITCH2
        ImGui::EndDisabled();
#endif
        if (ImGui::Combo("Menu Corner", &corner, Corners, IM_ARRAYSIZE(Corners)))
            set->getSettings()->mMenuCorner = corner;
        if (ImGui::Combo("Open Menu Key", &key, MenuKeys, IM_ARRAYSIZE(MenuKeys)))
            set->getSettings()->mMenuKey = key;
        ImGui::PopItemWidth();

        ImGui::Unindent();
    }
}

#if !BTT_GAME_FEATURES && BTT_FEATURE_OPTIONS
// Switch 2: the parts of the Misc page that are ported. Settings are read by the game hooks
// (SettingsHooks.cpp); the buttons queue the same game-thread actions as the hotkeys (requestActions). Not
// yet: teleport, outfit, Remove Cappy, Reload Scene at Pos, Warp to Last Checkpoint.
void Menu::drawMiscS2() {
    if (ImGui::CollapsingHeader("Pipe Randomizer Override")) {
        static int pipe1 = set->getSettings()->mPipeRando1;
        static int pipe2 = set->getSettings()->mPipeRando2;
        static int pipe3 = set->getSettings()->mPipeRando3;
        ImGui::Checkbox("Enabled", &set->getSettings()->mIsEnablePipeMazeOverride);

        if (ImGui::InputInt("2 Pipes", &pipe1)) {
            if (pipe1 < 0) pipe1 = 1;
            if (pipe1 > 1) pipe1 = 0;
            set->getSettings()->mPipeRando1 = pipe1;
        }
        if (ImGui::InputInt("3 Pipes", &pipe2)) {
            if (pipe2 < 0) pipe2 = 2;
            if (pipe2 > 2) pipe2 = 0;
            set->getSettings()->mPipeRando2 = pipe2;
        }
        if (ImGui::InputInt("5 Pipes", &pipe3)) {
            if (pipe3 < 0) pipe3 = 4;
            if (pipe3 > 4) pipe3 = 0;
            set->getSettings()->mPipeRando3 = pipe3;
        }
    }
    if (GImGui->NavId == ImGui::GetID("Pipe Randomizer Override")) {
        ImGui::SetTooltip("For changes to take effect \nreload the scene");
    }

    ImGui::PushItemWidth(200);
    static int pattern = set->getSettings()->mWigglerPattern;
    static int status = set->getSettings()->mWorldTravelingStatus;
    pattern = set->getSettings()->mWigglerPattern; // the hotkeys change it too
    if (ImGui::Combo("Wiggler Pattern", &pattern, WigglerPatterns, IM_ARRAYSIZE(WigglerPatterns)))
        set->getSettings()->mWigglerPattern = pattern;
    if (ImGui::Combo("Tourist Status", &status, worldTravelingStatus, IM_ARRAYSIZE(worldTravelingStatus)))
        set->getSettings()->mWorldTravelingStatus = status;
    ImGui::PopItemWidth();

    if (ImGui::Button("Kill Mario")) requestActions(Action_KillMario);
    ImGui::SameLine();
    if (ImGui::Button("Damage Mario")) requestActions(Action_DamageMario);
    if (ImGui::Button("Life Up Heart")) requestActions(Action_LifeUp);
    ImGui::SameLine();
    if (ImGui::Button("Heal Mario")) requestActions(Action_Heal);
    ImGui::SameLine();
    if (ImGui::Button("Full Heal Mario")) requestActions(Action_FullHeal);
    if (ImGui::Button("Add 1000 coins")) requestActions(Action_AddCoins);
    ImGui::SameLine();
    if (ImGui::Button("Remove 1000 coins")) requestActions(Action_DecCoins);
# if BTT_FEATURE_PLAYER
    if (ImGui::Button("Remove Cappy")) requestActions(Action_RemoveCappy);
    ImGui::SameLine();
# endif
    if (ImGui::Button("Kill Scene")) requestActions(Action_KillScene);
    ImGui::SameLine();
    if (ImGui::Button("Previous Scene")) requestActions(Action_PrevScene);
# if BTT_FEATURE_PLAYER
    if (ImGui::Button("Warp to Last Checkpoint")) requestActions(Action_WarpLastCp);
# endif
    ImGui::Checkbox("Noclip", &mIsEnableNoclip);
# if BTT_FEATURE_PLAYER
    ImGui::SameLine();
    ImGui::Checkbox("Reload Scene at Pos", &mIsReloadPos);
    if (GImGui->NavId == ImGui::GetID("Reload Scene at Pos")) {
        ImGui::SetTooltip("Doesn't save!!!\nWill break normal reload\n(To fix: re enter stage)");
    }

    if (ImGui::CollapsingHeader("Outfit")) {
        ImGui::Indent();
        ImGui::Combo("Body", &mSelectedBody, bodyNames, IM_ARRAYSIZE(bodyNames));
        ImGui::Combo("Cap", &mSelectedCap, capNames, IM_ARRAYSIZE(capNames));
        if (ImGui::Button("Set Outfit")) requestActions(Action_SetOutfit);
        ImGui::Unindent();
    }
# endif
}
#endif
