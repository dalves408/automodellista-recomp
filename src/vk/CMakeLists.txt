# am_vk: the Vulkan renderer's core (Vulkan 1.3 with a 1.1 fallback).
# Vulkan is loaded at run time (volk through SDL3); shaders are HLSL compiled
# to SPIR-V by glslang. Needs the target SDL3::SDL3-shared from the parent.
cmake_minimum_required(VERSION 3.20)
enable_language(CXX)   # glslang

get_filename_component(AM_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

# glslang: the HLSL front end and SPIR-V back end only.
set(ENABLE_HLSL ON CACHE BOOL "" FORCE)
set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
set(ENABLE_SPVREMAPPER OFF CACHE BOOL "" FORCE)
set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
add_subdirectory(${AM_ROOT}/external/glslang ${CMAKE_BINARY_DIR}/glslang EXCLUDE_FROM_ALL)

add_library(am_vk STATIC
    ${CMAKE_CURRENT_LIST_DIR}/am_vk.c
    ${CMAKE_CURRENT_LIST_DIR}/am_vk_shader.c)
target_include_directories(am_vk PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}
    ${AM_ROOT}/external/volk
    ${AM_ROOT}/external/Vulkan-Headers/include
    ${AM_ROOT}/external/glslang)
target_link_libraries(am_vk PUBLIC SDL3::SDL3-shared glslang glslang-default-resource-limits)
if(NOT WIN32)
    target_link_libraries(am_vk PUBLIC ${CMAKE_DL_LIBS})
endif()
if(ANDROID)
    # SPIRV-Tools' optimizer from the NDK's own sources, for old drivers (am_vk_opt.cpp).
    set(_spv ${ANDROID_NDK}/sources/third_party/shaderc/third_party/spirv-tools)
    set(_spv_out ${CMAKE_BINARY_DIR}/spirv-tools)
    set(_spv_libs ${_spv_out}/obj/local/${ANDROID_ABI}/libSPIRV-Tools-opt.a ${_spv_out}/obj/local/${ANDROID_ABI}/libSPIRV-Tools.a)
    list(GET _spv_libs 0 _spv_opt)
    if(NOT EXISTS ${_spv_opt})
        message(STATUS "building SPIRV-Tools from the NDK")
        file(MAKE_DIRECTORY ${_spv_out})
        execute_process(COMMAND ${ANDROID_NDK}/ndk-build -j8 NDK_PROJECT_PATH=${_spv_out} NDK_OUT=${_spv_out}/obj
                NDK_LIBS_OUT=${_spv_out}/libs APP_BUILD_SCRIPT=${_spv}/Android.mk APP_ABI=${ANDROID_ABI}
                APP_PLATFORM=${ANDROID_PLATFORM} APP_STL=c++_static APP_OPTIM=release SPIRV-Tools SPIRV-Tools-opt
            RESULT_VARIABLE _spv_rc OUTPUT_FILE ${_spv_out}/build.log ERROR_FILE ${_spv_out}/build.err)
        if(_spv_rc OR NOT EXISTS ${_spv_opt})
            message(FATAL_ERROR "SPIRV-Tools did not build: ${_spv_out}/build.err")
        endif()
    endif()
    target_sources(am_vk PRIVATE ${CMAKE_CURRENT_LIST_DIR}/am_vk_opt.cpp)
    target_include_directories(am_vk PRIVATE ${_spv}/include)
    target_compile_definitions(am_vk PRIVATE AM_SPV_OPT)
    target_link_libraries(am_vk PUBLIC ${_spv_libs})
endif()
if(MSVC)
    target_compile_options(am_vk PRIVATE /W3)
else()
    target_compile_options(am_vk PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
endif()
