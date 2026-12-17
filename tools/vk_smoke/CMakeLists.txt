# vk_smoke: checks src/vk on this machine (see vk_smoke.c).
#   Windows: cmake -S tools/vk_smoke -B build-vk && cmake --build build-vk --config Release
#   Linux:   cmake -S tools/vk_smoke -B ~/amr/vk -G Ninja -DCMAKE_PREFIX_PATH=$HOME/amdeps/prefix
cmake_minimum_required(VERSION 3.20)
project(vk_smoke C CXX)
set(CMAKE_C_STANDARD 11)
get_filename_component(AM_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
if(WIN32)
    set(SDL3_DIR "${AM_ROOT}/external/SDL3/cmake" CACHE PATH "SDL3 CMake package folder")
endif()
find_package(SDL3 REQUIRED CONFIG COMPONENTS SDL3-shared)
add_subdirectory(${AM_ROOT}/src/vk ${CMAKE_BINARY_DIR}/am_vk)
add_executable(vk_smoke vk_smoke.c)
target_link_libraries(vk_smoke PRIVATE am_vk)
if(WIN32)
    add_custom_command(TARGET vk_smoke POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:SDL3::SDL3-shared> $<TARGET_FILE_DIR:vk_smoke>)
else()
    set_target_properties(vk_smoke PROPERTIES BUILD_RPATH "${SDL3_DIR}/../..")
endif()
