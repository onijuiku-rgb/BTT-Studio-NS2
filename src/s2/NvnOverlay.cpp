// Dear ImGui on NVN for SMO 1.4.1 (Switch 2), drawn with LibHakkun's NVN2 ImGui shader.
//
// Device/queue/command buffer capture and the present-time draw follow S2-Tests/imgui141, which is HW-proven:
//   - nvnLoadCProcs (baked hook in main) hands us the device and the game's getProcAddress; we swap in our
//   own lookup
//     so the game's later lookups of queue/cmdbuf/window/present functions go through the wrappers below.
//     (nvnBootstrapLoader is not reliably reached from main on Switch 2: hooking it crashed at boot.)
//   - The swapchain textures are read in nvnWindowInitialize (nvnWindowBuilderSetTextures is resolved by the
//   game
//     before our lookup is in place, so it never reaches us).
//   - Every nvnQueuePresentTexture records ImGui into the game's command buffer with the presented swapchain
//   image
//     bound as the render target, submits it to the presenting queue, then presents.
//   - Texture/sampler pools leave the descriptors NVN reserves on Switch 2 alone (registering at index 0
//   crashed).
//   - The NVN2 shader has no constant buffers: positions are normalized to [0, 1] on the CPU.

#include "hk/hook/Trampoline.h"

#include <nn/oe.h>
#include <nn/os.h>

#include <cstdlib>
#include <cstring>
#include <nvn/nvn_Cpp.h>
#include <nvn/nvn_CppMethods.h>

#include "imgui.h"
#include "src/s2/ImGuiNvn2Shader.h"
#include "src/s2/NvnCppFuncPtrImpl.h" // defines nvn::pfncpp_* and nvn::nvnLoadCPPProcs (only in this file)
#include "src/s2/S2.h"

namespace btt::s2 {

namespace {

constexpr size cPageSize = 0x1000;

constexpr size alignUp(size v, size a) {
    return (v + a - 1) & ~(a - 1);
}

// --- captured game objects
// -----------------------------------------------------------------------------------------

nvn::Device* sDevice = nullptr;
nvn::Queue* sQueue = nullptr;

nvn::DeviceGetProcAddressFunc sRealGetProc = nullptr;
nvn::QueueInitializeFunc sOrigQueueInit = nullptr;
nvn::WindowInitializeFunc sOrigWindowInit = nullptr;
nvn::WindowSetCropFunc sOrigSetCrop = nullptr;
nvn::QueuePresentTextureFunc sOrigPresent = nullptr;
nvn::CommandBufferSetRenderTargetsFunc sOrigSetRenderTargets = nullptr;

constexpr int cMaxWindowTextures = 8;
const nvn::Texture* sWindowTextures[cMaxWindowTextures] = {};
int sWindowTextureCount = 0;
const nvn::Texture* sLastColorTarget = nullptr; // fallback when the swapchain was not captured

// The area ImGui is drawn into: the window's crop once the game has set one, else the whole render target.
float sCropW = 1920.f, sCropH = 1080.f;
bool sCropSeen = false;
float sFbW = 1920.f, sFbH = 1080.f;

void updateFramebufferSize(const nvn::Texture* target) {
    if (sCropSeen) {
        sFbW = sCropW;
        sFbH = sCropH;
    } else if (target && target->GetWidth() > 0 && target->GetHeight() > 0) {
        sFbW = float(target->GetWidth());
        sFbH = float(target->GetHeight());
    }
}

OverlayCallbacks sCallbacks;
bool sReady = false;
bool sInitFailed = false;
int sPresentCount = 0;
bool sCppProcsLoaded = false;
// Where the render thread is inside BTT's present hook (see setStage); the log thread reports it when
// presenting stops, to find a hang. 0 = not inside the hook.
int sStage = 0;

void setStage(int stage) {
    __atomic_store_n(&sStage, stage, __ATOMIC_RELAXED);
}

s64 sLastTick = 0;
float sFramebufferScale = 1.f;

// --- GPU memory
// ----------------------------------------------------------------------------------------------------

// A memory pool over page-aligned heap memory plus a buffer over all of it (CPU-mapped, GPU-addressable).
struct GpuBuffer {
    nvn::MemoryPool pool;
    nvn::Buffer buffer;
    void* memory = nullptr;
    size bytes = 0;
    bool ready = false;

    bool init(size wanted, nvn::MemoryPoolFlags flags) {
        bytes = alignUp(wanted, cPageSize);
        memory = aligned_alloc(cPageSize, bytes); // NVN pool storage must be page-aligned
        if (!memory) return false;
        memset(memory, 0, bytes);

        nvn::MemoryPoolBuilder poolBuilder;
        poolBuilder.SetDefaults().SetDevice(sDevice).SetFlags(flags).SetStorage(memory, bytes);
        if (!pool.Initialize(&poolBuilder)) return false;

        nvn::BufferBuilder bufferBuilder;
        bufferBuilder.SetDefaults().SetDevice(sDevice).SetStorage(&pool, 0, bytes);
        if (!buffer.Initialize(&bufferBuilder)) return false;
        ready = true;
        return true;
    }

    void finalize() {
        if (ready) {
            buffer.Finalize();
            pool.Finalize();
        }
        free(memory);
        memory = nullptr;
        ready = false;
    }

    u8* cpu() const { return static_cast<u8*>(pool.Map()); }

    nvn::BufferAddress gpu() const { return buffer.GetAddress(); }
};

// --- renderer
// ------------------------------------------------------------------------------------------------------

struct Renderer {
    GpuBuffer shaderMemory;
    nvn::Program program;
    nvn::ShaderData shaderData[2]; // vertex, fragment
    nvn::VertexAttribState attribs[3];
    nvn::VertexStreamState stream;

    nvn::MemoryPool descriptorPool;
    void* descriptorMemory = nullptr;
    nvn::TexturePool texturePool;
    nvn::SamplerPool samplerPool;

    int reservedTextures = 0, reservedSamplers = 0;
    nvn::Sampler fontSampler;

    // Font atlas storage. Two slots, each with its own descriptor index, so an atlas could be re-uploaded
    // into the free slot while a frame in flight still uses the other. Currently the atlas is uploaded once
    // (see addFonts).
    struct FontSlot {
        nvn::MemoryPool pool;
        void* memory = nullptr;
        nvn::Texture texture;
        bool live = false;

        void finalize() {
            if (live) {
                texture.Finalize();
                pool.Finalize();
            }
            free(memory);
            memory = nullptr;
            live = false;
        }
    };

    FontSlot fontSlots[2];
    int fontSlot = 1; // the first upload goes to slot 0

    // ImGui records into its OWN command buffer. (imgui141 borrowed the game's: our commands then used up the
    // game's per-frame command memory and made the game's renderer wait on the GPU to get more, which
    // lagged.) Per frame set: command memory, control memory, vertex/index buffers and a fence. A set is
    // reused three frames later, after its fence (normally long signaled) confirms the GPU is done with it.
    static constexpr int cFrameSets = 3;
    static constexpr size cCommandMemorySize =
        0x80000; // 512 KiB per frame: a full BTT menu needs a few dozen
    static constexpr size cControlMemorySize = 0x10000;
    nvn::CommandBuffer commandBuffer;
    nvn::MemoryPool commandPool;
    void* commandMemory = nullptr;
    void* controlMemory[cFrameSets] = {};
    nvn::Sync fences[cFrameSets];
    bool fenced[cFrameSets] = {};
    GpuBuffer vertices[cFrameSets];
    GpuBuffer indices[cFrameSets];
    int frame = 0;

    static void onOutOfMemory(nvn::CommandBuffer*, nvn::CommandBufferMemoryEvent::Enum event, size_t, void*) {
        // Should never happen with the sizes above; if it does, the frame's ImGui output is incomplete.
        static bool sLogged = false;
        if (!sLogged) {
            sLogged = true;
            logf("[s2] ImGui command buffer out of %s memory", event == 0 ? "command" : "control");
        }
    }

    bool initCommandBuffer() {
        commandMemory = aligned_alloc(cPageSize, cCommandMemorySize * cFrameSets);
        if (!commandMemory) return false;
        nvn::MemoryPoolBuilder builder;
        builder.SetDefaults()
            .SetDevice(sDevice)
            .SetFlags(nvn::MemoryPoolFlags::CPU_UNCACHED | nvn::MemoryPoolFlags::GPU_CACHED)
            .SetStorage(commandMemory, cCommandMemorySize * cFrameSets);
        if (!commandPool.Initialize(&builder)) return false;
        for (int i = 0; i < cFrameSets; i++) {
            controlMemory[i] = aligned_alloc(0x100, cControlMemorySize);
            if (!controlMemory[i]) return false;
            if (!fences[i].Initialize(sDevice)) return false;
        }
        if (!commandBuffer.Initialize(sDevice)) return false; // the driver's, not our wrapper (pfncpp_ procs)
        commandBuffer.SetMemoryCallback(&onOutOfMemory);
        return true;
    }

    bool initShader() {
        const auto flags = nvn::MemoryPoolFlags::CPU_UNCACHED | nvn::MemoryPoolFlags::GPU_CACHED |
                           nvn::MemoryPoolFlags::SHADER_CODE;
        if (!shaderMemory.init(cImGuiNvn2ShaderSize, flags)) return false;
        u8* mem = shaderMemory.cpu();
        memcpy(mem, cImGuiNvn2Shader, cImGuiNvn2ShaderSize);

        // header: { fragment control, vertex control, fragment code, vertex code } offsets
        const u32* header = reinterpret_cast<const u32*>(mem);
        const nvn::BufferAddress gpu = shaderMemory.gpu();
        shaderData[0].data = gpu + header[3];
        shaderData[0].control = mem + header[1];
        shaderData[1].data = gpu + header[2];
        shaderData[1].control = mem + header[0];

        if (!program.Initialize(sDevice)) return false;
        if (!program.SetShaders(2, shaderData)) return false;

        // ImDrawVert: pos RG32F, uv RG32F, col RGBA8, one stream
        attribs[0].SetDefaults().SetFormat(nvn::Format::RG32F, offsetof(ImDrawVert, pos)).SetStreamIndex(0);
        attribs[1].SetDefaults().SetFormat(nvn::Format::RG32F, offsetof(ImDrawVert, uv)).SetStreamIndex(0);
        attribs[2].SetDefaults().SetFormat(nvn::Format::RGBA8, offsetof(ImDrawVert, col)).SetStreamIndex(0);
        stream.SetDefaults().SetStride(sizeof(ImDrawVert));
        return true;
    }

    bool initPools() {
        int samplerDescSize = 0, textureDescSize = 0;
        sDevice->GetInteger(nvn::DeviceInfo::SAMPLER_DESCRIPTOR_SIZE, &samplerDescSize);
        sDevice->GetInteger(nvn::DeviceInfo::TEXTURE_DESCRIPTOR_SIZE, &textureDescSize);
        sDevice->GetInteger(nvn::DeviceInfo::RESERVED_SAMPLER_DESCRIPTORS, &reservedSamplers);
        sDevice->GetInteger(nvn::DeviceInfo::RESERVED_TEXTURE_DESCRIPTORS, &reservedTextures);
        logf(
            "[s2] descriptors: sampler %d B (%d reserved), texture %d B (%d reserved)", samplerDescSize,
            reservedSamplers, textureDescSize, reservedTextures
        );

        const int numSamplers = reservedSamplers + 16;
        const int numTextures = reservedTextures + 16;
        const size samplerBytes = alignUp(size(samplerDescSize) * numSamplers, size(textureDescSize));
        const size poolSize = alignUp(samplerBytes + size(textureDescSize) * numTextures, cPageSize);
        descriptorMemory = aligned_alloc(cPageSize, poolSize);
        if (!descriptorMemory) return false;
        memset(descriptorMemory, 0, poolSize);
        {
            nvn::MemoryPoolBuilder builder;
            builder.SetDefaults()
                .SetDevice(sDevice)
                .SetFlags(nvn::MemoryPoolFlags::CPU_UNCACHED | nvn::MemoryPoolFlags::GPU_CACHED)
                .SetStorage(descriptorMemory, poolSize);
            if (!descriptorPool.Initialize(&builder)) return false;
        }
        if (!samplerPool.Initialize(&descriptorPool, 0, numSamplers)) return false;
        if (!texturePool.Initialize(&descriptorPool, samplerBytes, numTextures)) return false;

        nvn::SamplerBuilder samplerBuilder;
        samplerBuilder.SetDefaults()
            .SetDevice(sDevice)
            .SetMinMagFilter(nvn::MinFilter::LINEAR, nvn::MagFilter::LINEAR)
            .SetWrapMode(nvn::WrapMode::CLAMP, nvn::WrapMode::CLAMP, nvn::WrapMode::CLAMP);
        if (!fontSampler.Initialize(&samplerBuilder)) return false;
        // first index above the range NVN reserves for itself
        samplerPool.RegisterSampler(reservedSamplers, &fontSampler);
        return true;
    }

    // Uploads ImGui's font atlas into the free slot and points ImGui at it. The atlas is 1 byte per texel
    // (R8) read as (1, 1, 1, R), like LibHakkun's own ImGui backend: a quarter of RGBA's memory, which
    // matters at 4K docked (the 2.4x atlas did not fit in the game's heap as RGBA).
    bool uploadFontAtlas() {
        const int slotIndex = fontSlot ^ 1;
        FontSlot& slot = fontSlots[slotIndex];
        slot.finalize();

        u8* pixels = nullptr;
        int width = 0, height = 0;
        ImGui::GetIO().Fonts->GetTexDataAsAlpha8(&pixels, &width, &height);
        const size texBytes = alignUp(size(width) * height, cPageSize);
        slot.memory = aligned_alloc(cPageSize, texBytes);
        if (!slot.memory) {
            logf("[s2] font atlas %dx%d: could not allocate %zu bytes", width, height, size_t(texBytes));
            return false;
        }
        {
            nvn::MemoryPoolBuilder builder;
            builder.SetDefaults()
                .SetDevice(sDevice)
                .SetFlags(nvn::MemoryPoolFlags::CPU_UNCACHED | nvn::MemoryPoolFlags::GPU_CACHED)
                .SetStorage(slot.memory, texBytes);
            if (!slot.pool.Initialize(&builder)) {
                logf("[s2] font atlas %dx%d: memory pool init failed", width, height);
                free(slot.memory);
                slot.memory = nullptr;
                return false;
            }
        }

        nvn::TextureBuilder texBuilder;
        texBuilder.SetDefaults()
            .SetDevice(sDevice)
            .SetTarget(nvn::TextureTarget::TARGET_2D)
            .SetFormat(nvn::Format::R8)
            .SetSwizzle(
                nvn::TextureSwizzle::ONE, nvn::TextureSwizzle::ONE, nvn::TextureSwizzle::ONE,
                nvn::TextureSwizzle::R
            )
            .SetSize2D(width, height)
            .SetStorage(&slot.pool, 0);
        if (!slot.texture.Initialize(&texBuilder)) {
            logf("[s2] font atlas %dx%d: texture init failed", width, height);
            slot.pool.Finalize();
            free(slot.memory);
            slot.memory = nullptr;
            return false;
        }
        slot.live = true;

        nvn::CopyRegion region = {
            .xoffset = 0, .yoffset = 0, .zoffset = 0, .width = width, .height = height, .depth = 1
        };
        slot.texture.WriteTexels(nullptr, &region, pixels);
        slot.texture.FlushTexels(nullptr, &region);

        const int textureId = reservedTextures + slotIndex;
        texturePool.RegisterTexture(textureId, &slot.texture, nullptr);
        ImGui::GetIO().Fonts->SetTexID(ImTextureID(sDevice->GetTextureHandle(textureId, reservedSamplers)));
        fontSlot = slotIndex;
        logf(
            "[s2] font atlas %dx%d (R8, %zu KiB) uploaded (slot %d)", width, height, size_t(texBytes) / 1024,
            slotIndex
        );
        return true;
    }

    bool ensureBuffers(int set, size vtxBytes, size idxBytes) {
        const auto flags = nvn::MemoryPoolFlags::CPU_UNCACHED | nvn::MemoryPoolFlags::GPU_CACHED;
        if (!vertices[set].ready || vertices[set].bytes < vtxBytes) {
            vertices[set].finalize();
            if (!vertices[set].init(vtxBytes * 2, flags)) return false; // headroom: resizing is rare
        }
        if (!indices[set].ready || indices[set].bytes < idxBytes) {
            indices[set].finalize();
            if (!indices[set].init(idxBytes * 2, flags)) return false;
        }
        return true;
    }

    void setRenderState(nvn::CommandBuffer* cmd) {
        nvn::PolygonState polygon;
        polygon.SetDefaults()
            .SetPolygonMode(nvn::PolygonMode::FILL)
            .SetCullFace(nvn::Face::NONE)
            .SetFrontFace(nvn::FrontFace::CCW);
        cmd->BindPolygonState(&polygon);

        nvn::ColorState color;
        color.SetDefaults().SetLogicOp(nvn::LogicOp::COPY).SetAlphaTest(nvn::AlphaFunc::ALWAYS);
        for (int i = 0; i < 8; i++)
            color.SetBlendEnable(i, true);
        cmd->BindColorState(&color);

        nvn::BlendState blend;
        blend.SetDefaults()
            .SetBlendFunc(
                nvn::BlendFunc::SRC_ALPHA, nvn::BlendFunc::ONE_MINUS_SRC_ALPHA, nvn::BlendFunc::ONE,
                nvn::BlendFunc::ZERO
            )
            .SetBlendEquation(nvn::BlendEquation::ADD, nvn::BlendEquation::ADD);
        cmd->BindBlendState(&blend);

        // an overlay: never depth-tested against the scene (it disappears on Switch 2 otherwise)
        nvn::DepthStencilState depth;
        depth.SetDefaults().SetDepthTestEnable(false).SetDepthWriteEnable(false).SetStencilTestEnable(false);
        cmd->BindDepthStencilState(&depth);

        cmd->BindVertexAttribState(3, attribs);
        cmd->BindVertexStreamState(1, &stream);
        cmd->SetTexturePool(&texturePool);
        cmd->SetSamplerPool(&samplerPool);
    }

    void render(ImDrawData* drawData, const nvn::Texture* target) {
        if (!drawData || !drawData->Valid || drawData->CmdListsCount == 0 || drawData->TotalVtxCount == 0)
            return;

        const int set = frame++ % cFrameSets;
        setStage(7);
        if (fenced[set]) fences[set].Wait(100'000'000); // 100 ms cap: normally signaled frames ago
        setStage(8);
        fenced[set] = false;
        const size vtxBytes = size(drawData->TotalVtxCount) * sizeof(ImDrawVert);
        const size idxBytes = size(drawData->TotalIdxCount) * sizeof(ImDrawIdx);
        if (!ensureBuffers(set, vtxBytes, idxBytes)) {
            logLine("[s2] could not allocate ImGui vertex/index buffers");
            return;
        }
        GpuBuffer& vtx = vertices[set];
        GpuBuffer& idx = indices[set];

        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const float scaleX = sFbW / display.x, scaleY = sFbH / display.y;

        nvn::CommandBuffer* cmd = &commandBuffer;
        cmd->AddCommandMemory(&commandPool, ptrdiff_t(set * cCommandMemorySize), cCommandMemorySize);
        cmd->AddControlMemory(controlMemory[set], cControlMemorySize);
        cmd->BeginRecording();
        if (target) cmd->SetRenderTargets(1, &target, nullptr, nullptr, nullptr);
        cmd->SetViewport(0, 0, int(sFbW), int(sFbH));
        cmd->BindProgram(&program, nvn::ShaderStageBits::VERTEX | nvn::ShaderStageBits::FRAGMENT);
        setRenderState(cmd);

        size vtxOffset = 0, idxOffset = 0;
        nvn::TextureHandle bound = 0;
        for (int i = 0; i < drawData->CmdListsCount; i++) {
            const ImDrawList* list = drawData->CmdLists[i];
            const size listVtxBytes = size(list->VtxBuffer.Size) * sizeof(ImDrawVert);
            const size listIdxBytes = size(list->IdxBuffer.Size) * sizeof(ImDrawIdx);

            // the NVN2 shader wants positions in [0, 1] (it does pos * 2 - 1 itself). Built in a register and
            // written once: the buffer is CPU-uncached memory, where reading back is very slow.
            ImDrawVert* dst = reinterpret_cast<ImDrawVert*>(vtx.cpu() + vtxOffset);
            const float invW = 1.f / display.x, invH = 1.f / display.y;
            for (int v = 0; v < list->VtxBuffer.Size; v++) {
                ImDrawVert vert = list->VtxBuffer[v];
                vert.pos.x *= invW;
                vert.pos.y *= invH;
                dst[v] = vert;
            }
            memcpy(idx.cpu() + idxOffset, list->IdxBuffer.Data, listIdxBytes);
            cmd->BindVertexBuffer(0, vtx.gpu() + vtxOffset, listVtxBytes);

            for (const ImDrawCmd& draw : list->CmdBuffer) {
                if (draw.UserCallback) continue; // BTT uses none
                const ImVec4 clip = draw.ClipRect;
                if (clip.z <= clip.x || clip.w <= clip.y) continue;
                const int x = int(clip.x * scaleX), y = int(clip.y * scaleY);
                cmd->SetScissor(x, y, int(clip.z * scaleX) - x, int(clip.w * scaleY) - y);

                const nvn::TextureHandle tex = nvn::TextureHandle(draw.GetTexID());
                if (tex != bound) {
                    bound = tex;
                    cmd->BindTexture(nvn::ShaderStage::FRAGMENT, 0, tex);
                }
                cmd->DrawElementsBaseVertex(
                    nvn::DrawPrimitive::TRIANGLES,
                    sizeof(ImDrawIdx) == 2 ? nvn::IndexType::UNSIGNED_SHORT : nvn::IndexType::UNSIGNED_INT,
                    draw.ElemCount, idx.gpu() + idxOffset + draw.IdxOffset * sizeof(ImDrawIdx), draw.VtxOffset
                );
            }
            vtxOffset += listVtxBytes;
            idxOffset += listIdxBytes;
        }

        nvn::CommandHandle handle = cmd->EndRecording();
        setStage(9);
        sQueue->SubmitCommands(1, &handle);
        sQueue->FenceSync(&fences[set], nvn::SyncCondition::ALL_GPU_COMMANDS_COMPLETE, nvn::SyncFlagBits());
        fenced[set] = true;
    }
};

Renderer sRenderer;

// --- ImGui frame
// ---------------------------------------------------------------------------------------------------

// BTT's layout (window positions, the input display, the timer) assumes Switch 1's framebuffer sizes.
// Docked or handheld comes from the game's own render size (window crop: 3840x2160 docked, 1920x1080
// handheld), NOT from nn::oe::GetOperationMode: that is an IPC call to the applet manager (am). The console
// froze when am handed the screen to an applet (Album / Controllers from HOME; erpt 2521-0265 from
// "nn.am.AppletRunning", then 2162-0004) only with BTT's overlay active; the suspected cause is BTT asking am
// from the game's render thread every frame while am waits on the game. So nothing in BTT calls nn::oe per
// frame any more.
ImVec2 logicalDisplaySize() {
    return isDocked() ? ImVec2(1600, 900) : ImVec2(1280, 720);
}

// The fonts are baked ONCE, at boot, at 2x BTT's logical layout (so 3200x1800 worth of detail): sharp at 4K
// docked, downscaled slightly in handheld 1080p. No re-bake on dock/undock (a 4K re-bake took ~24 ms, a
// visible hitch, and its 4 MiB atlas), and one 2 MiB R8 atlas for the whole session.
constexpr float cFontDensity = 2.0f;

void addFonts() {
    ImFontAtlas* fonts = ImGui::GetIO().Fonts;
    ImFontConfig font;
    font.RasterizerDensity = cFontDensity;
    fonts->AddFontDefault(&font); // Fonts[0]: the UI font
    // Fonts[1]: large text (segment timer at 50 px, input display labels at 27 px). This renderer cannot add
    // glyphs after startup, so each font only exists at the size it was baked at: drawing the 13 px font at
    // 50 px stretches it ~4x. The scalable default font baked at 50 px stays sharp (smaller sizes are
    // downscaled from it).
    static const ImWchar cAscii[] = { 0x0020, 0x007E, 0 }; // digits and "Player 1": no Latin-1 needed
    ImFontConfig large;
    large.SizePixels = 50.f;
    large.RasterizerDensity = cFontDensity;
    large.GlyphRanges = cAscii;
    fonts->AddFontDefaultVector(&large);
}

bool initOverlay() {
    logf(
        "[s2] initializing ImGui: framebuffer %dx%d (%s), %d swapchain textures", int(sFbW), int(sFbH),
        sCropSeen ? "window crop" : "render target size", sWindowTextureCount
    );
    IMGUI_CHECKVERSION();
    ImGui::SetAllocatorFunctions(
        [](size_t size, void*) -> void* { return malloc(size); }, [](void* ptr, void*) { free(ptr); }, nullptr
    );
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.BackendPlatformName = "Switch 2 (BTT-Studio)";
    io.BackendRendererName = "NVN2 (LibHakkun ImGui shader)";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    io.DisplaySize = logicalDisplaySize();

    sFramebufferScale = sFbW / io.DisplaySize.x;
    addFonts();

    if (!sRenderer.initShader()) {
        logLine("[s2] ImGui shader setup failed");
        return false;
    }
    if (!sRenderer.initCommandBuffer()) {
        logLine("[s2] ImGui command buffer setup failed");
        return false;
    }
    if (!sRenderer.initPools() || !sRenderer.uploadFontAtlas()) {
        logLine("[s2] ImGui font/texture setup failed");
        return false;
    }
    if (sCallbacks.onContextCreated) sCallbacks.onContextCreated();
    logLine("[s2] ImGui ready");
    return true;
}

void drawFrame(const nvn::Texture* target) {
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = logicalDisplaySize();
    sFramebufferScale = sFbW / io.DisplaySize.x;

    const s64 now = s64(nn::os::GetSystemTick().value);
    const s64 freq = s64(nn::os::GetSystemTickFrequency().value);
    io.DeltaTime = sLastTick && freq ? float(now - sLastTick) / float(freq) : 1.f / 60.f;
    if (io.DeltaTime <= 0.f || io.DeltaTime > 1.f) io.DeltaTime = 1.f / 60.f;
    sLastTick = now;

    setStage(3);
    if (sCallbacks.onInput) sCallbacks.onInput();
    setStage(4);
    ImGui::NewFrame();
    setStage(5);
    if (sCallbacks.onDraw) sCallbacks.onDraw();
    setStage(6);
    ImGui::Render();
#if BTT_S2_DRAW // bisect switch S2_DRAW=OFF: everything but the GPU work (console freeze investigation)
    sRenderer.render(ImGui::GetDrawData(), target);
#endif
}

// --- NVN wrappers
// --------------------------------------------------------------------------------------------------

// Frame timing, logged every ~10 s: the overlay's CPU time per frame and the game's frame interval.
struct PerfStats {
    s64 overlaySum = 0, overlayMax = 0, frameSum = 0, frameMax = 0, lastPresent = 0;
    int frames = 0, slowFrames = 0, drawnFrames = 0; // slow: > 20 ms (a missed 60 fps refresh)

    static float ms(s64 ticks) {
        return float(ticks) * 1000.f / float(nn::os::GetSystemTickFrequency().value);
    }

    void frame(s64 now, s64 overlayTicks) {
        if (lastPresent) {
            const s64 interval = now - lastPresent;
            frameSum += interval;
            frameMax = interval > frameMax ? interval : frameMax;
            if (ms(interval) > 20.f) slowFrames++;
        }
        if (ImGui::GetDrawData() && ImGui::GetDrawData()->TotalVtxCount > 0) drawnFrames++;
        lastPresent = now;
        overlaySum += overlayTicks;
        overlayMax = overlayTicks > overlayMax ? overlayTicks : overlayMax;
        if (++frames < 600) return;
        logf(
            "[s2] perf: overlay %.2f ms avg / %.2f max, frame %.2f ms avg / %.2f max, %d slow of %d (%dx%d, "
            "BTT drew on %d%% of frames)",
            ms(overlaySum) / frames, ms(overlayMax), ms(frameSum) / (frames - 1), ms(frameMax), slowFrames,
            frames - 1, int(sFbW), int(sFbH), drawnFrames * 100 / frames
        );
        *this = PerfStats();
        lastPresent = now;
    }
};

PerfStats sPerf;

void presentTexture(nvn::Queue* queue, nvn::Window* window, int textureIndex) {
    // Our commands must go to the queue that presents, or they never composite with this image.
    setStage(1);
    if (queue) sQueue = queue;
    sPresentCount++;
    const s64 start = s64(nn::os::GetSystemTick().value);

    const nvn::Texture* target = sLastColorTarget;
    if (textureIndex >= 0 && textureIndex < sWindowTextureCount && sWindowTextures[textureIndex])
        target = sWindowTextures[textureIndex];

    // A second of frames in, the game has its device, queue and command buffers set up.
    // (bisect switches for the console freeze: S2_OVERLAYINIT=OFF creates nothing, S2_FRAME=OFF runs no
    // frames)
#if BTT_S2_OVERLAYINIT
    if (!sReady && !sInitFailed && sPresentCount > 60 && sDevice && sQueue && target) {
        updateFramebufferSize(target);
        sReady = initOverlay();
        sInitFailed = !sReady;
    }
#endif

    setStage(2);
    if (sReady && target) {
        updateFramebufferSize(target);
#if BTT_S2_FRAME
        drawFrame(target);
#endif
        const s64 end = s64(nn::os::GetSystemTick().value);
        sPerf.frame(end, end - start);
    }
    setStage(10);
    sOrigPresent(queue, window, textureIndex);
    setStage(0);
}

NVNboolean queueInitialize(nvn::Queue* queue, const nvn::QueueBuilder* builder) {
    NVNboolean result = sOrigQueueInit(queue, builder);
    sQueue = queue;
    return result;
}

NVNboolean windowInitialize(nvn::Window* window, const nvn::WindowBuilder* builder) {
    int count =
        nvn::pfncpp_nvnWindowBuilderGetNumTextures ? nvn::pfncpp_nvnWindowBuilderGetNumTextures(builder) : 0;
    sWindowTextureCount = count < cMaxWindowTextures ? count : cMaxWindowTextures;
    for (int i = 0; i < sWindowTextureCount; i++)
        sWindowTextures[i] = nvn::pfncpp_nvnWindowBuilderGetTexture(builder, i);
    logf("[s2] window: %d swapchain textures", count);
    return sOrigWindowInit(window, builder);
}

void windowSetCrop(nvn::Window* window, int x, int y, int w, int h) {
    sOrigSetCrop(window, x, y, w, h);
    if (w - x > 0 && h - y > 0) {
        sCropW = float(w - x);
        sCropH = float(h - y);
        sCropSeen = true;
    }
}

void commandBufferSetRenderTargets(
    nvn::CommandBuffer* cmd, int count, const nvn::Texture* const* colors,
    const nvn::TextureView* const* colorViews, const nvn::Texture* depth, const nvn::TextureView* depthView
) {
    if (count > 0 && colors && colors[0]) sLastColorTarget = colors[0];
    sOrigSetRenderTargets(cmd, count, colors, colorViews, depth, depthView);
}

template <typename F>
nvn::GenericFuncPtrFunc wrap(nvn::GenericFuncPtrFunc real, F& orig, F replacement) {
    orig = reinterpret_cast<F>(real);
    return reinterpret_cast<nvn::GenericFuncPtrFunc>(replacement);
}

nvn::GenericFuncPtrFunc getProcAddress(const nvn::Device* device, const char* name) {
    nvn::GenericFuncPtrFunc real = sRealGetProc(device, name);
    if (!real) return real; // never replace a function the driver does not have
    if (strcmp(name, "nvnQueuePresentTexture") == 0) return wrap(real, sOrigPresent, &presentTexture);
    if (strcmp(name, "nvnQueueInitialize") == 0) return wrap(real, sOrigQueueInit, &queueInitialize);
    if (strcmp(name, "nvnWindowInitialize") == 0) return wrap(real, sOrigWindowInit, &windowInitialize);
    if (strcmp(name, "nvnWindowSetCrop") == 0) return wrap(real, sOrigSetCrop, &windowSetCrop);
    if (strcmp(name, "nvnCommandBufferSetRenderTargets") == 0)
        return wrap(real, sOrigSetRenderTargets, &commandBufferSetRenderTargets);
    return real;
}

} // namespace

// Baked into main by make_hook_main.py (nvnLoadCProcs is one of the few functions 1.4.1's main still
// exports).
HkTrampoline nvnLoadCProcsHook = [](TrampolineStatic(), nvn::Device* device,
                                    nvn::DeviceGetProcAddressFunc realGetProc) -> void {
    // Not only the game calls this: subsdk0 (Nintendo's movie library) does too, with its own device, when a
    // movie plays. BTT keeps the first device it sees (the game's, at boot) and loads its own nvn:: table
    // once per device it keeps. Every call is still wrapped: both callers fill main's one NVN table, so an
    // unwrapped call would drop BTT's present hook.
    if (!sRealGetProc) sRealGetProc = realGetProc;
    if (!sCppProcsLoaded || (device && !sDevice)) {
        nvn::nvnLoadCPPProcs(device, realGetProc); // our own nvn:: C++ calls go straight to the driver
        sCppProcsLoaded = true;
    }
    if (device && !sDevice) sDevice = device;
#if BTT_S2_WRAP
    orig(device, &getProcAddress); // the game's lookups go through our wrappers
#else
    orig(device, realGetProc); // bisect switch S2_WRAP=OFF: the game gets the real functions (no overlay)
#endif
};

void installNvnHooks(const OverlayCallbacks& callbacks) {
    sCallbacks = callbacks;
    nvnLoadCProcsHook.installAtSym<"nvnLoadCProcs">();
}

bool isDocked() {
    return sFbW > 2000.f; // see logicalDisplaySize
}

int getOverlayStage() {
    return __atomic_load_n(&sStage, __ATOMIC_RELAXED);
}

int getPresentCount() {
    return __atomic_load_n(&sPresentCount, __ATOMIC_RELAXED);
}

bool isOverlayReady() {
    return sReady;
}

float getFramebufferScale() {
    return sFramebufferScale;
}

} // namespace btt::s2
