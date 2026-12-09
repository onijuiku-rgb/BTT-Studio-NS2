#include "helpers/getHelper.h"

#include "al/Library/Base/StringUtil.h"
#include "al/Library/Nerve/IUseNerve.h"
#include "al/Library/Nerve/Nerve.h"
#include "al/Library/Nerve/NerveKeeper.h"
#include "al/Library/Nerve/NerveStateCtrl.h"
#include "al/Library/Player/PlayerHolder.h"
#include "al/Library/Player/PlayerUtil.h"
#include "al/Library/Scene/SceneUtil.h"

#include "game/MapObj/ChangeStageInfo.h"
#include "game/Player/PlayerActorHakoniwa.h"
#include "game/System/GameDataFunction.h"
#include "game/System/GameSystem.h"

#include <cstring>
#include <cxxabi.h>
#include <typeinfo>

static int status;

namespace helpers {
bool isInScene() {
    al::Sequence* mSequence = GameSystemFunction::getGameSystem()->mSequence;
    if (mSequence && al::isEqualString(mSequence->mName.cstr(), "HakoniwaSequence")) {
        auto curScene = mSequence->mCurrentScene;

        return curScene && curScene->mIsAlive;
    }

    return false;
}

bool isInScene(al::Scene* curScene) {
    return curScene && curScene->mIsAlive;
}

bool isInStageScene() {
    al::Sequence* curSequence = GameSystemFunction::getGameSystem()->mSequence;
    if (curSequence && al::isEqualString(curSequence->mName.cstr(), "HakoniwaSequence")) {
        auto gameSeq = (HakoniwaSequence*)curSequence;
        auto curScene = gameSeq->mCurrentScene;

        return curScene && curScene->mIsAlive && al::isEqualString(curScene->mName.cstr(), "StageScene");
    }

    return false;
}

bool isInStageScene(al::Scene* scene) {
    return scene && scene->mIsAlive && al::isEqualString(scene->mName.cstr(), "StageScene");
}

al::Sequence* tryGetSequence() {
    return GameSystemFunction::getGameSystem()->mSequence;
}

HakoniwaSequence* tryGetHakoniwaSequence() {
    al::Sequence* curSequence = GameSystemFunction::getGameSystem()->mSequence;
    if (curSequence && al::isEqualString(curSequence->mName.cstr(), "HakoniwaSequence")) {
        return (HakoniwaSequence*)curSequence;
    }

    return nullptr;
}

al::Scene* tryGetScene() {
    al::Sequence* curSequence = GameSystemFunction::getGameSystem()->mSequence;

    if (curSequence && al::isEqualString(curSequence->mName.cstr(), "HakoniwaSequence")) {
        auto curScene = curSequence->mCurrentScene;

        if (curScene && curScene->mIsAlive) return curScene;
    }

    return nullptr;
}

al::Scene* tryGetScene(al::Sequence* curSequence) {
    auto curScene = curSequence->mCurrentScene;

    if (curScene && curScene->mIsAlive) return curScene;

    return nullptr;
}

al::Scene* tryGetScene(HakoniwaSequence* curSequence) {
    auto curScene = curSequence->mCurrentScene;

    if (curScene && curScene->mIsAlive) return curScene;

    return nullptr;
}

StageScene* tryGetStageScene() {
    al::Sequence* curSequence = GameSystemFunction::getGameSystem()->mSequence;
    if (curSequence && al::isEqualString(curSequence->mName.cstr(), "HakoniwaSequence")) {
        auto gameSeq = (HakoniwaSequence*)curSequence;
        auto curScene = gameSeq->mCurrentScene;

        if (curScene && curScene->mIsAlive && al::isEqualString(curScene->mName.cstr(), "StageScene"))
            return (StageScene*)gameSeq->mCurrentScene;
    }

    return nullptr;
}

StageScene* tryGetStageScene(HakoniwaSequence* curSequence) {
    auto curScene = curSequence->mCurrentScene;

    if (curScene && curScene->mIsAlive && al::isEqualString(curScene->mName.cstr(), "StageScene"))
        return (StageScene*)curScene;

    return nullptr;
}

GameDataHolder* tryGetGameDataHolder() {
    al::Sequence* curSequence = GameSystemFunction::getGameSystem()->mSequence;
    if (curSequence && al::isEqualString(curSequence->mName.cstr(), "HakoniwaSequence")) {
        HakoniwaSequence* gameSequence = (HakoniwaSequence*)curSequence;
        return gameSequence->mGameDataHolderAccessor.mData;
    }

    return nullptr;
}

GameDataHolder* tryGetGameDataHolder(HakoniwaSequence* curSequence) {
    return curSequence->mGameDataHolderAccessor.mData;
}

#if BTT_GAME_FEATURES // StageScene's layout is not verified for SMO 1.4.1 yet
GameDataHolder* tryGetGameDataHolder(StageScene* scene) {
    return scene->mGameDataHolder;
}
#endif

GameDataHolderAccessor* tryGetGameDataHolderAccess() {
    al::Sequence* curSequence = GameSystemFunction::getGameSystem()->mSequence;
    if (curSequence && al::isEqualString(curSequence->mName.cstr(), "HakoniwaSequence")) {
        HakoniwaSequence* gameSequence = (HakoniwaSequence*)curSequence;
        return &gameSequence->mGameDataHolderAccessor;
    }

    return nullptr;
}

GameDataHolderAccessor* tryGetGameDataHolderAccess(HakoniwaSequence* curSequence) {
    return &curSequence->mGameDataHolderAccessor;
}

// GameDataHolderAccessor* tryGetGameDataHolderAccess(StageScene* scene) {
//     return scene->mGameDataHolder;
// }

// Everything above only needs GameSystemFunction::getGameSystem, al::isEqualString and the
// GameSystem/Sequence/Scene/ HakoniwaSequence fields checked against SMO 1.4.1 (stage warp). Everything below
// still needs 1.4.1 addresses.
// The player getters below need al::getScenePlayerHolder, al::tryGetPlayerActor and rs::getPlayerActor
// (1.4.1: the first two mapped in syms/, rs::getPlayerActor defined in src/s2/GameShims.cpp). Used by the
// hotkeys.
#if BTT_GAME_FEATURES || BTT_FEATURE_HOTKEYS
PlayerActorBase* tryGetPlayerActor() {
    al::Sequence* curSequence = GameSystemFunction::getGameSystem()->mSequence;
    if (curSequence && al::isEqualString(curSequence->mName.cstr(), "HakoniwaSequence")) {
        auto gameSeq = (HakoniwaSequence*)curSequence;
        auto curScene = gameSeq->mCurrentScene;

        if (curScene && curScene->mIsAlive) {
            return tryGetPlayerActor(curScene);
        }
    }

    return nullptr;
}

PlayerActorBase* tryGetPlayerActor(HakoniwaSequence* curSequence) {
    auto curScene = curSequence->mCurrentScene;

    if (curScene && curScene->mIsAlive) {
        return tryGetPlayerActor(curScene);
    }

    return nullptr;
}

PlayerActorBase* tryGetPlayerActor(al::Scene* scene) {
    if (!isInStageScene(scene)) return nullptr;
    if (!scene) return nullptr;

    al::PlayerHolder* pHolder = al::getScenePlayerHolder(scene);
    if (!pHolder) return nullptr;

    PlayerActorBase* playerBase = (PlayerActorBase*)al::tryGetPlayerActor(pHolder, 0);
    return playerBase;
}

PlayerActorHakoniwa* tryGetPlayerActorHakoniwa() {
    al::Sequence* curSequence = GameSystemFunction::getGameSystem()->mSequence;
    if (curSequence && al::isEqualString(curSequence->mName.cstr(), "HakoniwaSequence")) {
        auto gameSeq = (HakoniwaSequence*)curSequence;
        auto curScene = gameSeq->mCurrentScene;

        if (curScene) return tryGetPlayerActorHakoniwa(curScene);
    }

    return nullptr;
}

PlayerActorHakoniwa* tryGetPlayerActorHakoniwa(HakoniwaSequence* curSequence) {
    auto curScene = curSequence->mCurrentScene;

    if (curScene) return tryGetPlayerActorHakoniwa(curScene);

    return nullptr;
}

PlayerActorHakoniwa* tryGetPlayerActorHakoniwa(al::Scene* scene) {
    if (!isInStageScene()) return nullptr;

    PlayerActorBase* playerBase = (PlayerActorBase*)rs::getPlayerActor(scene);

# if HK_PLATFORM_SWITCH2
    // typeid(PlayerActorHakoniwa) would import its typeinfo, which SMO 1.4.1 does not export: compare the
    // RTTI name
    if (playerBase && al::isEqualString(typeid(*playerBase).name(), "19PlayerActorHakoniwa"))
# else
    if (al::isEqualString(typeid(*playerBase).name(), typeid(PlayerActorHakoniwa).name()))
# endif
        return (PlayerActorHakoniwa*)playerBase;

    return nullptr;
}

#endif

#if BTT_GAME_FEATURES
bool tryReloadStage() {
    GameDataHolderAccessor* accessor = tryGetGameDataHolderAccess();
    if (!accessor) return false;
    StageScene* scene = tryGetStageScene();
    if (!scene) return false;

    ChangeStageInfo stageInfo(
        accessor->mData, "start", GameDataFunction::getCurrentStageName(*accessor), false, -1,
        ChangeStageInfo::SubScenarioType::NO_SUB_SCENARIO
    );
    GameDataFunction::tryChangeNextStage(GameDataHolderWriter(scene), &stageInfo);
    return true;
}
#endif

#if BTT_GAME_FEATURES || BTT_FEATURE_PLAYER // teleport (Switch 2: nerve/state names through RTTI only)

char* getStateName(al::IUseNerve* iUseNerve) {
    if (!iUseNerve) return nullptr;
    char* stateName = nullptr;
    if (!iUseNerve->getNerveKeeper() || !iUseNerve->getNerveKeeper()->mStateCtrl) return nullptr;
    al::NerveStateCtrl::State* state = iUseNerve->getNerveKeeper()->mStateCtrl->mCurrentState;
    if (!state) return nullptr;
    stateName = abi::__cxa_demangle(typeid(*state->state).name(), nullptr, nullptr, &status);
    return stateName;
}

char* getNerveName(al::IUseNerve* iUseNerve) {
    if (!iUseNerve) return nullptr;
    char* nrvName = nullptr;
    if (!iUseNerve->getNerveKeeper()) return nullptr;
    const al::Nerve* nerve = iUseNerve->getNerveKeeper()->mCurrentNerve;
    if (!nerve) return nullptr;
    nrvName = abi::__cxa_demangle(typeid(*nerve).name(), nullptr, nullptr, &status);
    // strip the prefix in place: callers free() the result, so it must stay the start of the allocation
    // (upstream returned nrvName + the prefix length, and freeing that is undefined behaviour)
    const char* prefix = "(anonymous namespace)::";
    if (nrvName && strncmp(nrvName, prefix, strlen(prefix)) == 0)
        memmove(nrvName, nrvName + strlen(prefix), strlen(nrvName) - strlen(prefix) + 1);
    return nrvName;
}

bool isGetShineState(StageScene* stageScene) {
    if (!stageScene) return false;
    PlayerActorHakoniwa* p = tryGetPlayerActorHakoniwa(stageScene);
    if (!p) return false;

    char* stateNameScene = getStateName(stageScene);
    char* nrvNameP = getNerveName(p);

    bool cmp = false;
    if (stateNameScene && nrvNameP) {
        cmp = strcmp(stateNameScene + strlen("StageSceneState"), "GetShine") == 0 &&
              strcmp(nrvNameP + strlen("PlayerActorHakoniwaNrv"), "Demo") == 0;
    }
    free(nrvNameP);
    free(stateNameScene);

    return cmp;
}

bool isBindState(StageScene* stageScene) {
    if (!stageScene) return false;
    PlayerActorHakoniwa* p = tryGetPlayerActorHakoniwa(stageScene);
    if (!p) return false;

    bool cmp = false;
    char* stateNameP = getStateName(p);
    char* nrvNameP = getNerveName(p);

    if (stateNameP && nrvNameP) {
        cmp = strcmp(stateNameP + strlen("PlayerState"), "Bind") == 0 &&
              strcmp(nrvNameP + strlen("PlayerActorHakoniwaNrv"), "Bind") == 0;
    }
    free(nrvNameP);
    free(stateNameP);

    return cmp;
}
#endif
} // namespace helpers
