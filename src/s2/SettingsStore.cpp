// BTT's settings and teleport slots on Switch 2: on the SD card, like Switch 1 BTT, or in the game's save
// data when the SD card cannot be reached.
//
// SD card (preferred): sdmc:/BTT-Studio/Settings.bin and Teleport-States.bin, the same files and formats as
// Switch 1 BTT (raw SettingsMgr::Settings; Menu::TpState[8]), so they can be copied between the two.
// SMO 1.4.1's own nn::fs is refused the SD card (2002-6400); src/s2/KaihenSd.cpp reaches it through kaiHEN
// (HW 2026-12-08).
//
// Save data (fallback, e.g. an older kaiHEN): the game mounts its save storage as "save"
// (al::SaveDataSequenceInitDir) and the process may use the same nn::fs calls (idea from BTT's developer).
// Kept in files of their own (save:/BTT-Studio/Settings.bin, Teleport.bin) rather than inside the game's
// files, which the game rewrites on every save. A write is committed (CommitSaveData), which fails while the
// game has a save file open and is then retried.
//
// Settings and teleports found only in the save data (from builds before the SD card) are copied to the SD
// card once; the save data copies are left as they are.
//
// Runs on the game thread (HakoniwaSequence::update). Settings are written a couple of seconds after they
// last changed.

#include "nn/fs.h" // IWYU pragma: keep

#include <cstdio>
#include <cstring>

#include "menu/Menu.h"
#include "src/s2/S2.h"
#include "src/settings/SettingsMgr.h"

namespace btt::s2 {

namespace {

using Settings = SettingsMgr::Settings;
using TpState = btt::Menu::TpState;
constexpr ulong cTeleportSize = sizeof(TpState) * 8;

constexpr const char* cSdSettings = "/BTT-Studio/Settings.bin";
constexpr const char* cSdTeleports = "/BTT-Studio/Teleport-States.bin";

constexpr const char* cMount = "save";
constexpr const char* cSaveRoot = "save:/";
constexpr const char* cSaveDir = "save:/BTT-Studio";
constexpr const char* cSaveSettings = "save:/BTT-Studio/Settings.bin";
constexpr const char* cSaveTeleports = "save:/BTT-Studio/Teleport.bin";

constexpr int cSettleFrames = 120;   // write ~2 s after the last change
constexpr int cRetryFrames = 600;    // a failed write is retried ~10 s later
constexpr int cMaxFailures = 5;      // then saving stops for this session (the log says why)
constexpr int cSaveMountWait = 1800; // with the SD card ready, wait ~30 s at most for the save (for the copy)

enum class State { WaitForStorage, Ready, Off };
enum class Where { None, Sd, Save };
State sState = State::WaitForStorage;
Where sWhere = Where::None;
int sFrame = 0;
Settings sStored;   // what the file holds (or the defaults, before the first write)
Settings sLastSeen; // the settings as of the previous frame (to wait until they stop changing)
int sSettledFrames = 0;
int sRetryAt = 0;
int sFailures = 0;
u32 sTeleportRequest = 0; // 1: store, 2: load (from the menu, render thread)
char sLocation[96] = "not loaded yet";

// --- save data (nn::fs on the game's "save" mount)

bool entryType(const char* path, nn::fs::DirectoryEntryType* type) {
    return nn::fs::GetEntryType(type, path).IsSuccess();
}

bool check(nn::Result result, const char* what) {
    if (result.IsFailure()) logf("[settings] %s failed: 0x%x", what, result.GetInnerValueForDebug());
    return result.IsSuccess();
}

bool saveMounted() {
    nn::fs::DirectoryEntryType type;
    return entryType(cSaveRoot, &type);
}

// Reads exactly `size` bytes from path into out; false (out untouched) if missing or another size.
bool saveRead(const char* path, void* out, ulong size) {
    nn::fs::DirectoryEntryType type;
    if (!entryType(path, &type)) return false;
    nn::fs::FileHandle handle;
    if (!check(nn::fs::OpenFile(&handle, path, nn::fs::OpenMode_Read), "open for reading")) return false;
    long current = 0;
    nn::fs::GetFileSize(&current, handle);
    bool ok = current == long(size) && check(nn::fs::ReadFile(handle, long(0), out, size), "read");
    nn::fs::CloseFile(handle);
    return ok;
}

// Writes `size` bytes to path (re-created when its size differs), then commits the save.
bool saveWrite(const char* path, const void* data, ulong size) {
    nn::fs::DirectoryEntryType type;
    if (!entryType(cSaveDir, &type) && !check(nn::fs::CreateDirectory(cSaveDir), "create directory"))
        return false;

    if (entryType(path, &type)) {
        nn::fs::FileHandle probe;
        long current = 0;
        if (nn::fs::OpenFile(&probe, path, nn::fs::OpenMode_Read).IsSuccess()) {
            nn::fs::GetFileSize(&current, probe);
            nn::fs::CloseFile(probe);
        }
        if (current != long(size) && !check(nn::fs::DeleteFile(path), "delete old file")) return false;
    }
    if (!entryType(path, &type) && !check(nn::fs::CreateFile(path, size), "create file")) return false;

    nn::fs::FileHandle handle;
    if (!check(nn::fs::OpenFile(&handle, path, nn::fs::OpenMode_Write), "open for writing")) return false;
    bool ok = check(
        nn::fs::WriteFile(
            handle, 0, data, size, nn::fs::WriteOption::CreateOption(nn::fs::WriteOptionFlag_Flush)
        ),
        "write"
    );
    nn::fs::CloseFile(handle);
    // Only a commit makes it permanent. It fails (and nothing is committed) while the game has a save file
    // open.
    return ok && check(nn::fs::CommitSaveData(cMount), "commit");
}

// --- whichever storage is in use

const char* whereName() {
    return sWhere == Where::Sd ? "the SD card" : "the game's save data";
}

bool readSettings(Settings* out) {
    return sWhere == Where::Sd ? sdReadFile(cSdSettings, out, sizeof(Settings)) :
                                 saveRead(cSaveSettings, out, sizeof(Settings));
}

bool writeSettings(const Settings& settings) {
    return sWhere == Where::Sd ? sdWriteFile(cSdSettings, &settings, sizeof(Settings)) :
                                 saveWrite(cSaveSettings, &settings, sizeof(Settings));
}

bool readTeleports(TpState* out) {
    return sWhere == Where::Sd ? sdReadFile(cSdTeleports, out, cTeleportSize) :
                                 saveRead(cSaveTeleports, out, cTeleportSize);
}

bool writeTeleports(const TpState* states) {
    return sWhere == Where::Sd ? sdWriteFile(cSdTeleports, states, cTeleportSize) :
                                 saveWrite(cSaveTeleports, states, cTeleportSize);
}

bool usable(const Settings& loaded, const Settings& live, const char* from) {
    if (strncmp(loaded.Version, live.Version, sizeof(loaded.Version)) == 0) return true;
    logf("[settings] %s: saved by BTT %.8s, this is %.8s: not used", from, loaded.Version, live.Version);
    return false;
}

void loadSettings(Settings* live) {
    Settings loaded;
    if (readSettings(&loaded)) {
        if (usable(loaded, *live, whereName())) {
            *live = loaded;
            logf("[settings] loaded from %s", whereName());
        }
        return;
    }
    // nothing on the SD card yet: copy what an earlier build kept in the save data
    if (sWhere == Where::Sd && saveMounted() && saveRead(cSaveSettings, &loaded, sizeof(Settings)) &&
        usable(loaded, *live, "the save data copy")) {
        *live = loaded;
        if (writeSettings(loaded)) logLine("[settings] copied from the game's save data to the SD card");
        return;
    }
    logf("[settings] none on %s yet: using defaults", whereName());
}

void loadTeleports(bool verbose) {
    btt::Menu* menu = btt::Menu::instance();
    if (!menu) return;
    static_assert(sizeof(menu->tpStates) == cTeleportSize);
    TpState loaded[8];
    if (readTeleports(loaded)) {
        for (int i = 0; i < 8; i++)
            menu->tpStates[i] = loaded[i];
        logf("[settings] teleports loaded from %s", whereName());
    } else if (sWhere == Where::Sd && saveMounted() && saveRead(cSaveTeleports, loaded, cTeleportSize)) {
        for (int i = 0; i < 8; i++)
            menu->tpStates[i] = loaded[i];
        if (writeTeleports(loaded))
            logLine("[settings] teleports copied from the game's save data to the SD card");
    } else if (verbose) {
        logLine("[settings] no saved teleports");
    }
}

} // namespace

const char* settingsLocation() {
    return sLocation;
}

void requestTeleportStore() {
    __atomic_store_n(&sTeleportRequest, 1u, __ATOMIC_RELEASE);
}

void requestTeleportLoad() {
    __atomic_store_n(&sTeleportRequest, 2u, __ATOMIC_RELEASE);
}

void settingsStoreTick() {
    Settings* live = SettingsMgr::getSettings();
    if (!live || sState == State::Off) return;
    sFrame++;

    if (sState == State::WaitForStorage) {
        if (sFrame % 30 != 0) return;
        const SdState sd = sdState();
        if (sd == SdState::Pending) return; // the SD card thread is still opening it (at boot: a moment)
        if (sd == SdState::Ready) {
            // the SD card; wait a little for the save to mount too, for a one-time copy of older settings
            if (!saveMounted() && sFrame < cSaveMountWait) return;
            sWhere = Where::Sd;
            snprintf(sLocation, sizeof(sLocation), "SD card (sdmc:/BTT-Studio)");
        } else {
            if (!saveMounted()) return; // no SD card: the save data, once the game has mounted it
            sWhere = Where::Save;
            snprintf(sLocation, sizeof(sLocation), "game save data (SD card: %s)", sdStatus());
        }
        logf("[settings] kept on %s", whereName());
        loadSettings(live);
        loadTeleports(false);
        sStored = *live;
        sLastSeen = *live;
        sState = State::Ready;
        return;
    }

    if (u32 request = __atomic_exchange_n(&sTeleportRequest, 0, __ATOMIC_ACQ_REL)) {
        if (request == 1 && btt::Menu::instance()) {
            if (writeTeleports(btt::Menu::instance()->tpStates))
                logf("[settings] teleports saved to %s", whereName());
        } else if (request == 2) {
            loadTeleports(true);
        }
    }

    if (memcmp(live, &sLastSeen, sizeof(Settings)) != 0) { // still being changed: wait until it settles
        sLastSeen = *live;
        sSettledFrames = 0;
        return;
    }
    if (memcmp(live, &sStored, sizeof(Settings)) == 0 || ++sSettledFrames < cSettleFrames ||
        sFrame < sRetryAt)
        return;

    const Settings snapshot = *live;
    if (writeSettings(snapshot)) {
        sStored = snapshot;
        sFailures = 0;
        logf("[settings] saved to %s", whereName());
    } else if (++sFailures >= cMaxFailures) {
        sState = State::Off;
        logf("[settings] %d failed writes: not saving settings this session", sFailures);
    } else {
        sRetryAt = sFrame + cRetryFrames;
    }
}

} // namespace btt::s2
