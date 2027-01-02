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

# Linux (and the Steam Deck): its own build, cmake/Linux.cmake.
if(NOT WIN32)
    include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/Linux.cmake)
    return()
endif()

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

# Debug info for the toolkit's libraries too (they are built without it), so
# a crash report or RECOMP_PROFILE names the toolkit function, not the nearest
# exported symbol. Code generation is unchanged.
if(MSVC)
    foreach(_lib xbox_kernel xbox_d3d8 xbox_dsound xbox_input xbox_usb xbox_apu xbox_nv2a xbox_video)
        if(TARGET ${_lib})
            target_compile_options(${_lib} PRIVATE $<$<CONFIG:Release>:/Zi>)
        endif()
    endforeach()
endif()

# Diagnostic: count the toolkit's getenv() calls by call site and list the
# busiest with RECOMP_PROFILE's report (src/am_getenv_probe.h).
option(AM_GETENV_PROBE "Count toolkit getenv calls by call site (diagnostic)" OFF)
if(AM_GETENV_PROBE AND MSVC)
    foreach(_lib xbox_kernel xbox_d3d8 xbox_dsound xbox_input xbox_usb xbox_apu xbox_nv2a xbox_video)
        if(TARGET ${_lib})
            target_compile_options(${_lib} PRIVATE "/FI${CMAKE_CURRENT_SOURCE_DIR}/src/am_getenv_probe.h")
        endif()
    endforeach()
endif()

# Generated code (scripts/regen.ps1). CONFIGURE_DEPENDS so a regen that adds
# or removes chunks is picked up without a manual re-configure.
file(GLOB RECOMP_GEN_SOURCES CONFIGURE_DEPENDS "src/recomp/gen/*.c")
if(NOT RECOMP_GEN_SOURCES)
    message(FATAL_ERROR "src/recomp/gen/ is empty. Run .\\scripts\\regen.ps1 first.")
endif()

set(GAME_SOURCES
    src/main.c              # host entry: config, env defaults, VEH, boots the guest
    src/recomp_manual.c     # runtime glue overrides (cli/sti as IRQL, unimpl trap)
    src/am_account.c        # Insignia account recovery through the game's own XOnline (AM_ACCT)
    src/am_overrides.c      # native replacements for generated functions (CRT sqrt)
    src/am_lan.c                # System Link: LAN races through the game's Xbox Live mode (AM_SYSLINK)
    src/am_netmenu.c            # its menu: the network level under Xbox Live
    src/d3d11_backend.c     # GPU render back end (AM_D3D11=1, the default); Hor+ (AM_ASPECT)
    src/am_vsh_hlsl.c       # NV2A vertex programs to HLSL (GPU vertex path in d3d11_backend.c)
    src/am_autosave.c       # unsaved progress, auto-save (AM_AUTOSAVE, wrappers in am_overrides.c)
    src/am_typing.c         # a real keyboard for the on-screen one (wrappers in am_overrides.c)
    src/am_hud.c            # race HUD at the edges of a wide screen (wrappers in am_overrides.c)
    src/am_ps2handling.c    # the Japanese PS2 handling (AM_HANDLING, wrappers in am_overrides.c)
    src/am_profiler.c       # RECOMP_PROFILE=1 sampling profiler
    src/am_smaa.c           # AM_AA=smaa: SMAA on the presented frame (external/smaa)
    src/am_prompts.c        # button symbols of the controller or keyboard in use (AM_PROMPTS)
    src/am_triggers.c       # a controller's triggers as analog accelerator and brake (AM_TRIGGERS)
    src/am_gyro.c           # steering by tilting the controller or the device (AM_GYRO)
    src/am_wheel.c          # racing wheels: steering, pedals, shifter, force feedback
    src/am_music.c          # custom music: the player's songs in place of the game's (music folder)
    src/am_music_dec.c      # its decoders (external/dr_libs, external/stb)
    src/am_music_title.c    # the player's song names on the select BGM screen
    src/am_overlay.c        # Esc and F1 menus over the game, keyboard play
    src/am_menu.c           # the settings pages (shared with Config.exe)
    src/am_texjob.c         # the TEXTURES page's download (am_texture_download.exe)
    src/am_ui.c             # drawing in the game's menu style (shared with Config.exe)
    src/am_config.c         # settings and key bindings in automodellista.ini (shared)
    src/am_lang.c           # the menus' text in the picked language (shared)
    src/am_lang_game.c      # the game's text in Portuguese (tools/lang/pt-BR.json)
    src/am_texdump.c        # AM_TEX_DUMP: every texture as a PNG, for a hi-res pack
    src/am_texpack.c        # hi-res texture packs (textures next to the exe)
    src/am_border.c         # pictures in the black spaces beside the game (borders next to the exe)
    src/linux/am_stb.c      # their PNG and JPG reader (stb_image)
)

# external/smaa/SMAA.hlsl as a C array (am_smaa.c compiles it at run time),
# remade when the file changes.
set(AM_SMAA_HLSL ${CMAKE_CURRENT_SOURCE_DIR}/external/smaa/SMAA.hlsl)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${AM_SMAA_HLSL})
file(READ ${AM_SMAA_HLSL} _smaa_hex HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _smaa_hex "${_smaa_hex}")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/generated/smaa_hlsl.h
    "/* Generated by CMakeLists.txt from external/smaa/SMAA.hlsl. */\nstatic const char s_smaa_hlsl[] = { ${_smaa_hex} 0 };\n")
if(WIN32)
    list(APPEND GAME_SOURCES src/app.rc)
endif()

add_executable(${PROJECT_NAME} WIN32 ${GAME_SOURCES} ${RECOMP_GEN_SOURCES})

target_link_libraries(${PROJECT_NAME} PRIVATE xboxrecomp)
target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/recomp
    ${XBOXRECOMP_DIR}/include
    ${CMAKE_CURRENT_BINARY_DIR}/generated
)

# Fallback game folder when there is no automodellista.ini and no game\ next
# to the .exe: this checkout's game_files/ (the extracted disc).
if(AM_GETENV_PROBE)
    target_compile_definitions(${PROJECT_NAME} PRIVATE AM_GETENV_PROBE)
endif()

# Diagnostic: count every direct call by target (src/am_callprof.c), for a
# separate build tree: cmake -B build-prof -DAM_CALL_PROFILE=ON.
option(AM_CALL_PROFILE "Count every direct call by target (diagnostic)" OFF)
if(AM_CALL_PROFILE)
    target_sources(${PROJECT_NAME} PRIVATE src/am_callprof.c)
    target_compile_definitions(${PROJECT_NAME} PRIVATE RECOMP_CALL_PROFILE)
endif()

# Diagnostic: a build for a player whose wheel has no force feedback
# (src/am_wheel_diag.c, and AM_WHEEL_DEBUG in am_wheel.c).
option(AM_WHEEL_DEBUG "Wheel diagnostics in the log, F8/F9 force tests (diagnostic)" OFF)
if(AM_WHEEL_DEBUG AND WIN32 AND AM_INPUT_SDL3)
    target_sources(${PROJECT_NAME} PRIVATE src/am_wheel_diag.c)
    target_link_libraries(${PROJECT_NAME} PRIVATE dinput8 advapi32)
    set_source_files_properties(src/am_wheel.c src/main.c PROPERTIES COMPILE_DEFINITIONS AM_WHEEL_DEBUG=1)
endif()
target_compile_definitions(${PROJECT_NAME} PRIVATE
    AM_GAME_DIR="${CMAKE_CURRENT_SOURCE_DIR}/game_files")

target_link_libraries(${PROJECT_NAME} PRIVATE
    d3d11 dxgi dxguid d3dcompiler
    winmm dbghelp windowscodecs ole32
)

if(AM_INPUT_SDL3)
    target_compile_definitions(${PROJECT_NAME} PRIVATE AM_INPUT_SDL3=1)   # am_overlay.c reads the pad there
    target_link_libraries(${PROJECT_NAME} PRIVATE SDL3::SDL3-shared)       # am_wheel.c: wheels, force feedback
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
        $<$<CONFIG:Release>:/DEBUG /OPT:REF /OPT:NOICF>)   # PDB: crash + profiler symbols (NOICF: no folded functions, so profiles name the right one)
    target_compile_options(${PROJECT_NAME} PRIVATE /bigobj
        $<$<CONFIG:Release>:/Zi>)
    # Run from the repo root (scripts/run.ps1 does) so relative paths resolve.
    set_property(TARGET ${PROJECT_NAME} PROPERTY VS_DEBUGGER_WORKING_DIRECTORY
        ${CMAKE_CURRENT_SOURCE_DIR})
endif()

# ── Config.exe ───────────────────────────────────────────────────────
# The in-game F1 menu's pages (VIDEO, CONTROLS) in a window of their own,
# for setting things up before starting the game; same automodellista.ini.
add_executable(am_config WIN32 src/config_main.c src/am_menu.c src/am_texjob.c src/am_ui.c src/am_config.c src/am_lang.c src/config.rc)
set_target_properties(am_config PROPERTIES OUTPUT_NAME "Config")
target_include_directories(am_config PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(am_config PRIVATE user32 gdi32)

# ── am_import.exe ──────────────────────────────────────────────────────
# Copies the game's files from the player's disc image or folder into game\,
# checking each against tools/installer/manifest.h (Setup and RecompLauncher's
# setup step run it; --prepare is the windowless RecompLauncher mode).
add_executable(am_import tools/installer/am_import.c tools/installer/am_import.rc)
target_include_directories(am_import PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(am_import PRIVATE bcrypt shell32 comdlg32 ole32)
if(MSVC)
    target_compile_definitions(am_import PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
endif()

# ── am_texture_download.exe ────────────────────────────────────────────
# The hi-res texture pack's download helper: Setup runs it from its temp folder
# (resumable, every part checked against its pinned size and SHA-256). It also
# ships beside the game, where Config's TEXTURES page runs it with --install to
# download, unpack and install the pack (tools/installer/texture_unpack.c; the
# LZMA SDK's decoder, external/lzma, public domain; after Halo 2 Recomp's).
set(LZMA_DIR ${CMAKE_CURRENT_SOURCE_DIR}/external/lzma)
add_executable(am_texture_download tools/installer/texture_download.c tools/installer/texture_unpack.c
    ${LZMA_DIR}/7zArcIn.c ${LZMA_DIR}/7zBuf.c ${LZMA_DIR}/7zCrc.c ${LZMA_DIR}/7zCrcOpt.c ${LZMA_DIR}/7zDec.c
    ${LZMA_DIR}/7zStream.c ${LZMA_DIR}/7zAlloc.c ${LZMA_DIR}/7zFile.c ${LZMA_DIR}/LzmaDec.c ${LZMA_DIR}/Lzma2Dec.c
    ${LZMA_DIR}/CpuArch.c ${LZMA_DIR}/Bcj2.c ${LZMA_DIR}/Bra.c ${LZMA_DIR}/Bra86.c ${LZMA_DIR}/BraIA64.c
    ${LZMA_DIR}/Delta.c tools/installer/texture_download.rc)
target_include_directories(am_texture_download PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${LZMA_DIR}
    ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_compile_definitions(am_texture_download PRIVATE Z7_NO_METHODS_FILTERS)
target_link_libraries(am_texture_download PRIVATE winhttp bcrypt shell32)
if(MSVC)
    target_compile_definitions(am_texture_download PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# The texture pack this build installs, from tools/installer/texture_payload.iss (written by build_texture_pack.py),
# as generated/texture_payload.h for --install: every part's URL, SHA-256 and size, and the update's.
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/tools/installer/texture_payload.iss _tp_lines REGEX "^#define ")
foreach(_tp_line IN LISTS _tp_lines)
    if(_tp_line MATCHES "^#define ([A-Za-z0-9]+) (.*)$")
        set(_TP_${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
    endif()
endforeach()
set(_tp_urls "")
set(_tp_shas "")
set(_tp_bytes "")
foreach(_i RANGE 1 ${_TP_TexturePartCount})
    string(APPEND _tp_urls "L${_TP_TextureURL${_i}}, ")
    string(APPEND _tp_shas "L${_TP_TextureSHA256${_i}}, ")
    string(APPEND _tp_bytes "${_TP_TextureBytes${_i}}ull, ")
endforeach()
foreach(_v TextureOlderManifests TexturePatchURL TexturePatchSHA256 TextureBaseManifestSHA256)
    if(NOT DEFINED _TP_${_v})
        set(_TP_${_v} "\"\"")
    endif()
endforeach()
foreach(_v TexturePatchBytes TexturePatchExtractedBytes TexturePatchFileCount)
    if(NOT DEFINED _TP_${_v})
        set(_TP_${_v} 0)
    endif()
endforeach()
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/generated/texture_payload.h.new
"/* Generated by CMakeLists.txt from tools/installer/texture_payload.iss; do not edit. */
#pragma once
#define TP_PARTS ${_TP_TexturePartCount}
static const wchar_t *const TP_URLS[TP_PARTS] = { ${_tp_urls}};
static const wchar_t *const TP_SHAS[TP_PARTS] = { ${_tp_shas}};
static const unsigned long long TP_BYTES[TP_PARTS] = { ${_tp_bytes}};
#define TP_DOWNLOAD_BYTES ${_TP_TextureDownloadBytes}ull
#define TP_EXTRACTED_BYTES ${_TP_TextureExtractedBytes}ull
#define TP_FILE_COUNT ${_TP_TextureFileCount}u
#define TP_MANIFEST_SHA256 L${_TP_TextureManifestSHA256}
#define TP_OLDER_MANIFESTS L${_TP_TextureOlderManifests}
#define TP_VERSION ${_TP_TextureVersion}
#define TP_PATCH_URL L${_TP_TexturePatchURL}
#define TP_PATCH_SHA256 L${_TP_TexturePatchSHA256}
#define TP_PATCH_BYTES ${_TP_TexturePatchBytes}ull
#define TP_PATCH_EXTRACTED_BYTES ${_TP_TexturePatchExtractedBytes}ull
#define TP_PATCH_FILE_COUNT ${_TP_TexturePatchFileCount}u
#define TP_BASE_MANIFEST_SHA256 L${_TP_TextureBaseManifestSHA256}
")
configure_file(${CMAKE_CURRENT_BINARY_DIR}/generated/texture_payload.h.new
               ${CMAKE_CURRENT_BINARY_DIR}/generated/texture_payload.h COPYONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/installer/texture_payload.iss)

# ── Setup Insignia.exe ─────────────────────────────────────────────────
# Puts the player's own console identity (EEPROM, hard-drive key, verified
# with their BIOS) and Xbox Live account (from a drive dump or xemu drive)
# into SaveData\ for Xbox Live on Insignia. Adapted from Halo2-Insig's.
add_executable(setup_insignia WIN32
    tools/insignia_setup/insignia_setup.c
    src/am_ui.c                 # the game's menu look, as Config.exe
    tools/insignia_setup/setup.rc)
target_include_directories(setup_insignia PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
set_target_properties(setup_insignia PROPERTIES OUTPUT_NAME "Setup Insignia")
target_link_libraries(setup_insignia PRIVATE comdlg32 comctl32 bcrypt user32 gdi32)
if(MSVC)
    target_compile_definitions(setup_insignia PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
