set(LINKFLAGS -nodefaultlibs)
set(LLDFLAGS --no-demangle --gc-sections)

set(OPTIMIZE_OPTIONS_DEBUG -O2 -gdwarf-4)
set(OPTIMIZE_OPTIONS_RELEASE -O3 -ffast-math -flto)
set(WARN_OPTIONS -Werror=return-type -Wno-main -Wno-unqualified-std-cast-call -Wno-underlying-cv-qualifier-ignored -Wno-invalid-offsetof -Wno-macro-redefined -Wno-deprecated-declarations)

set(INCLUDES include lib/OdysseyHeaders/agl)
set(DEFINITIONS MATCHING_HACK_NX_CLANG)
set(EXCEPTION_FLAGS -fno-exceptions)

set(ASM_OPTIONS "")
set(C_OPTIONS -ffunction-sections -fdata-sections)
set(CXX_OPTIONS "")
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED TRUE)

set(IS_32_BIT FALSE)
set(TARGET_IS_STATIC FALSE)
set(MODULE_NAME BTT-Studio)
set(USE_SAIL TRUE)

set(TRAMPOLINE_LEVEL 1)
set(BAKE_SYMBOLS FALSE)

# Target: Switch 2, Super Mario Odyssey 1.4.1 (the Switch 2 native build), loaded by kaiHEN.
# Set BTT_SWITCH1 to TRUE for the original Switch 1 build (SMO 1.0.0-1.3.0, Atmosphere, subsdk4) instead.
if (NOT DEFINED BTT_SWITCH1)
    set(BTT_SWITCH1 FALSE)
endif()

if (BTT_SWITCH1)
    set(TITLE_ID 0x0100000000010000)
    set(MODULE_BINARY subsdk4)
    set(SDK_PAST_1900 FALSE)
    set(HAKKUN_ADDONS Nvn ImGui HeapSourceDynamic)
else()
    set(TITLE_ID 0x0400000000010000) # SMO runs as 04... on Switch 2; kaiHEN reads sdmc:/kaihen/contents/0400000000010000/
    # The Switch 2 loader stops at the first missing subsdk slot: SMO has subsdk0 only, so ours must be subsdk1.
    set(MODULE_BINARY subsdk1)
    set(SDK_PAST_1900 TRUE)      # SMO 1.4.1 is built with SDK 20.5.4 (rtld module layout of 19.0+)
    # Hooks are baked into main/sdk at build time (SMO-Switch2/make_hook_main.py), see sys/cmake/apply_config.cmake.
    set(PLATFORM_SWITCH2 TRUE)
    # No Nvn/ImGui addons: Switch 2 draws ImGui through src/s2 (NVN device captured from nvnLoadCProcs, drawn at
    # present, LibHakkun's NVN2 ImGui shader). HeapSourceDynamic only supplies malloc aliases.
    set(HAKKUN_ADDONS HeapSourceDynamic)
endif()
