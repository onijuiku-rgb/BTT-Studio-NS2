// UDP log for the Switch 2 build. Inside SMO 1.4.1 the game's own SD access is refused (nn::fs::MountSdCard =
// 2002-6400) and there is no IPC log sink, so UDP to a PC is the one output channel. HW-proven recipe
// (S2-Tests):
//   - a worker started with the game's own nn::os threads (a raw-svc hk::os::Thread produced nothing
//   on 1.4.1);
//   - nifm requests retried until the network is up (it only comes up once the game has brought it up);
//   - the game's socket library is reused (Initialize only if Socket() fails);
//   - nn::socket takes BSD sockaddr (byte 0 length, byte 1 family): sin_family must be InetHtons(AF_INET)
//   with the
//     Linux sockaddr_in, or every packet is silently dropped.
// Lines logged before the socket is open are kept in a ring and sent once it is.

#include <nn/nifm.h>
#include <nn/os.h>
#include <nn/socket.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>

#include "src/s2/S2.h"

namespace btt::s2 {

namespace {

constexpr int cLineSize = 256;
constexpr int cRingLines =
    256; // boot logs wait here until the network is up (may take until a kingdom is loaded)

char sRing[cRingLines][cLineSize];
u32 sRingHead = 0; // next line to write
u32 sRingTail = 0; // next line to send
u32 sDropped = 0;
int sRingLock = 0;

void lock() {
    while (__atomic_exchange_n(&sRingLock, 1, __ATOMIC_ACQUIRE))
        ;
}

void unlock() {
    __atomic_store_n(&sRingLock, 0, __ATOMIC_RELEASE);
}

constexpr ulong cSocketPoolSize = 0x600000;
constexpr ulong cSocketAllocPoolSize = 0x20000;
// The socket library's memory is only needed when the game has not initialized sockets itself, so it is
// allocated then, not reserved for the whole session (it was 6.1 MiB of static memory).
s32 sSocket = -1;

// nn::os::ThreadType's size changed across SDKs (1.4.1 uses SDK 20.5.4), so give it more room than any
// version needs.
alignas(16) u8 sThreadObject[0x1000];
alignas(0x1000) u8 sThreadStack[0x10000];
bool sThreadStarted = false;

void sleepMs(s64 ms) {
    nn::os::SleepThread(nn::TimeSpan::FromNanoSeconds(ms * 1000000));
}

// Brings the network up for the log (retried until it is: the player may still be on the title screen). Only
// with S2_UDPLOG=ON; the console freeze (Album / Controllers from HOME) also happens without the log, so this
// request is not its cause.
bool waitForNetwork() {
    nn::nifm::Initialize();
    while (true) {
        nn::nifm::SubmitNetworkRequest();
        while (nn::nifm::IsNetworkRequestOnHold())
            sleepMs(100);
        if (nn::nifm::IsNetworkAvailable()) return true;
        sleepMs(5000);
    }
}

bool openSocket() {
    static bool sInitialized = false;
    sSocket = nn::socket::Socket(AF_INET, SOCK_DGRAM, 0);
    if (sSocket < 0 && !sInitialized) { // the game had not initialized its socket library: do it ourselves
        sInitialized = true;
        void* pool = aligned_alloc(0x1000, cSocketPoolSize + cSocketAllocPoolSize);
        if (!pool) return false;
        nn::socket::Initialize(pool, cSocketPoolSize, cSocketAllocPoolSize, 14);
        sSocket = nn::socket::Socket(AF_INET, SOCK_DGRAM, 0);
    }
    if (sSocket < 0) return false;

    sockaddr_in addr = {};
    addr.sin_family = nn::socket::InetHtons(AF_INET); // BSD layout, see the top of this file
    addr.sin_port = nn::socket::InetHtons(cLogServerPort);
    nn::socket::InetAton(cLogServerIp, &addr.sin_addr);
    nn::socket::Connect(sSocket, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    return true;
}

// Sends every queued line. Lines are copied out under the lock and sent outside it.
void flush() {
    char line[cLineSize];
    while (true) {
        lock();
        if (sRingTail == sRingHead) {
            unlock();
            break;
        }
        memcpy(line, sRing[sRingTail % cRingLines], cLineSize);
        sRingTail++;
        u32 dropped = sDropped;
        sDropped = 0;
        unlock();

        if (dropped) {
            char note[64];
            int n = snprintf(note, sizeof(note), "[log] %u line(s) dropped (ring full)\n", dropped);
            nn::socket::Send(sSocket, note, n, 0);
        }
        nn::socket::Send(sSocket, line, strlen(line), 0);
    }
}

void logThread(void*) {
    sleepMs(5000); // let the game finish booting before touching the network
    waitForNetwork();
    for (int i = 0; i < 30 && !openSocket(); i++)
        sleepMs(1000);       // the game's socket library may still be initializing
    if (sSocket < 0) return; // no socket: lines stay queued, nothing else depends on the log

    logLine("[s2] BTT-Studio UDP log connected");
    // Stall detector: this thread does not depend on the game's frames, so it can tell "the game stopped
    // presenting" (a hang in rendering or game logic) from "the whole process froze" (then this goes quiet
    // too).
    int lastPresents = getPresentCount(), stalledTicks = 0;
    for (int tick = 0;; tick++) {
        flush();
        sleepMs(50);
        if (tick % 20 != 0) continue; // once a second
        const int presents = getPresentCount();
        if (presents == lastPresents && presents > 0) {
            // stage: where the render thread is in BTT's present hook (0 = not in it: the game stopped
            // presenting)
            if (++stalledTicks == 3)
                logf(
                    "[s2] stall: no frame presented for 3 s (frames so far %d, BTT render stage %d)",
                    presents, getOverlayStage()
                );
            else if (stalledTicks > 3 && (stalledTicks < 60 || stalledTicks % 30 == 0))
                logf(
                    "[s2] stall: still none after %d s (BTT render stage %d)", stalledTicks, getOverlayStage()
                );
        } else {
            if (stalledTicks >= 3) logf("[s2] stall over: frames resumed after ~%d s", stalledTicks);
            stalledTicks = 0;
        }
        lastPresents = presents;
    }
}

} // namespace

void logLine(const char* text) {
    lock();
    if (sRingHead - sRingTail >= u32(cRingLines)) { // full: keep the oldest lines (boot order matters most)
        sDropped++;
        unlock();
        return;
    }
    char* slot = sRing[sRingHead % cRingLines];
    int n = snprintf(slot, cLineSize - 1, "%s", text);
    if (n < 0) n = 0;
    if (n > cLineSize - 2) n = cLineSize - 2;
    if (n == 0 || slot[n - 1] != '\n') {
        slot[n] = '\n';
        slot[n + 1] = '\0';
    }
    sRingHead++;
    unlock();
}

void logf(const char* fmt, ...) {
    char line[cLineSize];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    logLine(line);
}

void startLogThread() {
#if !BTT_S2_UDPLOG
    return; // built with S2_UDPLOG=OFF: no log thread, no network use (lines are dropped once the ring is
            // full)
#endif
    if (sThreadStarted) return;
    sThreadStarted = true;
    auto* thread = reinterpret_cast<nn::os::ThreadType*>(sThreadObject);
    if (nn::os::CreateThread(thread, logThread, nullptr, sThreadStack, sizeof(sThreadStack), 20)
            .IsSuccess()) {
        nn::os::SetThreadName(thread, "BTT-UdpLog");
        nn::os::StartThread(thread);
    }
}

void imguiAssertFailed(const char* expr, const char* file, int line) {
    const char* name = strrchr(file, '/');
    logf("[imgui] assert failed: %s (%s:%d)", expr, name ? name + 1 : file, line);
}

} // namespace btt::s2
