// SD card access from inside SMO 1.4.1 through kaiHEN.
//
// The game's own nn::fs is refused the SD card on Switch 2 (2002-6400), but kaiHEN (protocol 14) gives a
// module inside a game a way in:
//   1. ldr:ro through the game SDK's SM client (the game already holds the process's one sm: connection), as
//      kaiHEN's own attach module does;
//   2. KaihenRoCommand_AttachProcess binds that session to this process;
//   3. KaihenRoCommand_GetHomebrewSession opens a HEN homebrew session on it;
//   4. HenHomebrewCommand_GetFilesystemRoot gives a clone of HEN's fsp-srv root, which may open the SD card;
//   5. IFileSystemProxy::OpenSdCardFileSystem, then ordinary IFileSystem / IFile commands.
// The IPC messages are encoded here by hand (HIPC + CMIF, non-domain sessions): kaiHEN's servers are not
// asked anything else (such as the pointer buffer size LibHakkun's request builder queries first).
//
// HW 2026-12-08 (kaiHEN 20261201.1): works (a test file was written). A runtime hook through
// KaihenRoCommand_WriteCode (65018, on the same attached ldr:ro session) was proven the same day: getCoinNum
// hooked with a trampoline in BTT's own code, both written with expected-byte checks (the code is
// execute-only, so the original bytes came from the 1.4.1 dump). BTT keeps baking its hooks
// (make_hook_main.py).
//
// startSdCard (nnMain hook) opens the SD card on a thread of its own, at boot, and creates sdmc:/BTT-Studio;
// sdState() tells when it is ready. After that the file functions run on the game thread only
// (SettingsStore): one SD session, used by one thread at a time.

#include "hk/svc/api.h"
#include "hk/svc/cpu.h"
#include "hk/svc/types.h"

#include <nn/os.h>

#include <cstdio>
#include <cstring>

#include "src/s2/S2.h"

// The game SDK's SM client (exported by SMO 1.4.1's sdk; syms/nn/sm.sym).
extern "C" u32 bttSmInitialize() __asm__("_ZN2nn2sm10InitializeEv");
extern "C" void bttSmFinalize() __asm__("_ZN2nn2sm8FinalizeEv");
extern "C" u32 bttSmGetServiceHandle(u32* out, const char* name, unsigned long length) __asm__(
    "_ZN2nn2sm16GetServiceHandleEPNS_3svc6HandleEPKcm"
);

namespace btt::s2 {

namespace {

using Handle = u32;
constexpr Handle cCurrentProcess = 0xFFFF8001;

// kaiHEN (libkaihen/include/kaihen/protocol.h, protocol 14)
constexpr u32 cRoGetHomebrewSession = 65004;
constexpr u32 cRoAttachProcess = 65019;
constexpr u32 cHenGetStatus = 0;
constexpr u32 cHenGetFilesystemRoot = 16;
// fsp-srv
constexpr u32 cFsOpenSdCardFileSystem = 18;
constexpr u32 cFsCreateFile = 0;
constexpr u32 cFsDeleteFile = 1;
constexpr u32 cFsCreateDirectory = 2;
constexpr u32 cFsOpenFile = 8;
constexpr u32 cFileRead = 0;
constexpr u32 cFileWrite = 1;
constexpr u32 cFileGetSize = 4;
constexpr u32 cOpenRead = 1, cOpenWrite = 2;
constexpr u32 cFsPathMax = 0x301;
constexpr u32 cFsResultPathNotFound = 0x202;      // 2002-0001
constexpr u32 cFsResultPathAlreadyExists = 0x402; // 2002-0002

char sStatus[160] = "opening the SD card";
int sState = int(SdState::Pending); // SdState (an int for the __atomic builtins)
Handle sSdFs = 0;                   // the SD card's IFileSystem (kept open)

struct Buffer {
    const void* data = nullptr;
    u64 size = 0;
    u32 mode = 0; // 0: normal, 1: non-secure
};

struct Message {
    u32 command = 0;
    const void* data = nullptr; // CMIF payload
    u32 dataSize = 0;
    bool sendPid = false;
    Handle copyHandle = 0;         // 0: none
    const void* pointer = nullptr; // one X (pointer) buffer, e.g. an fs path
    u16 pointerSize = 0;
    Buffer mapAlias[2];  // A (map alias, in) buffers; size 0 = unused
    Buffer receive;      // one B (map alias, out) buffer; size 0 = unused
    void* out = nullptr; // reply payload
    u32 outSize = 0;
    Handle outHandle = 0; // the first handle the reply carries (copy or move)
};

u32* tls() {
    return reinterpret_cast<u32*>(hk::svc::getTLS()->ipcMessageBuffer);
}

void putBufferDescriptor(u32* buf, u32& w, const Buffer& b) { // A / B descriptor
    const u64 a = u64(b.data), s = b.size;
    buf[w++] = u32(s);
    buf[w++] = u32(a);
    buf[w++] =
        (b.mode & 3) | u32((a >> 36) & 0x3FFFFF) << 2 | u32((s >> 32) & 15) << 24 | u32((a >> 32) & 15) << 28;
}

// One CMIF request on a non-domain session. Returns the kernel's or the server's result (0 = success).
u32 request(Handle session, Message& m) {
    u32* buf = tls();
    memset(buf, 0, 0x100);
    const bool special = m.sendPid || m.copyHandle;
    const u32 statics = m.pointer ? 1 : 0;
    const u32 sendBuffers = (m.mapAlias[0].size ? 1 : 0) + (m.mapAlias[1].size ? 1 : 0);
    const u32 receiveBuffers = m.receive.size ? 1 : 0;
    // data words: up to 16 bytes of alignment padding, the CMIF header (16 bytes), the payload
    const u32 dataWords = (16 + 16 + ((m.dataSize + 3) & ~3u)) / 4;
    buf[0] = 4 | (statics << 16) | (sendBuffers << 20) | (receiveBuffers << 24); // type 4: CMIF request
    buf[1] = dataWords | (special ? 1u << 31 : 0);
    u32 w = 2;
    if (special) {
        buf[w++] = (m.sendPid ? 1 : 0) | ((m.copyHandle ? 1u : 0u) << 1);
        if (m.sendPid) w += 2; // the kernel fills in the PID
        if (m.copyHandle) buf[w++] = m.copyHandle;
    }
    if (m.pointer) { // X descriptor, static index 0
        const u64 a = u64(m.pointer);
        buf[w++] = 0 | u32((a >> 36) & 0x3F) << 6 | u32((a >> 32) & 15) << 12 | u32(m.pointerSize) << 16;
        buf[w++] = u32(a);
    }
    for (const Buffer& b : m.mapAlias)
        if (b.size) putBufferDescriptor(buf, w, b);
    if (m.receive.size) putBufferDescriptor(buf, w, m.receive);
    const u32 header = (w * 4 + 15) / 16 * 4; // CMIF header: 16-byte aligned
    buf[header + 0] = 0x49434653;             // "SFCI"
    buf[header + 1] = 0;
    buf[header + 2] = m.command;
    buf[header + 3] = 0;
    if (m.dataSize) memcpy(&buf[header + 4], m.data, m.dataSize);

    const u32 kernel = u32(hk::svc::SendSyncRequest(session).getValue());
    if (kernel != 0) return kernel;

    // reply
    w = 2;
    if (buf[1] >> 31) {
        const u32 s = buf[w++];
        const u32 copies = (s >> 1) & 15, moves = (s >> 5) & 15;
        if (s & 1) w += 2;
        if (copies + moves > 0) m.outHandle = buf[w];
        w += copies + moves;
    }
    w += ((buf[0] >> 16) & 15) * 2 +
         (((buf[0] >> 20) & 15) + ((buf[0] >> 24) & 15) + ((buf[0] >> 28) & 15)) * 3;
    const u32 out = (w * 4 + 15) / 16 * 4;
    if (buf[out] != 0x4F434653) return 0xBADC0DE; // "SFCO" missing: not a CMIF reply
    const u32 result = buf[out + 2];
    if (result == 0 && m.out && m.outSize) memcpy(m.out, &buf[out + 4], m.outSize);
    return result;
}

void close(Handle h) {
    if (h) hk::svc::CloseHandle(h);
}

// results as the 2XXX-YYYY codes the Switch shows (module 2000 + (r & 0x1ff), description r >> 9)
void describe(char* out, size_t size, const char* what, u32 result) {
    snprintf(
        out, size, "%s failed: 0x%x (%04u-%04u)", what, result, 2000 + (result & 0x1FF),
        (result >> 9) & 0x1FFF
    );
}

bool step(u32 result, const char* what) {
    if (result == 0) return true;
    describe(sStatus, sizeof(sStatus), what, result);
    logf("[sd] %s", sStatus);
    return false;
}

u32 fsPathRequest(
    Handle fs, u32 command, const char* path, const void* data, u32 dataSize, Handle* outHandle
) {
    char fsPath[cFsPathMax] = {};
    strncpy(fsPath, path, sizeof(fsPath) - 1);
    Message m;
    m.command = command;
    m.data = data;
    m.dataSize = dataSize;
    m.pointer = fsPath;
    m.pointerSize = cFsPathMax;
    const u32 r = request(fs, m);
    if (outHandle) *outHandle = m.outHandle;
    return r;
}

void openSdCard() {
    // 1. ldr:ro through the game's SM session
    Handle ro = 0;
    if (!step(bttSmInitialize(), "sm Initialize")) return;
    static const char cRoName[] = "ldr:ro";
    const u32 smResult = bttSmGetServiceHandle(&ro, cRoName, sizeof(cRoName) - 1);
    bttSmFinalize();
    if (!step(smResult, "get ldr:ro")) return;

    // 2. bind it to this process (kept open for the process's life: RO holds the handle while it is)
    const u64 pidPlaceholder = 0;
    Message attach;
    attach.command = cRoAttachProcess;
    attach.data = &pidPlaceholder;
    attach.dataSize = sizeof(pidPlaceholder);
    attach.sendPid = true;
    attach.copyHandle = cCurrentProcess;
    if (!step(request(ro, attach), "RO AttachProcess")) return;

    // 3. HEN homebrew session
    Message hb;
    hb.command = cRoGetHomebrewSession;
    hb.data = &pidPlaceholder;
    hb.dataSize = sizeof(pidPlaceholder);
    hb.sendPid = true;
    if (!step(request(ro, hb), "RO GetHomebrewSession")) return;
    const Handle hen = hb.outHandle;

    u32 status[8] = {};
    Message st;
    st.command = cHenGetStatus;
    st.out = status;
    st.outSize = sizeof(status);
    if (step(request(hen, st), "HEN GetStatus"))
        logf(
            "[sd] HEN status: %08x %08x %08x %08x %08x %08x", status[0], status[1], status[2], status[3],
            status[4], status[5]
        );

    // 4. HEN's FS root
    Message root;
    root.command = cHenGetFilesystemRoot;
    const bool gotRoot = step(request(hen, root), "HEN GetFilesystemRoot");
    close(hen);
    if (!gotRoot) return;

    // 5. the SD card (its IFileSystem stays open; the root is not needed after this)
    Message sd;
    sd.command = cFsOpenSdCardFileSystem;
    const bool opened = step(request(root.outHandle, sd), "OpenSdCardFileSystem");
    close(root.outHandle);
    if (!opened) return;
    sSdFs = sd.outHandle;

    const u32 r = fsPathRequest(sSdFs, cFsCreateDirectory, "/BTT-Studio", nullptr, 0, nullptr);
    if (r != 0 && r != cFsResultPathAlreadyExists && !step(r, "create sdmc:/BTT-Studio")) return;

    snprintf(sStatus, sizeof(sStatus), "ready (sdmc:/BTT-Studio)");
    logf("[sd] %s", sStatus);
    __atomic_store_n(&sState, int(SdState::Ready), __ATOMIC_RELEASE);
    // ro stays open: the attach (and kaiHEN's view of this process) lasts while it is
}

alignas(0x1000) u8 sStack[0x4000];
alignas(16) u8 sThread[0x1000]; // nn::os::ThreadType (as UdpLog.cpp)

void threadMain(void*) {
    openSdCard();
    if (__atomic_load_n(&sState, __ATOMIC_ACQUIRE) != int(SdState::Ready))
        __atomic_store_n(&sState, int(SdState::Failed), __ATOMIC_RELEASE);
}

} // namespace

SdState sdState() {
    return SdState(__atomic_load_n(&sState, __ATOMIC_ACQUIRE));
}

const char* sdStatus() {
    return sStatus;
}

bool sdReadFile(const char* path, void* out, u64 size) {
    if (sdState() != SdState::Ready) return false;
    Handle file = 0;
    const u32 mode = cOpenRead;
    if (fsPathRequest(sSdFs, cFsOpenFile, path, &mode, sizeof(mode), &file) != 0) return false; // missing
    s64 fileSize = -1;
    Message gs;
    gs.command = cFileGetSize;
    gs.out = &fileSize;
    gs.outSize = sizeof(fileSize);
    bool ok = request(file, gs) == 0 && fileSize == s64(size);
    if (ok) {
        const struct {
            u32 option;
            u32 pad;
            s64 offset;
            u64 size;
        } in = { 0, 0, 0, size };

        u64 read = 0;
        Message rd;
        rd.command = cFileRead;
        rd.data = &in;
        rd.dataSize = sizeof(in);
        rd.receive = { out, size, 1 };
        rd.out = &read;
        rd.outSize = sizeof(read);
        const u32 r = request(file, rd);
        ok = r == 0 && read == size;
        if (r != 0) {
            char why[96];
            describe(why, sizeof(why), "read", r);
            logf("[sd] %s: %s", path, why);
        }
    } else {
        logf("[sd] %s has %lld bytes, expected %llu", path, (long long)fileSize, (unsigned long long)size);
    }
    close(file);
    return ok;
}

bool sdWriteFile(const char* path, const void* data, u64 size) {
    if (sdState() != SdState::Ready) return false;
    u32 r = fsPathRequest(sSdFs, cFsDeleteFile, path, nullptr, 0, nullptr); // a fresh file: no stale tail
    if (r != 0 && r != cFsResultPathNotFound) return step(r, "delete the old file");

    const struct {
        u32 option;
        u32 pad;
        u64 size;
    } create = { 0, 0, size };

    if ((r = fsPathRequest(sSdFs, cFsCreateFile, path, &create, sizeof(create), nullptr)) != 0)
        return step(r, "create file");
    const u32 mode = cOpenWrite;
    Handle file = 0;
    if ((r = fsPathRequest(sSdFs, cFsOpenFile, path, &mode, sizeof(mode), &file)) != 0)
        return step(r, "open for writing");

    const struct {
        u32 option; // 1: flush
        u32 pad;
        s64 offset;
        u64 size;
    } write = { 1, 0, 0, size };

    Message wr;
    wr.command = cFileWrite;
    wr.data = &write;
    wr.dataSize = sizeof(write);
    wr.mapAlias[0] = { data, size, 1 };
    r = request(file, wr);
    close(file);
    return step(r, "write");
}

void startSdCard() {
    auto* thread = reinterpret_cast<nn::os::ThreadType*>(sThread);
    if (nn::os::CreateThread(thread, threadMain, nullptr, sStack, sizeof(sStack), 24).IsSuccess()) {
        nn::os::SetThreadName(thread, "BTT-SdCard");
        nn::os::StartThread(thread);
    } else {
        snprintf(sStatus, sizeof(sStatus), "could not start its thread");
        __atomic_store_n(&sState, int(SdState::Failed), __ATOMIC_RELEASE);
    }
}

} // namespace btt::s2
