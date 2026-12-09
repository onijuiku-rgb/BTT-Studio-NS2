#include <cstdarg>

#include "hk/diag/diag.h"
#include "hk/hook/Trampoline.h"
#include "hk/util/Math.h"

#include "nvn/nvn_Cpp.h"
#include "nvn/nvn_CppFuncPtrBase.h"

#ifdef HK_ADDON_DebugRenderer
#include "hk/gfx/DebugRenderer.h"
#endif

#ifdef HK_ADDON_ImGui
#include "hk/gfx/ImGuiBackendNvn.h"
#endif

namespace hk::gfx {

    struct NvnBootstrapOverride {
        const char* const name;
        void* const func;
        void* origFunc = 0;

        template <typename T>
        T getOrigFunc() {
            HK_ASSERT(origFunc != nullptr);
            return reinterpret_cast<T>(origFunc);
        }
    };

    extern NvnBootstrapOverride sNvnOverrides[];

#ifdef HK_ADDON_DebugRenderer
    static bool sInitializeDebugRendererAutomatically = false;
#endif
#ifdef HK_ADDON_ImGui
    static bool sInitializeImGuiAutomatically = false;
#endif

    static bool sHooksInstalled = false;

    // Switch 2 diagnostics (BTT reads them): which hand-offs of the NVN override chain happened.
    //   1 bootstrap returned our nvnDeviceInitialize, 2 bootstrap returned our nvnDeviceGetProcAddress,
    //   4 our nvnDeviceGetProcAddress was called, 8 it returned our nvnDeviceInitialize,
    //   16 our nvnDeviceInitialize was called, 32 the nvnLoadCProcs hook ran
    unsigned gNvnDiag = 0;
    // Switch 2 diagnostics: BTT points this at its freeze checkpoint (hkMain) so the init-time steps can be bisected.
    void (*gNvnCheckpoint)(int) = nullptr;
    static void nvnCheckpoint(int n) {
        if (gNvnCheckpoint) gNvnCheckpoint(n);
    }

    // override functions

    static NVNboolean nvnDeviceInitialize(nvn::Device* device, const nvn::DeviceBuilder* deviceBuilder) {
        gNvnDiag |= 16;
        nvnCheckpoint(71);
        NVNboolean success = sNvnOverrides[0].getOrigFunc<nvn::DeviceInitializeFunc>()(device, deviceBuilder);
        nvnCheckpoint(72);

        nvn::nvnLoadCPPProcs(device, sNvnOverrides[1].getOrigFunc<nvn::DeviceGetProcAddressFunc>());
        nvnCheckpoint(73);
#ifdef HK_ADDON_DebugRenderer
        DebugRenderer::instance()->setDevice(device);
#endif
#ifdef HK_ADDON_ImGui
        ImGuiBackendNvn::instance()->setDevice(device);
#endif
        nvnCheckpoint(74);

        return success;
    }

    nvn::GenericFuncPtrFunc nvnDeviceGetProcAddress(nvn::Device* device, const char* symbol);

    NVNboolean nvnCommandBufferInitialize(nvn::CommandBuffer* buf, nvn::Device* device) {
        nvnCheckpoint(77);
        NVNboolean success = sNvnOverrides[2].getOrigFunc<nvn::CommandBufferInitializeFunc>()(buf, device);

#ifdef HK_ADDON_DebugRenderer
        if (sInitializeDebugRendererAutomatically)
            DebugRenderer::instance()->tryInitialize();
#endif
#ifdef HK_ADDON_ImGui
        if (sInitializeImGuiAutomatically)
            ImGuiBackendNvn::instance()->tryInitialize();
#endif

        return success;
    }

    static void nvnCommandBufferSetTexturePool(nvn::CommandBuffer* buf, nvn::TexturePool* pool) {
        nvnCheckpoint(78);
        sNvnOverrides[3].getOrigFunc<nvn::CommandBufferSetTexturePoolFunc>()(buf, pool);
#ifdef HK_ADDON_DebugRenderer
        DebugRenderer::instance()->setPrevTexturePool(pool);
#endif
#ifdef HK_ADDON_ImGui
        ImGuiBackendNvn::instance()->setPrevTexturePool(pool);
#endif
    }

    void nvnCommandBufferSetSamplerPool(nvn::CommandBuffer* buf, nvn::SamplerPool* pool) {
        nvnCheckpoint(79);
        sNvnOverrides[4].getOrigFunc<nvn::CommandBufferSetSamplerPoolFunc>()(buf, pool);
#ifdef HK_ADDON_DebugRenderer
        DebugRenderer::instance()->setPrevSamplerPool(pool);
#endif
#ifdef HK_ADDON_ImGui
        ImGuiBackendNvn::instance()->setPrevSamplerPool(pool);
#endif
    }

    void nvnWindowSetCrop(nvn::Window* window, int x, int y, int width, int height) {
        nvnCheckpoint(80);
        sNvnOverrides[5].getOrigFunc<nvn::WindowSetCropFunc>()(window, x, y, width, height);

#ifdef HK_ADDON_ImGui
        ImGuiBackendNvn::instance()->setResolution({ f32(width), f32(height) });
#endif
    }

    //

    NvnBootstrapOverride sNvnOverrides[] {
        { "nvnDeviceInitialize", (void*)nvnDeviceInitialize },
        { "nvnDeviceGetProcAddress", (void*)nvnDeviceGetProcAddress },
        { "nvnCommandBufferInitialize", (void*)nvnCommandBufferInitialize },
        { "nvnCommandBufferSetTexturePool", (void*)nvnCommandBufferSetTexturePool },
        { "nvnCommandBufferSetSamplerPool", (void*)nvnCommandBufferSetSamplerPool },
        { "nvnWindowSetCrop", (void*)nvnWindowSetCrop },
    };

    // Switch 2 diagnostics (BTT reads it): the load-time nvnBootstrapLoader hook has run at least once.
    bool gNvnBootstrapHookRan = false;

    HkTrampoline nvnBootstrap = [](TrampolineStatic(), const char* symbol) -> void* {
        gNvnBootstrapHookRan = true;
        if (__builtin_strcmp(symbol, "nvnDeviceInitialize") == 0) nvnCheckpoint(70);
        void* func = orig(symbol);

        for (int i = 0; i < util::arraySize(sNvnOverrides); i++) {
            auto& override = sNvnOverrides[i];
            // only when the real one exists: a replacement for a missing function would call through null
            if (func && __builtin_strcmp(override.name, symbol) == 0) {
                override.origFunc = func;
                if (i == 0) gNvnDiag |= 1;
                if (i == 1) gNvnDiag |= 2;
                return override.func;
            }
        }
        return func;
    };

    nvn::GenericFuncPtrFunc nvnDeviceGetProcAddress(nvn::Device* device, const char* symbol) {
        gNvnDiag |= 4;
        nvnCheckpoint(75);
        nvn::GenericFuncPtrFunc func = sNvnOverrides[1].getOrigFunc<nvn::DeviceGetProcAddressFunc>()(device, symbol);

        for (int i = 0; i < util::arraySize(sNvnOverrides); i++) {
            auto& override = sNvnOverrides[i];
            // only when the real one exists: a replacement for a missing function would call through null
            if (func && __builtin_strcmp(override.name, symbol) == 0) {
                override.origFunc = (void*)func;
                if (i == 0) gNvnDiag |= 8;
                return (nvn::GenericFuncPtrFunc) override.func;
            }
        }

        return func;
    }

#if HK_PLATFORM_SWITCH2
    // Switch 2: the game's own nvnBootstrapLoader calls (from main) never reach the load-time hook on sdk's
    // nvnBootstrapLoader (the hook only ever saw other callers), so the overrides never got in. Every NVN setup in
    // the game passes its function lookup to nvnLoadCProcs, which the game links in itself (main): hand it ours.
    HkTrampoline nvnLoadCProcsHook = [](TrampolineStatic(), const void* device, void* getProcAddress) -> void {
        gNvnDiag |= 32;
        nvnCheckpoint(76);
        if (getProcAddress && getProcAddress != (void*)&nvnDeviceGetProcAddress) {
            sNvnOverrides[1].origFunc = getProcAddress;
            getProcAddress = (void*)&nvnDeviceGetProcAddress;
        }
        orig(device, getProcAddress);
    };
#endif

    static void tryInstallBootstrapHook() {
        if (!sHooksInstalled) {
            nvnBootstrap.installAtSym<"nvnBootstrapLoader">();
#if HK_PLATFORM_SWITCH2
            nvnLoadCProcsHook.installAtSym<"nvnLoadCProcs">();
#endif
        }
        sHooksInstalled = true;
    }

#ifdef HK_ADDON_DebugRenderer
    void DebugRenderer::installHooks(bool initializeAutomatically) {
        sInitializeDebugRendererAutomatically = initializeAutomatically;
        tryInstallBootstrapHook();
    }
#endif
#ifdef HK_ADDON_ImGui
    void ImGuiBackendNvn::installHooks(bool initializeAutomatically) {
        sInitializeImGuiAutomatically = initializeAutomatically;
        tryInstallBootstrapHook();
    }
#endif

} // namespace hk::gfx
