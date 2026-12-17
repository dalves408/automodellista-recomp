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
if(MSVC)
    target_compile_options(am_vk PRIVATE /W3)
else()
    target_compile_options(am_vk PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
endif()
