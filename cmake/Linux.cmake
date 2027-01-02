# Auto Modellista Recomp, Linux build (included by CMakeLists.txt).
#
#   scripts/linux/build-deps.sh        (SDL3, when the distribution's is too old)
#   cmake -S . -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release
#   ninja -C build-linux
#
# The game renders through src/d3d11_backend.c on a small Direct3D 11 subset
# implemented on Vulkan (src/vk), presents with SDL3, and reads pads, keys and
# plays sound through the toolkit's SDL3 code.
enable_language(CXX)   # glslang (src/vk)

set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/xboxrecomp" CACHE PATH "xboxrecomp")
if(NOT EXISTS "${XBOXRECOMP_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "xboxrecomp not found. Run: git submodule update --init && scripts/apply-patches.sh")
endif()
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    # clang and gcc fuse a*b+c on ARM by default: one rounding where the Xbox did two. The physics, replays and
    # LAN races must come out as on the PC.
    add_compile_options(-ffp-contract=off)
endif()
if(ANDROID)
    # The Xbox's memory is always mapped at this address, so the game's code has it as a constant: free in every process
    # of 64-bit Android (Java's heap is below 4 GB, programs and libraries far above).
    add_compile_definitions(RECOMP_GUEST_BASE=0x1000000000ull)
    # Instructions in the order small in-order cores like; big ones sort them out themselves.
    add_compile_options(-mtune=cortex-a53)
endif()

# Android, built for how the game really runs (profile-guided): a frame goes through a few hundred of the game's
# thousands of functions, and with a recorded race the compiler puts those side by side and their usual path in a line,
# which small cores with small instruction caches need most. It changes no result.
#   -DAM_PGO=record   a test build that writes files/pgo.profraw in the app's folder every ten seconds (src/android/am_pgo.c)
#   -DAM_PGO=use      (default) with android/automodellista.profdata, where there is one. Made by:
#                     llvm-profdata merge --sparse -o android/automodellista.profdata pgo.profraw
set(AM_PGO use CACHE STRING "record, use or off")
set(AM_PROFDATA ${CMAKE_CURRENT_SOURCE_DIR}/android/automodellista.profdata)
file(GLOB AM_HAVE_PROFDATA CONFIGURE_DEPENDS ${AM_PROFDATA})
if(ANDROID AND AM_PGO STREQUAL "record")
    add_compile_options($<$<COMPILE_LANGUAGE:C>:-fprofile-generate>)
    add_link_options(-fprofile-generate)
elseif(ANDROID AND AM_PGO STREQUAL "use" AND AM_HAVE_PROFDATA)
    file(SHA256 ${AM_PROFDATA} AM_PROFDATA_ID)          # in the options, so that a new recording builds everything again
    add_compile_definitions(AM_PROFDATA_ID="${AM_PROFDATA_ID}")
    add_compile_options($<$<COMPILE_LANGUAGE:C>:-fprofile-use=${AM_PROFDATA}> $<$<COMPILE_LANGUAGE:C>:-Wno-profile-instr-out-of-date>
                        $<$<COMPILE_LANGUAGE:C>:-Wno-profile-instr-unprofiled> $<$<COMPILE_LANGUAGE:C>:-Wno-backend-plugin>)
endif()

find_package(SDL3 REQUIRED CONFIG COMPONENTS SDL3-shared)
set(XBOX_INPUT_SDL3 ON CACHE BOOL "" FORCE)
set(XBOXRECOMP_BUILD_D3D8 OFF CACHE BOOL "" FORCE)
add_subdirectory(${XBOXRECOMP_DIR} ${CMAKE_BINARY_DIR}/xboxrecomp)

if(NOT ANDROID)
    set(AM_PTHREAD pthread)     # part of libc on Android
endif()
option(AM_VULKAN "Render with the Vulkan back end (off: the toolkit's CPU renderer only)" ON)

file(GLOB RECOMP_GEN_SOURCES CONFIGURE_DEPENDS "src/recomp/gen/*.c")
if(NOT RECOMP_GEN_SOURCES)
    message(FATAL_ERROR "src/recomp/gen/ is empty: copy or link the generated code there "
                        "(scripts/regen.ps1 makes it on Windows).")
endif()

# assets/icon-1024.png as a C array: each window's icon (src/linux/am_icon.c).
set(AM_ICON_PNG ${CMAKE_CURRENT_SOURCE_DIR}/assets/icon-1024.png)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${AM_ICON_PNG})
file(READ ${AM_ICON_PNG} _icon_hex HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _icon_hex "${_icon_hex}")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/generated/am_icon_png.h
    "/* Generated from assets/icon-1024.png. */\nstatic const unsigned char s_am_icon_png[] = { ${_icon_hex} };\n")

set(GAME_SOURCES
    src/linux/main_linux.c
    src/linux/am_win32_extra.c
    src/linux/am_linux_stubs.c
    src/linux/am_linux_threads.c
    src/recomp_manual.c
    src/am_overrides.c
    src/am_autosave.c
    src/am_typing.c
    src/am_hud.c
    src/am_ps2handling.c
    src/am_prompts.c
    src/am_triggers.c
    src/am_gyro.c
    src/am_vsh_hlsl.c
    src/am_config.c
    src/am_lang.c
    src/am_lang_game.c
    src/am_netmenu.c
    src/am_lan.c
    src/am_account.c
    src/am_music.c          # custom music (the music folder)
    src/am_music_dec.c
    src/linux/am_wide.c     # the wide-character file functions am_music.c uses
)

if(ANDROID)
    # The game's wait for the graphics chip (0x002093A0) spins on a register until the executor clears it, most of a
    # frame when the frame is done early. am_flush_wait sleeps there instead: the battery.
    foreach(_g ${RECOMP_GEN_SOURCES})
        file(STRINGS ${_g} _hit REGEX "^loc_002093A0: ;")
        if(_hit)
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_g})
            file(READ ${_g} _src)
            string(REPLACE "loc_002093A0: ;" "loc_002093A0: ; { extern void am_flush_wait(void); am_flush_wait(); }" _src "${_src}")
            get_filename_component(_n ${_g} NAME)
            file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/gen/${_n} CONTENT "${_src}" @ONLY)
            list(REMOVE_ITEM RECOMP_GEN_SOURCES ${_g})
            list(APPEND RECOMP_GEN_SOURCES ${CMAKE_CURRENT_BINARY_DIR}/gen/${_n})
            include_directories(${CMAKE_CURRENT_SOURCE_DIR}/src/recomp/gen)
            set(_flush_patched 1)
        endif()
    endforeach()
    if(NOT _flush_patched)
        message(FATAL_ERROR "the graphics wait at 0x002093A0 is not in src/recomp/gen")
    endif()
    # The game's point-in-triangle test (0x00076010) is a seventh of its time in a race: am_point_in_tri does it
    # natively, the generated code what that leaves (am_android.c).
    foreach(_g ${RECOMP_GEN_SOURCES})
        file(STRINGS ${_g} _hit REGEX "^loc_00076010: ;")
        if(_hit)
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_g})
            file(READ ${_g} _src)
            string(REPLACE "loc_00076010: ;" "loc_00076010: ; { extern int am_point_in_tri(uint32_t, uint32_t, int); int _r = am_point_in_tri(MEM32(esp + 4), MEM32(esp + 8), !(g_fp_control_word & 0x300u)); if (_r >= 0) { eax = (uint32_t)_r; esp += 4; return; } }" _src "${_src}")
            get_filename_component(_n ${_g} NAME)
            file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/gen/${_n} CONTENT "${_src}" @ONLY)
            list(REMOVE_ITEM RECOMP_GEN_SOURCES ${_g})
            list(APPEND RECOMP_GEN_SOURCES ${CMAKE_CURRENT_BINARY_DIR}/gen/${_n})
            include_directories(${CMAKE_CURRENT_SOURCE_DIR}/src/recomp/gen)
            set(_tri_patched 1)
        endif()
    endforeach()
    if(NOT _tri_patched)
        message(FATAL_ERROR "the triangle test at 0x00076010 is not in src/recomp/gen")
    endif()
    # SDLActivity loads the game as a library, libmain.so (android/).
    add_library(automodellista_recomp SHARED ${GAME_SOURCES} ${RECOMP_GEN_SOURCES})
    set_target_properties(automodellista_recomp PROPERTIES OUTPUT_NAME main)
    # Calls inside the library go straight to their target, not through its symbol table.
    target_link_options(automodellista_recomp PRIVATE -Wl,-Bsymbolic)
    target_sources(automodellista_recomp PRIVATE src/android/am_android.c src/android/am_touch.c)
    # the setup screen's disc importer
    add_library(amimport SHARED src/android/am_import_jni.c)
    target_include_directories(amimport PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_options(amimport PRIVATE -Wl,-z,max-page-size=16384)
    target_link_options(automodellista_recomp PRIVATE -Wl,-z,max-page-size=16384)
    target_link_libraries(automodellista_recomp PRIVATE android log)
    target_link_options(automodellista_recomp PRIVATE -Wl,--wrap=pthread_create)    # am_android.c, __wrap_pthread_create
    if(AM_PGO STREQUAL "record")
        target_sources(automodellista_recomp PRIVATE src/android/am_pgo.c)
    endif()
else()
    add_executable(automodellista_recomp ${GAME_SOURCES} ${RECOMP_GEN_SOURCES})
endif()
target_include_directories(automodellista_recomp PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/linux/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/recomp
    ${XBOXRECOMP_DIR}/include
    ${XBOXRECOMP_DIR}/src
    ${XBOXRECOMP_DIR}/src/kernel
    ${XBOXRECOMP_DIR}/src/d3d
    ${XBOXRECOMP_DIR}/src/audio
    ${XBOXRECOMP_DIR}/src/input
    ${XBOXRECOMP_DIR}/src/apu
    ${XBOXRECOMP_DIR}/src/nv2a
    ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_compile_definitions(automodellista_recomp PRIVATE
    AM_GAME_DIR="${CMAKE_CURRENT_SOURCE_DIR}/game_files" _GNU_SOURCE)
target_link_libraries(automodellista_recomp PRIVATE xboxrecomp SDL3::SDL3-shared m ${AM_PTHREAD} ${CMAKE_DL_LIBS})
# The generated code is huge and plain: -O2, no warnings from it.
set(AM_GEN_OPTIONS "-w;-fno-strict-aliasing")
if(ANDROID)
    # The guest registers as one thread-local structure (recomp_types.h).
    # No stack checks (the game's stack is its own memory), this library's variables without the detour through its
    # address table.
    list(APPEND AM_GEN_OPTIONS -DRECOMP_REGS_STRUCT=1 -fno-stack-protector -fdirect-access-external-data)
endif()
set_source_files_properties(${RECOMP_GEN_SOURCES} PROPERTIES COMPILE_OPTIONS "${AM_GEN_OPTIONS}")
target_compile_options(automodellista_recomp PRIVATE -fno-strict-aliasing -Wno-unused-parameter
    -include ${CMAKE_CURRENT_SOURCE_DIR}/src/linux/include/am_linux_compat.h)
# Run from wherever it is unpacked: libSDL3.so beside the binary.
set_target_properties(automodellista_recomp PROPERTIES
    BUILD_RPATH "$ORIGIN;${SDL3_DIR}/../.." INSTALL_RPATH "$ORIGIN")

if(AM_VULKAN)
    # external/smaa/SMAA.hlsl as a C array, as on Windows (CMakeLists.txt).
    set(AM_SMAA_HLSL ${CMAKE_CURRENT_SOURCE_DIR}/external/smaa/SMAA.hlsl)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${AM_SMAA_HLSL})
    file(READ ${AM_SMAA_HLSL} _smaa_hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _smaa_hex "${_smaa_hex}")
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/generated/smaa_hlsl.h
        "/* Generated from external/smaa/SMAA.hlsl. */\nstatic const char s_smaa_hlsl[] = { ${_smaa_hex} 0 };\n")
    add_subdirectory(src/vk ${CMAKE_BINARY_DIR}/am_vk)
    target_sources(automodellista_recomp PRIVATE
        src/d3d11_backend.c
        src/am_smaa.c
        src/vk/am_d3d11vk.c
        src/am_overlay.c        # Esc and F1 menus, keyboard play (drawn over the frame here)
        src/am_menu.c
        src/am_texjob.c         # the TEXTURES page's download
        src/am_ui.c
        src/linux/am_gdi.c      # the GDI the menus draw with
        src/am_texpack.c        # hi-res texture packs (PNG through stb_image)
        src/am_texdump.c        # AM_TEX_DUMP (PNG through stb_image_write)
        src/am_border.c         # pictures in the black spaces beside the game
        src/linux/am_stb.c
        src/linux/am_deck_keys.c  # Steam Deck: drops Steam's desktop-layout keys for controller presses
        src/linux/am_icon.c     # the window's icon
        src/am_music_title.c    # the player's song names on the select BGM screen
        src/am_wheel.c          # racing wheels: steering, pedals, shifter, force feedback (SDL3)
        src/linux/am_linux_render_stubs.c)
    target_compile_definitions(automodellista_recomp PRIVATE AM_HAVE_RENDERER AM_INPUT_SDL3)
    target_link_libraries(automodellista_recomp PRIVATE am_vk)
endif()

if(ANDROID)
    return()    # the programs below are desktop ones; the app does their work (android/)
endif()

# ── Config ────────────────────────────────────────────────────────────
# The in-game F1 menu's pages in a window of their own (SDL3), for setting
# things up before starting the game; same automodellista.ini. The Windows
# build's Config.exe is src/config_main.c.
if(AM_VULKAN)
    add_executable(am_config src/linux/config_linux.c src/am_menu.c src/am_texjob.c src/am_ui.c src/am_config.c src/am_lang.c
        src/linux/am_gdi.c src/linux/am_win32_extra.c src/linux/am_deck_keys.c src/linux/am_icon.c)
    set_target_properties(am_config PROPERTIES OUTPUT_NAME "automodellista_config"
        BUILD_RPATH "$ORIGIN;${SDL3_DIR}/../.." INSTALL_RPATH "$ORIGIN")
    target_include_directories(am_config PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/linux/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${XBOXRECOMP_DIR}/include
        ${XBOXRECOMP_DIR}/src
        ${CMAKE_CURRENT_BINARY_DIR}/generated)
    target_compile_definitions(am_config PRIVATE _GNU_SOURCE AM_CONFIG_TOOL)
    target_compile_options(am_config PRIVATE -fno-strict-aliasing -Wno-unused-parameter
        -include ${CMAKE_CURRENT_SOURCE_DIR}/src/linux/include/am_linux_compat.h)
    target_link_libraries(am_config PRIVATE xboxrecomp SDL3::SDL3-shared m pthread)
endif()

# ── am_import ─────────────────────────────────────────────────────────
# Copies the game's files from the player's disc image or folder, each checked
# against tools/installer/manifest.h (the Windows one is am_import.c).
add_executable(am_import tools/installer/am_import_posix.c)
target_include_directories(am_import PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# Setup Insignia: the player's own console identity and Insignia account (the Windows build's
# "Setup Insignia.exe" is tools/insignia_setup/insignia_setup.c).
if(AM_VULKAN)
    add_executable(am_setup_insignia tools/insignia_setup/insignia_setup_linux.c src/am_ui.c
        src/linux/am_gdi.c src/linux/am_win32_extra.c src/linux/am_deck_keys.c src/linux/am_icon.c)
    set_target_properties(am_setup_insignia PROPERTIES OUTPUT_NAME "setup_insignia"
        BUILD_RPATH "$ORIGIN;${SDL3_DIR}/../.." INSTALL_RPATH "$ORIGIN")
    target_include_directories(am_setup_insignia PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src/linux/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${XBOXRECOMP_DIR}/include
        ${XBOXRECOMP_DIR}/src
        ${CMAKE_CURRENT_BINARY_DIR}/generated)
    target_compile_definitions(am_setup_insignia PRIVATE _GNU_SOURCE)
    target_compile_options(am_setup_insignia PRIVATE -fno-strict-aliasing -Wno-unused-parameter
        -include ${CMAKE_CURRENT_SOURCE_DIR}/src/linux/include/am_linux_compat.h)
    target_link_libraries(am_setup_insignia PRIVATE xboxrecomp SDL3::SDL3-shared m pthread)
endif()
