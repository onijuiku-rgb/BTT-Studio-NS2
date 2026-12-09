cmake_minimum_required(VERSION 3.16)

set(CMAKE_TOOLCHAIN_FILE "${CMAKE_SOURCE_DIR}/sys/cmake/toolchain.cmake")
project(BTT-Studio VERSION 1.0 LANGUAGES ASM C CXX)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(config/config.cmake)

file(GLOB_RECURSE SOURCES_ASM ${PROJECT_SOURCE_DIR}/src/*.S)
file(GLOB_RECURSE SOURCES_C ${PROJECT_SOURCE_DIR}/src/*.c)
file(GLOB_RECURSE SOURCES_CXX ${PROJECT_SOURCE_DIR}/src/*.cpp)
set(SOURCES ${SOURCES_ASM} ${SOURCES_C} ${SOURCES_CXX})

if (PLATFORM_SWITCH2)
    # SMO 1.4.1's main is stripped, so none of the 1.0.0 game functions BTT calls can be resolved yet, and sail aborts
    # the module at boot on any import it cannot resolve. Until those functions have 1.4.1 addresses in syms/
    # (@smo:141 blocks), the parts of BTT that only exist to call into the game are left out of the build, and the
    # shared code compiles its game calls out with BTT_GAME_FEATURES=0. A feature whose symbols are all mapped gets its
    # own BTT_FEATURE_<NAME>=1 and comes back. tools/s2/check_imports.py verifies the result.
    list(FILTER SOURCES EXCLUDE REGEX "/src/helpers/(saveFileHelper|fsHelper)\\.cpp$")
    set(BTT_GAME_FEATURES 0)

    # Dear ImGui is built here: the Switch 2 renderer lives in src/s2 instead of Hakkun's ImGui addon.
    list(APPEND SOURCES
        ${PROJECT_SOURCE_DIR}/lib/imgui/imgui.cpp
        ${PROJECT_SOURCE_DIR}/lib/imgui/imgui_draw.cpp
        ${PROJECT_SOURCE_DIR}/lib/imgui/imgui_tables.cpp
        ${PROJECT_SOURCE_DIR}/lib/imgui/imgui_widgets.cpp
    )
else()
    list(FILTER SOURCES EXCLUDE REGEX "/src/s2/")
    set(BTT_GAME_FEATURES 1)
endif()

add_executable(${PROJECT_NAME} ${SOURCES})

target_include_directories(${PROJECT_NAME} PRIVATE lib)
target_include_directories(${PROJECT_NAME} PRIVATE lib/imgui)
target_include_directories(${PROJECT_NAME} PRIVATE lib/custom)
target_include_directories(${PROJECT_NAME} PRIVATE lib/OdysseyHeaders)
target_include_directories(${PROJECT_NAME} PRIVATE .)

file(GLOB LIBS_OH LIST_DIRECTORIES true lib/OdysseyHeaders/*)
file(GLOB LIBS_CUST LIST_DIRECTORIES true lib/custom/*)
target_include_directories(${PROJECT_NAME} PRIVATE ${LIBS_OH} ${LIBS_CUST})

target_compile_definitions(${PROJECT_NAME} PRIVATE BTT_GAME_FEATURES=${BTT_GAME_FEATURES})
# Features ported to SMO 1.4.1 (their symbols have @smo:141 addresses). Always on for Switch 1.
target_compile_definitions(${PROJECT_NAME} PRIVATE
    BTT_FEATURE_WARP=1 # stage/scenario warp: getGameSystem, ChangeStageInfo(...), GameDataHolder::changeNextStage
    BTT_FEATURE_HOTKEYS=1 # hotkeys (except warp to last checkpoint): player getters, GameDataFunction coins/health,
                          # isPlayerDeadStatus, returnPrevStage, NerveKeeper::getCurrentNerve
    BTT_FEATURE_OPTIONS=1 # options page, wiggler pattern, pipe maze override, timer auto-split events:
                          # src/settings/SettingsHooks.cpp + TimerHooks.cpp
    BTT_FEATURE_BOOT=1    # custom boot screen (src/customBoot, romfs/LayoutData/SpeedbootLoad.szs)
    BTT_FEATURE_PLAYER=1  # teleport, warp to last checkpoint, outfit, Remove Cappy, reload scene at position,
                          # info window (Switch 2: carried out / sampled on the game thread)
)

option(BTT_S2_UDPLOG "Switch 2: send the log to a PC over UDP (uses the network)" ON)
option(BTT_S2_OVERLAY "Switch 2: the NVN/ImGui overlay hooks (bisect switch)" ON)
option(BTT_S2_GAMEHOOKS "Switch 2: the game hooks - options, timer, sequence update, input (bisect switch)" ON)
option(BTT_S2_MOUSE "Switch 2: mouse support - InitializeMouse, Joy-Con mouse (bisect switch)" ON)
option(BTT_S2_DRAW "Switch 2: the overlay's GPU work (bisect switch)" ON)
option(BTT_S2_OVERLAYINIT "Switch 2: the overlay creates its GPU objects / ImGui (bisect switch)" ON)
option(BTT_S2_FRAME "Switch 2: the overlay's per-frame work - input, menu, ImGui (bisect switch)" ON)
option(BTT_S2_WRAP "Switch 2: wrap the game's NVN functions (bisect switch)" ON)

if (PLATFORM_SWITCH2)
    foreach(opt BTT_S2_UDPLOG BTT_S2_OVERLAY BTT_S2_GAMEHOOKS BTT_S2_MOUSE BTT_S2_DRAW BTT_S2_OVERLAYINIT BTT_S2_FRAME
            BTT_S2_WRAP)
        if (${opt})
            target_compile_definitions(${PROJECT_NAME} PRIVATE ${opt}=1)
        else()
            target_compile_definitions(${PROJECT_NAME} PRIVATE ${opt}=0)
        endif()
    endforeach()
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        IMGUI_DISABLE_FILE_FUNCTIONS
        IMGUI_DISABLE_TTY_FUNCTIONS
        IMGUI_DISABLE_TIME_FUNCTIONS # time()/localtime_r() would link musl internals that need its own malloc
        IMGUI_USER_CONFIG="${PROJECT_SOURCE_DIR}/src/s2/ImGuiConfig.h"
    )
endif()

include(sys/cmake/module.cmake)
include(sys/cmake/deploy.cmake)
include(sys/cmake/sail.cmake)
usesail(${PROJECT_NAME})

if(DEBUG)
    target_compile_definitions(${PROJECT_NAME} PRIVATE BTTDEBUG)
endif()
