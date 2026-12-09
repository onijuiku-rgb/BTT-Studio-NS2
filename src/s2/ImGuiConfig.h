#pragma once

// Dear ImGui configuration for the Switch 2 build (IMGUI_USER_CONFIG). Failed asserts are logged over UDP
// instead of stopping the game: there is no debugger or log on screen to show them.

namespace btt::s2 {
void imguiAssertFailed(const char* expr, const char* file, int line);
}

#define IM_ASSERT(_EXPR)                                                                                     \
    do {                                                                                                     \
        if (!(_EXPR)) btt::s2::imguiAssertFailed(#_EXPR, __FILE__, __LINE__);                                \
    } while (0)

#define IMGUI_DEBUG_PRINTF(...) ((void)0)
