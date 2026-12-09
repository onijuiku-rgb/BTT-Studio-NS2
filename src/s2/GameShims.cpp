// Game functions the Switch 2 build implements itself instead of importing from SMO 1.4.1: trivial ones
// whose 1.4.1 copy was compiled differently enough that finding it costs more than writing it. A local
// definition wins over the sym-db import, so nothing else changes for the callers.

#include "al/Library/Base/StringUtil.h"
#include "al/Library/Player/PlayerHolder.h"
#include "al/Library/Player/PlayerUtil.h"
#include "al/Library/Scene/SceneUtil.h"

#include "game/Scene/StageScene.h"

namespace al {

// 1.0.0 (0x817a08): byte-by-byte compare, true when both strings end together.
bool isEqualString(const char* a, const char* b) {
    while (*a == *b) {
        if (*a == '\0') return true;
        a++;
        b++;
    }
    return false;
}

} // namespace al

namespace rs {

// 1.0.0 (0x4d2d48): al::getPlayerActor(al::getScenePlayerHolder(scene), 0). 1.4.1 compiled it differently,
// but both of its callees are mapped (syms/al/Library/Scene/SceneUtil.sym); al::tryGetPlayerActor is the same
// function there.
al::LiveActor* getPlayerActor(const al::Scene* scene) {
    return al::tryGetPlayerActor(al::getScenePlayerHolder(scene), 0);
}

} // namespace rs
