#pragma once

// Switch 2 (SMO 1.4.1 via kaiHEN) runtime for BTT-Studio.
//
// Nothing can patch the game's code at runtime on Switch 2, and 1.4.1's main is stripped, so BTT runs
// differently there than on Switch 1:
//   - hooks are baked into main/sdk at build time (tools/s2/bake/make_hook_main.py reads the HKS2SYM: tags);
//   - ImGui is drawn from nvnQueuePresentTexture with the NVN device captured from nvnLoadCProcs (there is no
//     GameSystem::drawMain symbol to hook), using LibHakkun's NVN2 ImGui shader;
//   - logs go out over UDP (the game's SD access is refused, 2002-6400); tools/s2/udp_logserver.py receives
//   them.

#include "hk/hook/Switch2.h"
#include "hk/types.h"

namespace btt::s2 {

// --- Call-site hooks
// ---------------------------------------------------------------------------------------------------

// Switch 1 BTT patches single instructions inside game functions with `bl <BTT function>`
// (hk::hook::writeBranchLinkAtSym). On Switch 2 the same is baked at build time: callSiteHook<"Name">(fn)
// registers fn in the hook table under the hash of "Name" and leaves an "HKS2BL:Name" tag; make_hook_main.py
// replaces the instruction at Name's sym-db address (@smo:141) with `bl <stub>`, and the stub asks the
// dispatcher for fn. With no BTT loaded the stub does what the instruction did (a call: calls its original
// target).
template <hk::util::TemplateString Name>
struct CallSiteTag {
    constexpr static ::size cPrefix = 7;

    struct Str {
        char c[cPrefix + sizeof(Name.value)];
    };

    constexpr static Str make() {
        Str s {};
        const char prefix[] = "HKS2BL:";
        for (::size i = 0; i < cPrefix; i++)
            s.c[i] = prefix[i];
        for (::size i = 0; i < sizeof(Name.value); i++)
            s.c[cPrefix + i] = Name.value[i];
        return s;
    }

    constexpr static Str value = make();
};

template <hk::util::TemplateString Name, typename Fn>
hk::Result callSiteHook(Fn* fn) {
    return hk::hook::s2::registerHook(
        hk::hook::s2::hashName(Name.value), reinterpret_cast<::ptr>(fn), nullptr, CallSiteTag<Name>::value.c
    );
}

// --- SD card through kaiHEN (src/s2/KaihenSd.cpp)
// -------------------------------------------------------------------------------------------------------

enum class SdState { Pending, Ready, Failed };
void startSdCard();     // once, from the nnMain hook: opens the SD card on a thread of its own
SdState sdState();      // Pending until that thread is done
const char* sdStatus(); // "ready (...)" or the step that failed, with its result
// Whole-file access, paths from the SD root ("/BTT-Studio/Settings.bin"). Game thread only, once Ready.
bool sdReadFile(const char* path, void* out, u64 size); // false: missing, another size, or an error
bool sdWriteFile(const char* path, const void* data, u64 size);

// --- Joy-Con 2 mouse mode (src/s2/JoyConMouse.cpp)
// -------------------------------------------------------------------------------------------------------

void initJoyConMouse(); // once (InputHelper::initKBM)
} // namespace btt::s2

namespace nn::hid {
struct MouseState;
}

namespace btt::s2 {
bool readJoyConMouse(nn::hid::MouseState* out); // false: no Joy-Con mouse in use

// --- UDP log
// -------------------------------------------------------------------------------------------------------

// PC that receives the log (tools/s2/udp_logserver.py). Change to your PC's LAN address.
constexpr const char* cLogServerIp = "192.168.1.166";
constexpr u16 cLogServerPort = 8171;

void startLogThread(); // once, from the nnMain hook: brings the network up in the background, then sends
void logLine(const char* line); // queued until the socket is open, then sent; safe from any thread
void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// --- Settings in the game's save data (src/s2/SettingsStore.cpp)
// ---------------------------------------------------

// Settings (and teleport slots) on the SD card, sdmc:/BTT-Studio/Settings.bin / Teleport-States.bin as on
// Switch 1, or in the game's save data when the SD card cannot be reached (src/s2/SettingsStore.cpp).
void settingsStoreTick();       // game thread, once per frame: loads once storage is up, writes after changes
const char* settingsLocation(); // where they are kept, for the menu
// Teleport slots (Menu::tpStates): loaded with the settings, written or re-read when the menu's
// "Save To File" / "Load From File" ask (carried out by settingsStoreTick).
void requestTeleportStore();
void requestTeleportLoad();

// --- ImGui on NVN
// --------------------------------------------------------------------------------------------------

// ImGui runs on the game's render thread, once per presented frame. Its logical display size is the one BTT
// was laid out for on Switch 1 (1600x900 docked, 1280x720 handheld); the renderer scales that to the real
// framebuffer (SMO 1.4.1 renders 3840x2160 docked) and rasterizes the font at that density so text stays
// sharp.
struct OverlayCallbacks {
    void (*onContextCreated)() = nullptr; // ImGui context + renderer exist: style, draw functions
    void (*onInput)() = nullptr;          // before ImGui::NewFrame(): feed input events
    void (*onDraw)() = nullptr;           // between ImGui::NewFrame() and ImGui::Render()
};

void installNvnHooks(const OverlayCallbacks& callbacks);
bool isOverlayReady();
float getFramebufferScale(); // framebuffer pixels per logical ImGui unit
int getPresentCount();       // frames presented so far (the log thread's stall detector reads it)
// Where the render thread is in BTT's present hook: 0 outside it; 1 entered, 2 before drawing, 3 input, 4
// ImGui NewFrame, 5 menu/draw functions, 6 ImGui Render, 7 waiting for a frame fence, 8 recording, 9
// submitting, 10 the game's present (the driver), back to 0 after it.
int getOverlayStage();
// Docked (the game renders above 1080p) - from the framebuffer, never nn::oe::GetOperationMode: BTT must not
// make applet-manager IPC calls from the render thread (console freeze, see NvnOverlay.cpp).
bool isDocked();

} // namespace btt::s2
