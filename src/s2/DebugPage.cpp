// BTT's debug page (BTTDEBUG builds) on Switch 2. The menu draws on the render thread, so everything it shows
// is copied here on the game thread (Menu::updateDebugS2, from tickGameThreadS2) while the page is open:
// stage, scenario, entrance, player pose, the sequence/scene/player nerve and state names, and the sead heap
// tree.

#if defined(BTTDEBUG) && BTT_FEATURE_PLAYER

# include "hk/types.h"

# include "al/Library/LiveActor/ActorPoseUtil.h"
# include "al/Library/Nerve/NerveKeeper.h"
# include "al/Library/Nerve/NerveStateCtrl.h"

# include "sead/heap/seadHeap.h"
# include "sead/heap/seadHeapMgr.h"

# include "game/System/GameDataFile.h"
# include "game/System/GameDataFunction.h"
# include "game/System/GameDataHolder.h"

# include <cstdio>
# include <cstring>
# include <cxxabi.h>
# include <typeinfo>

# include "imgui.h"
# include "imgui_internal.h"
# include "menu/Menu.h"

namespace btt {

namespace {

constexpr int cMaxHeaps = 128;
constexpr int cMaxDepth = 8;

struct NrvInfo {
    char name[96] = "";
    char nerve[96] = "";
    char state[96] = "";
    ptr nerveAddr = 0;
};

struct HeapInfo {
    char name[48];
    u64 used, size;
    u8 depth;
    bool hasChildren;
};

struct DebugSnapshot {
    bool sequence = false, player = false;
    char stage[64] = "";
    char entrance[64] = "";
    int scenario = -1;
    sead::Vector3f pos = { 0, 0, 0 };
    sead::Quatf quat = { 0, 0, 0, 1 };
    NrvInfo seq, scene, actor;
    HeapInfo heaps[cMaxHeaps];
    int heapCount = 0;
};

DebugSnapshot sSnap[2]; // game thread fills one, render thread reads the other
int sReady = 0;         // index of the complete one

// SMO 1.4.1's main starts at (GameDataFunction::getScenarioNo's address - its offset): nerve offsets below
// are main-relative, like on Switch 1
constexpr ptr cGetScenarioNoOffset = 0x4bebc0;

void copyDemangled(char* out, size_t size, const char* mangled, size_t skip = 0) {
    int status = 0;
    char* name = abi::__cxa_demangle(mangled, nullptr, nullptr, &status);
    const char* text = name ? name : mangled;
    if (name && strncmp(text, "(anonymous namespace)::", 23) == 0 && skip) text += 23;
    snprintf(out, size, "%s", text);
    if (name) free(name);
}

template <typename T>
void fillNrv(NrvInfo& info, T* object) {
    if (!object) return;
    copyDemangled(info.name, sizeof(info.name), typeid(*object).name());
    al::NerveKeeper* keeper = object->getNerveKeeper();
    if (!keeper) return;
    const al::Nerve* nerve = keeper->getCurrentNerve();
    if (nerve) {
        info.nerveAddr = ptr(nerve);
        copyDemangled(info.nerve, sizeof(info.nerve), typeid(*nerve).name(), 1);
    }
    if (keeper->mStateCtrl && keeper->mStateCtrl->mCurrentState)
        copyDemangled(
            info.state, sizeof(info.state), typeid(*keeper->mStateCtrl->mCurrentState->state).name()
        );
}

void addHeap(DebugSnapshot& s, sead::Heap* heap, int depth) {
    if (!heap || s.heapCount >= cMaxHeaps) return;
    HeapInfo& h = s.heaps[s.heapCount++];
    snprintf(h.name, sizeof(h.name), "%s", heap->getName().cstr());
    h.size = heap->getSize();
    h.used = h.size - heap->getFreeSize();
    h.depth = depth;
    h.hasChildren = !heap->mChildren.isEmpty();
    if (depth + 1 >= cMaxDepth) return;
    for (sead::Heap& child : heap->mChildren)
        addHeap(s, &child, depth + 1);
}

} // namespace

void Menu::updateDebugS2(HakoniwaSequence* sequence, StageScene* scene, PlayerActorHakoniwa* player) {
    if (!mDebugOpen) return;
    DebugSnapshot& s = sSnap[sReady ^ 1];
    s = DebugSnapshot();
    if (sequence) {
        s.sequence = true;
        GameDataHolder* holder = sequence->mGameDataHolderAccessor.mData;
        if (holder) {
            snprintf(
                s.stage, sizeof(s.stage), "%s",
                GameDataFunction::getCurrentStageName(sequence->mGameDataHolderAccessor)
            );
            // GameDataHolder::mPlayingFile (+0x20) and GameDataFile::mPlayerStartId (+0x30) are unchanged
            // in 1.4.1
            if (holder->mPlayingFile)
                snprintf(s.entrance, sizeof(s.entrance), "%s", holder->mPlayingFile->mPlayerStartId.cstr());
        }
        fillNrv(s.seq, sequence);
    }
    fillNrv(s.scene, scene);
    if (player) {
        s.player = true;
        s.scenario = GameDataFunction::getScenarioNo(player);
        s.pos = al::getTrans(player);
        s.quat = al::getQuat(player);
        fillNrv(s.actor, player);
    }
    addHeap(s, sead::HeapMgr::getRootHeap(0), 0);
    __atomic_store_n(&sReady, sReady ^ 1, __ATOMIC_RELEASE);
}

static void drawNrv(const char* label, const NrvInfo& info, ptr base) {
    if (!info.name[0]) return;
    ImGui::Text("%s: %s", label, info.name);
    ImGui::Text("%sNrv: %s", label, info.nerve);
    ImGui::Text("%sState: %s", label, info.state);
    ImGui::Text("%sNrvAddr: %lx", label, info.nerveAddr);
    ImGui::Text("%sNrvOffset: %lx", label, info.nerveAddr ? info.nerveAddr - base : 0);
    ImGui::Separator();
}

void Menu::drawDebugS2() {
    ImGui::Separator();
    mDebugOpen = ImGui::CollapsingHeader("Debug");
    if (!mDebugOpen) return;
    const DebugSnapshot& s = sSnap[__atomic_load_n(&sReady, __ATOMIC_ACQUIRE)];
    const ptr base = ptr(static_cast<s32 (*)(const al::LiveActor*)>(&GameDataFunction::getScenarioNo)) -
                     cGetScenarioNoOffset;

    ImGui::Indent();
    ImGui::Text("Menu Timer: %lu", menuTimer);
    ImGui::Text("NavId: %u", GImGui->NavId);
    ImGui::Text("Main: %lx", base);
    ImGui::Text("Stage: %s", s.stage);
    ImGui::Text("Scenario: %d", s.scenario);
    ImGui::Text("Entrance: %s", s.entrance);

    if (ImGui::CollapsingHeader("Player Sutff")) {
        ImGui::Text("Pos: %.2f, %.2f, %.2f", s.pos.x, s.pos.y, s.pos.z);
        ImGui::Text("Quat: %.2f, %.2f, %.2f, %.2f", s.quat.x, s.quat.y, s.quat.z, s.quat.w);
        ImGui::Text("ReloadPosTimer: %d", reloadPosTimer);
        ImGui::Text("ReloadPos: %.2f, %.2f, %.2f", reloadStagePos.x, reloadStagePos.y, reloadStagePos.z);
        ImGui::Text(
            "ReloadQuat: %.2f, %.2f, %.2f, %.2f", reloadStageQuat.x, reloadStageQuat.y, reloadStageQuat.z,
            reloadStageQuat.w
        );
    }

    // heap tree, from the flattened snapshot: a collapsed node hides the deeper entries that follow it
    ImGui::SetWindowFontScale(1.1f);
    int hideBelow = 1 << 30;
    for (int i = 0; i < s.heapCount; i++) {
        const HeapInfo& h = s.heaps[i];
        if (h.depth > hideBelow) continue;
        hideBelow = 1 << 30;
        ImGui::PushID(i);
        ImGui::Indent(h.depth * 12.f);
        bool open = ImGui::TreeNodeEx(
            h.name, ImGuiTreeNodeFlags_NoTreePushOnOpen |
                        (h.hasChildren ? ImGuiTreeNodeFlags_None : ImGuiTreeNodeFlags_Bullet)
        );
        char buf[32];
        snprintf(buf, sizeof(buf), "%.3f/%.3f MB", h.used / 1000000.f, h.size / 1000000.f);
        ImGui::SameLine();
        ImGui::ProgressBar(h.size ? float(h.used) / float(h.size) : 0.f, ImVec2(-1, 0), buf);
        ImGui::Unindent(h.depth * 12.f);
        ImGui::PopID();
        if (!open) hideBelow = h.depth;
    }
    ImGui::SetWindowFontScale(1.0f);

    ImGui::Separator();
    if (ImGui::CollapsingHeader("Demagnle Stuff")) {
        drawNrv("Sequence", s.seq, base);
        drawNrv("StageScene", s.scene, base);
        drawNrv("Player", s.actor, base);
    }
    ImGui::Unindent();
}

} // namespace btt

#endif
