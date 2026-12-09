#include "ImGui.h"

#include "hk/diag/diag.h"
#if HK_PLATFORM_SWITCH2
# include "src/s2/S2.h"
#else
# include "hk/gfx/ImGuiBackendNvn.h"
#endif

#include "nn/hid.h"
#include "nn/oe.h"

#include "helpers/InputHelper.h"
#include "imgui.h"
#include "imgui_hid_mappings.h"
#include "menu/Menu.h"

namespace btt::imgui {

ImVector<ProcDrawFunc> drawQueue;

#if !HK_PLATFORM_SWITCH2
void init(sead::Heap* heap) {
    auto* imgui = hk::gfx::ImGuiBackendNvn::instance();

    static sead::Heap* sImHeap = heap;

    imgui->setAllocator(
        { [](size allocSize, size alignment) -> void* { return sImHeap->tryAlloc(allocSize, alignment); },
          [](void* ptr) -> void { sImHeap->free(ptr); } }
    );
    imgui->tryInitialize();

    InputHelper::initKBM();
    InputHelper::setPort(0); // set input helpers default port to zero
}
#endif

void updateTouch(ImGuiIO& io) {
    static s32 touchPosX = 0;
    static s32 touchPosY = 0;
    InputHelper::getTouchCoords(&touchPosX, &touchPosY);
    io.AddMousePosEvent(touchPosX, touchPosY);

    ImGuiMouseButton button = ImGuiMouseButton_Left;

    if (InputHelper::isPressTouch())
        io.AddMouseButtonEvent(button, true);
    else if (InputHelper::isReleaseTouch())
        io.AddMouseButtonEvent(button, false);
}

void updateMouse(ImGuiIO& io) {
    ImVec2 mousePos(0, 0);
    InputHelper::getMouseCoords(&mousePos.x, &mousePos.y);

    mousePos = ImVec2((mousePos.x / 1280.f) * io.DisplaySize.x, (mousePos.y / 720.f) * io.DisplaySize.y);

    io.AddMousePosEvent(mousePos.x, mousePos.y);

    ImVec2 scrollDelta(0, 0);
    InputHelper::getScrollDelta(&scrollDelta.x, &scrollDelta.y);

    if (scrollDelta.x != 0.0f) io.AddMouseWheelEvent(0.0f, scrollDelta.x > 0.0f ? 0.5f : -0.5f);

    for (auto [im_k, nx_k] : mouse_mapping) {
        if (InputHelper::isMousePress((nn::hid::MouseButton)nx_k))
            io.AddMouseButtonEvent((ImGuiMouseButton)im_k, true);
        else if (InputHelper::isMouseRelease((nn::hid::MouseButton)nx_k))
            io.AddMouseButtonEvent((ImGuiMouseButton)im_k, false);
    }
}

void updateGamepad(ImGuiIO& io) {
    for (auto [im_k, nx_k] : npad_mapping) {
        if (InputHelper::isButtonPress((nn::hid::NpadButton)nx_k))
            io.AddKeyEvent((ImGuiKey)im_k, true);
        else if (InputHelper::isButtonRelease((nn::hid::NpadButton)nx_k))
            io.AddKeyEvent((ImGuiKey)im_k, false);
    }
}

void updateInput() {
    ImGuiIO& io = ImGui::GetIO();
    io.MouseDrawCursor = InputHelper::isMouseConnected();

    if (io.MouseDrawCursor) updateMouse(io);

#if HK_PLATFORM_SWITCH2
    if (!btt::s2::isDocked()) updateTouch(io); // no nn::oe IPC per frame on Switch 2 (see s2::isDocked)
#else
    if (nn::oe::GetOperationMode() == nn::oe::OperationMode_Handheld) updateTouch(io);
#endif

    if (InputHelper::isInputToggled() && btt::Menu::instance()->mIsEnabledMenu) updateGamepad(io);
}

ImFont* getLargeFont() {
    ImFontAtlas* fonts = ImGui::GetIO().Fonts;
    return fonts->Fonts.Size > 1 ? fonts->Fonts[1] : fonts->Fonts[0];
}

void addDrawFunc(ProcDrawFunc func) {
    HK_ABORT_UNLESS(!drawQueue.contains(func), "Function has already been added to queue!");

    drawQueue.push_back(func);
}

#if HK_PLATFORM_SWITCH2
// Runs on the game's render thread at every present, once the overlay has an ImGui context (see src/s2/S2.h).
static void onContextCreated() {
    InputHelper::initKBM();
    InputHelper::setPort(0); // updatePadState falls back to the handheld id when player 1 has no controller
    setupStyle();
}

static void onInput() {
    InputHelper::updatePadState();
    // Switch 1 runs this from HakoniwaSequence::update, which has no 1.4.1 address yet: once per frame here
    // instead.
    if (btt::Menu::instance()) btt::Menu::instance()->handleAlways();
    updateInput();
}

static void onDraw() {
    if (btt::Menu::instance() && btt::Menu::instance()->mHideOverlay) return; // e.g. during the boot screen
    for (auto drawFunc : drawQueue) {
        drawFunc();
    }
}

void installS2Overlay() {
    btt::s2::OverlayCallbacks callbacks;
    callbacks.onContextCreated = onContextCreated;
    callbacks.onInput = onInput;
    callbacks.onDraw = onDraw;
    btt::s2::installNvnHooks(callbacks);
}
#else
void draw(agl::DrawContext* drawContext) {
    InputHelper::updatePadState();
    updateInput();

    ImGui::NewFrame();
    if (!btt::Menu::instance() || !btt::Menu::instance()->mHideOverlay) { // e.g. during the boot screen
        for (auto drawFunc : drawQueue) {
            drawFunc();
        }
    }
    ImGui::Render();

    hk::gfx::ImGuiBackendNvn::instance()->draw(
        ImGui::GetDrawData(), drawContext->getCommandBuffer()->ToData()->pNvnCommandBuffer
    );
}
#endif

void setupStyle() {
    ImGuiStyle& style = ImGui::GetStyle();
    ImVec4* colors = style.Colors;

    style.IndentSpacing = 10;

    // Change the color of the title bar
    colors[ImGuiCol_TitleBg] = ImVec4(0.73f, 0.34f, 0.4f, 1.f);
    colors[ImGuiCol_TitleBgActive] = ImVec4(0.73f, 0.34f, 0.4f, 1.f);

    // Change the color of the frame background
    colors[ImGuiCol_FrameBg] = ImVec4(0.73f, 0.34f, 0.4f, 1.f);
    colors[ImGuiCol_FrameBgHovered] = ImVec4(0.83f, 0.44f, 0.5f, 1.f);
    colors[ImGuiCol_FrameBgActive] = ImVec4(0.73f, 0.34f, 0.4f, 1.f);

    // Change the color of the button
    colors[ImGuiCol_Button] = ImVec4(0.73f, 0.34f, 0.4f, 1.f);
    colors[ImGuiCol_ButtonHovered] = ImVec4(0.83f, 0.44f, 0.5f, 1.f);
    colors[ImGuiCol_ButtonActive] = ImVec4(0.73f, 0.34f, 0.4f, 1.f);

    colors[ImGuiCol_Header] = ImVec4(0.73f, 0.34f, 0.4f, 1.f);
    colors[ImGuiCol_HeaderHovered] = ImVec4(0.83f, 0.44f, 0.5f, 1.f);
    colors[ImGuiCol_HeaderActive] = ImVec4(0.73f, 0.34f, 0.4f, 1.f);

    colors[ImGuiCol_NavHighlight] = ImVec4(1, 1, 1, 1);

    ImGuiIO& io = ImGui::GetIO();

    io.MouseDrawCursor = InputHelper::isMouseConnected();
    io.ConfigFlags |= ImGuiConfigFlags_IsTouchScreen;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
}
} // namespace btt::imgui
