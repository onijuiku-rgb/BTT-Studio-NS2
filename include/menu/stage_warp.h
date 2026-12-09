#pragma once

void drawStageWarpWindow();

#if HK_PLATFORM_SWITCH2
class HakoniwaSequence;
// Switch 2: the menu runs on the render thread (at present), so a warp chosen there is only recorded, and
// carried out here from HakoniwaSequence::update on the game thread, where Switch 1 BTT changes stage too.
void runPendingWarp(HakoniwaSequence* sequence);
#endif
const char* getEnglishName(const char* internalName);
