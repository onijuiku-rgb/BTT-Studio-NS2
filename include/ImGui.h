#pragma once

#include "agl/common/aglDrawContext.h"

#include "sead/heap/seadHeap.h"

#include "imgui.h"

namespace btt::imgui {

typedef void (*ProcDrawFunc)();
void addDrawFunc(ProcDrawFunc func);
void setScale();
void setupStyle();
ImFont* getLargeFont(); // for big overlay text (timer, input display labels); the default font if there is
                        // none

#if HK_PLATFORM_SWITCH2
// Switch 2: ImGui is created and drawn by the NVN overlay (src/s2/NvnOverlay.cpp) once the game's renderer is
// up.
void installS2Overlay();
#else
void init(sead::Heap* heap);
void draw(agl::DrawContext* drawContext);
#endif

} // namespace btt::imgui
