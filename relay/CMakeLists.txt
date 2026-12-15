# NuVoxel Relay — the Panel's network side on a plain ESP32-S3, with no screen and no
# machine wired to it. It shares the Panel's sources (../main); see relay/README.md.
cmake_minimum_required(VERSION 3.16)
set(ENV{IDF_COMPONENT_MANAGER} 0)

# The shared updater (github.com/nuvoxel/nv-update), from a checkout on disk as for
# the Panel. NV_UPDATE_DIR (env var or -D) overrides ~/git/nv-update.
if(NOT DEFINED NV_UPDATE_DIR)
    if(DEFINED ENV{NV_UPDATE_DIR})
        set(NV_UPDATE_DIR "$ENV{NV_UPDATE_DIR}")
    else()
        get_filename_component(NV_UPDATE_DIR "~/git/nv-update" ABSOLUTE)
    endif()
endif()
if(NOT EXISTS "${NV_UPDATE_DIR}/include/nv_update.h")
    message(FATAL_ERROR "nuvoxel-relay: nv_update not found at ${NV_UPDATE_DIR}. "
        "Clone github.com/nuvoxel/nv-update there or set NV_UPDATE_DIR.")
endif()
set(_links "${CMAKE_BINARY_DIR}/components")
file(MAKE_DIRECTORY "${_links}")
if(NOT EXISTS "${_links}/nv_update")
    file(CREATE_LINK "${NV_UPDATE_DIR}" "${_links}/nv_update" SYMBOLIC)
endif()
set(EXTRA_COMPONENT_DIRS "${_links}")

# One version for the Panel and the relay: they are released together.
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/../version.txt" PROJECT_VER LIMIT_COUNT 1)
# Configure again when it changes: a kept build folder otherwise keeps the old version.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/../version.txt")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(nuvoxel_relay)
