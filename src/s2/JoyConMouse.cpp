// Joy-Con 2 mouse mode ("Nmouse") as BTT's mouse on Switch 2.
//
// SMO 1.4.1 never uses the Nmouse API, but the SDK it ships with (sdk) implements it, so BTT turns it on
// itself: nn::hid::detail::InitializeNmouse hands the hid service a work buffer as transfer memory, which the
// service then fills with every Nmouse device's state; GetMergedNmouseHandle gives the handle that merges all
// sources, and GetNmouseState reads it. The detail:: functions return a Result (the public ones abort the
// process on failure), so a failure only turns this off.
//
// Reverse engineered from the 1.4.1 sdk (no headers):
//   - work buffer: 0x220 header + 17 devices x 0x818 = 0x8b98 bytes -> 0x9000, page aligned (transfer memory)
//   - InitializeNmouse(buffer, size, width, height, NmousePointerType): width/height = the pointer's range
//   - NmouseHandle: 8 bytes, passed by value; NmouseState: 0x30 bytes, copied field by field from the
//   service's
//     0x70-byte records. Layout assumed to match MouseState (sampling number, an 8-byte field, x, y, dx, dy,
//     wheel x, wheel y, buttons, attributes); the raw words are logged on change so the assumption can be
//     checked on HW.

#include "nn/hid.h" // IWYU pragma: keep

#include <cstdlib>
#include <cstring>

#include "src/s2/S2.h"

namespace nn::hid {
struct NmouseHandle {
    u64 value;
};

struct NmouseState {
    u32 raw[12];
};

static_assert(sizeof(NmouseState) == 0x30);

enum NmousePointerType : int {};

namespace detail {
nn::Result InitializeNmouse(void* buffer, unsigned long size, int width, int height, NmousePointerType type);
nn::Result GetMergedNmouseHandle(NmouseHandle* out);
nn::Result GetNmouseState(NmouseState* out, NmouseHandle handle);
nn::Result EnableNmousePointer(NmouseHandle handle, bool enable);
nn::Result ListNmouseHandles(int* count, NmouseHandle* out, int max);
} // namespace detail
} // namespace nn::hid

namespace btt::s2 {

namespace {

constexpr unsigned long cBufferSize = 0x9000;
constexpr int cWidth = 1280, cHeight = 720; // InputHelper's mouse space (ImGui.cpp scales it to the display)

bool sReady = false;
nn::hid::NmouseHandle sHandle {};
nn::hid::NmouseState sLastRaw {};
int sFrame = 0, sLastLogFrame = -1000, sLastMoveFrame = -100000;
bool sSawPointer = false;
u32 sLastPos[2] = {};

bool ok(nn::Result r, const char* what) {
    if (r.IsFailure()) logf("[mouse] Joy-Con mouse: %s failed: 0x%x", what, r.GetInnerValueForDebug());
    return r.IsSuccess();
}

} // namespace

void initJoyConMouse() {
    if (sReady) return;
    void* buffer = aligned_alloc(0x1000, cBufferSize);
    if (!buffer) {
        logLine("[mouse] Joy-Con mouse: no memory for the work buffer");
        return;
    }
    memset(buffer, 0, cBufferSize);
    if (!ok(nn::hid::detail::InitializeNmouse(
                buffer, cBufferSize, cWidth, cHeight, nn::hid::NmousePointerType(0)
            ),
            "InitializeNmouse")) {
        free(buffer);
        return;
    }
    if (!ok(nn::hid::detail::GetMergedNmouseHandle(&sHandle), "GetMergedNmouseHandle")) return;
    ok(nn::hid::detail::EnableNmousePointer(sHandle, true), "EnableNmousePointer");
    sReady = true;
    logf("[mouse] Joy-Con mouse ready (handle %llx)", (unsigned long long)sHandle.value);
}

// Fills `out` from the Joy-Con mouse; false when there is none (or it reports nothing yet).
bool readJoyConMouse(nn::hid::MouseState* out) {
    if (!sReady) return false;
    sFrame++;
    nn::hid::NmouseState s {};
    if (nn::hid::detail::GetNmouseState(&s, sHandle).IsFailure()) return false;

    // raw words on change, at most twice a second, to check the assumed layout on hardware
    if (memcmp(&s.raw[2], &sLastRaw.raw[2], sizeof(s.raw) - 8) != 0 && sFrame - sLastLogFrame >= 30) {
        sLastLogFrame = sFrame;
        logf(
            "[mouse] raw %08x %08x | %08x %08x | %d %d | %d %d | %d %d | %08x %08x", s.raw[0], s.raw[1],
            s.raw[2], s.raw[3], int(s.raw[4]), int(s.raw[5]), int(s.raw[6]), int(s.raw[7]), int(s.raw[8]),
            int(s.raw[9]), s.raw[10], s.raw[11]
        );
        if (sFrame % 300 == 0 || !sSawPointer) {
            int count = 0;
            nn::hid::NmouseHandle handles[8];
            if (nn::hid::detail::ListNmouseHandles(&count, handles, 8).IsSuccess())
                logf("[mouse] %d Nmouse device(s)", count);
        }
    }
    sLastRaw = s;

    u64 sampling = u64(s.raw[0]) | u64(s.raw[1]) << 32;
    if (sampling == 0) return false; // nothing reported yet
    sSawPointer = true;
    if (s.raw[4] != sLastPos[0] || s.raw[5] != sLastPos[1] || s.raw[6] || s.raw[7] || s.raw[10])
        sLastMoveFrame = sFrame;
    sLastPos[0] = s.raw[4];
    sLastPos[1] = s.raw[5];
    // connected: MouseAttribute::IsConnected is bit 1 of the attributes (assumed the same here); until the
    // layout is confirmed, a mouse that moved or clicked in the last 5 seconds also counts
    bool connected = (s.raw[11] & 2) || sFrame - sLastMoveFrame < 300;
    if (!connected) return false;

    *out = nn::hid::MouseState();
    out->mSamplingNumber = sampling;
    out->mX = int(s.raw[4]);
    out->mY = int(s.raw[5]);
    out->mDeltaX = int(s.raw[6]);
    out->mDeltaY = int(s.raw[7]);
    out->mWheelDeltaX = int(s.raw[8]);
    out->mWheelDeltaY = int(s.raw[9]);
    memcpy(&out->mButtons, &s.raw[10], sizeof(u32));
    out->mAttributes.Set(int(nn::hid::MouseAttribute::IsConnected), true);
    return true;
}

} // namespace btt::s2
