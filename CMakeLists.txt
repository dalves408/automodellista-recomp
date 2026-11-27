cmake_minimum_required(VERSION 3.20)

# ============================================================================
# Auto Modellista (Xbox, Capcom 2003, title 0x4343000E) - static recompilation
#
# Built on xboxrecomp (external/xboxrecomp, pinned + patches/ applied by
# scripts/apply-patches.ps1). src/recomp/gen/ is produced by scripts/regen.ps1
# from game_files/default.xbe and is never edited by hand.
# ============================================================================

project(automodellista_recomp C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX)

set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/xboxrecomp" CACHE PATH
    "Path to the xboxrecomp toolkit root directory")
if(NOT EXISTS "${XBOXRECOMP_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "xboxrecomp not found at ${XBOXRECOMP_DIR}. Run:\n"
        "  git submodule update --init\n  .\\scripts\\apply-patches.ps1")
endif()
# Controllers through SDL3 (patches/xboxrecomp-sdl3-input.patch): Xbox,
# PlayStation, Switch Pro and other pads, by position (bottom = A). The SDK is
# vendored in external/SDL3 (the official SDL3-devel VC package, x64).
# -DAM_INPUT_SDL3=OFF goes back to the toolkit's XInput.
option(AM_INPUT_SDL3 "Read controllers through SDL3 instead of XInput" ON)
if(AM_INPUT_SDL3)
    set(XBOX_INPUT_SDL3 ON CACHE BOOL "" FORCE)
    set(SDL3_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/SDL3/cmake" CACHE PATH
        "SDL3 CMake package folder")
    # Here, not only in the toolkit's src/input: imported targets are
    # directory-scoped, and the POST_BUILD copy below needs SDL3::SDL3-shared.
    find_package(SDL3 REQUIRED CONFIG COMPONENTS SDL3-shared)
else()
    set(XBOX_INPUT_SDL3 OFF CACHE BOOL "" FORCE)
endif()

add_subdirectory(${XBOXRECOMP_DIR} ${CMAKE_BINARY_DIR}/xboxrecomp)

# Generated code (scripts/regen.ps1). CONFIGURE_DEPENDS so a regen that adds
# or removes chunks is picked up without a manual re-configure.
file(GLOB RECOMP_GEN_SOURCES CONFIGURE_DEPENDS "src/recomp/gen/*.c")
if(NOT RECOMP_GEN_SOURCES)
    message(FATAL_ERROR "src/recomp/gen/ is empty. Run .\\scripts\\regen.ps1 first.")
endif()

set(GAME_SOURCES
    src/main.c              # host entry: config, env defaults, VEH, boots the guest
    src/recomp_manual.c     # runtime glue overrides (cli/sti as IRQL, unimpl trap)
    src/am_overrides.c      # native replacements for generated functions (CRT sqrt)
    src/d3d11_backend.c     # GPU render back end (AM_D3D11=1, the default); Hor+ (AM_ASPECT)
    src/am_hud.c            # race HUD at the edges of a wide screen (wrappers in am_overrides.c)
    src/am_profiler.c       # RECOMP_PROFILE=1 sampling profiler
)
if(WIN32)
    list(APPEND GAME_SOURCES src/app.rc)
endif()

add_executable(${PROJECT_NAME} WIN32 ${GAME_SOURCES} ${RECOMP_GEN_SOURCES})

target_link_libraries(${PROJECT_NAME} PRIVATE xboxrecomp)
target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/recomp
    ${XBOXRECOMP_DIR}/include
)

# Fallback game folder when there is no automodellista.ini and no game\ next
# to the .exe: this checkout's game_files/ (the extracted disc).
target_compile_definitions(${PROJECT_NAME} PRIVATE
    AM_GAME_DIR="${CMAKE_CURRENT_SOURCE_DIR}/game_files")

target_link_libraries(${PROJECT_NAME} PRIVATE
    d3d11 dxgi dxguid d3dcompiler
    winmm dbghelp
)

if(AM_INPUT_SDL3)
    # SDL3.dll beside the exe, or it fails to start (0xC0000135).
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:SDL3::SDL3-shared> $<TARGET_FILE_DIR:${PROJECT_NAME}>
        COMMENT "Copying SDL3.dll next to the exe")
else()
    target_link_libraries(${PROJECT_NAME} PRIVATE
        $<IF:$<BOOL:${MINGW}>,xinput1_4,xinput>)
endif()

if(MSVC)
    target_link_options(${PROJECT_NAME} PRIVATE /LARGEADDRESSAWARE
        $<$<CONFIG:Release>:/DEBUG /OPT:REF /OPT:ICF>)   # PDB: crash + profiler symbols
    target_compile_options(${PROJECT_NAME} PRIVATE /bigobj
        $<$<CONFIG:Release>:/Zi>)
    # Run from the repo root (scripts/run.ps1 does) so relative paths resolve.
    set_property(TARGET ${PROJECT_NAME} PROPERTY VS_DEBUGGER_WORKING_DIRECTORY
        ${CMAKE_CURRENT_SOURCE_DIR})
endif()

# ── Setup Insignia.exe ─────────────────────────────────────────────────
# Puts the player's own console identity (EEPROM, hard-drive key, verified
# with their BIOS) and Xbox Live account (from a drive dump or xemu drive)
# into SaveData\ for Xbox Live on Insignia. Adapted from Halo2-Insig's.
add_executable(setup_insignia WIN32
    tools/insignia_setup/insignia_setup.c
    tools/insignia_setup/setup.rc)
set_target_properties(setup_insignia PROPERTIES OUTPUT_NAME "Setup Insignia")
target_link_libraries(setup_insignia PRIVATE comdlg32 comctl32 bcrypt)
if(MSVC)
    target_compile_definitions(setup_insignia PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
