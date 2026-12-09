#pragma once
#include "hk/hook/Trampoline.h"

#include "nn/oe.h"

#include "al/Library/Base/StringUtil.h"
#include "al/Library/Layout/LayoutInitInfo.h"

#include "game/Layout/BootLayout.h"
#include "game/Sequence/HakoniwaSequence.h"

#include <new>
#include <typeinfo>

#include "customBoot/CustomBootLoad.hpp"
#include "logger.h"
#if HK_PLATFORM_SWITCH2
# include "src/s2/S2.h"
#endif

namespace customboot {
#if HK_PLATFORM_SWITCH2
// Both modes used 13 s; asking nn::oe in a static initializer (at module load, before the game) is not safe
// there.
constexpr float autoCloseAfter = 13.f;

// Switch 2 (SMO 1.4.1): a call-site hook on HakoniwaSequence::init's `bl BootLayout::BootLayout` (0x49f614,
// sym BootLayoutCtorCall), so only the in-game boot layout gets BTT's (not the title menu's or first boot's),
// with no RTTI check. HakoniwaSequence::init keeps `this` in x19 for its whole body; the thunk hands it over
// as an argument (an inline-asm read inside a C++ function could see x19 already reused by the compiler).
extern "C" void bttBootLayoutCtor(
    BootLayout* boot, const al::LayoutInitInfo& initInfo, HakoniwaSequence* seq
) {
    new CustomBootLoad(seq->mResourceLoader, initInfo, autoCloseAfter);
    Logger::instance()->log(Logger::LogType::LogInfo, "CustomBoot created");
    new (boot) BootLayout(initInfo); // the call the hook replaced
}

extern "C" void bttBootLayoutCtorThunk(BootLayout* boot, const al::LayoutInitInfo& initInfo);
asm(R"(
    .text
    .global bttBootLayoutCtorThunk
    .type bttBootLayoutCtorThunk, %function
bttBootLayoutCtorThunk:
    mov x2, x19
    b bttBootLayoutCtor
)");

inline void installS2() {
    btt::s2::callSiteHook<"BootLayoutCtorCall">(bttBootLayoutCtorThunk);
}
#else
static float autoCloseAfter = nn::oe::GetOperationMode() == nn::oe::OperationMode_Docked ? 13.f : 13.f;

static HkTrampoline prepareCustomBootHook = [](TrampolineStatic(), BootLayout* boot,
                                               al::LayoutInitInfo& initInfo) -> void {
    al::NerveExecutor* e;
    __asm("MOV %[result], X19" : [result] "=r"(e)); // Hacky but it works

# if HK_PLATFORM_SWITCH2 // SMO 1.4.1 does not export HakoniwaSequence's typeinfo: compare the RTTI name
    if (e && al::isEqualString(typeid(*e).name(), "16HakoniwaSequence")) {
# else
    if (al::isEqualString(typeid(*e).name(), typeid(HakoniwaSequence).name())) {
# endif
        new CustomBootLoad(((HakoniwaSequence*)e)->mResourceLoader, initInfo, autoCloseAfter);
        Logger::instance()->log(Logger::LogType::LogInfo, "CustomBoot created");
    }

    orig(boot, initInfo);
};
#endif

} // namespace customboot
