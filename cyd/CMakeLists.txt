# NuVoxel Panel for the ESP32-S3 CYD: the Panel's network side (../main) and the relay's
# setup (../relay/main) on a 2.8 inch touch screen; see cyd/README.md.
cmake_minimum_required(VERSION 3.16)
# Offline by design, as ../CMakeLists.txt: the same components from the same folders.
set(ENV{IDF_COMPONENT_MANAGER} 0)

if(DEFINED ENV{FILLA_PANEL_COMPONENT_CACHE})
    set(_cache "$ENV{FILLA_PANEL_COMPONENT_CACHE}")
else()
    get_filename_component(_cache "~/git/mmkeypad-oss/firmware-idf/managed_components" ABSOLUTE)
endif()
if(DEFINED ENV{NV_UPDATE_DIR})
    set(_nv "$ENV{NV_UPDATE_DIR}")
else()
    get_filename_component(_nv "~/git/nv-update" ABSOLUTE)
endif()
set(_links "${CMAKE_BINARY_DIR}/components")
file(MAKE_DIRECTORY "${_links}")
foreach(_pair "lvgl=${_cache}/lvgl__lvgl" "esp_lvgl_port=${_cache}/espressif__esp_lvgl_port"
              "esp_lcd_touch=${_cache}/espressif__esp_lcd_touch" "nv_update=${_nv}")
    string(REPLACE "=" ";" _kv "${_pair}")
    list(GET _kv 0 _name)
    list(GET _kv 1 _dir)
    if(NOT EXISTS "${_dir}/CMakeLists.txt")
        message(FATAL_ERROR "nuvoxel-panel-cyd: ${_name} not found at ${_dir} (see COMPONENTS.md). Nothing is downloaded automatically.")
    endif()
    if(NOT EXISTS "${_links}/${_name}")
        file(CREATE_LINK "${_dir}" "${_links}/${_name}" SYMBOLIC)
    endif()
endforeach()
set(EXTRA_COMPONENT_DIRS "${_links}")

# One version for every Panel and the relay: they are released together.
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/../version.txt" PROJECT_VER LIMIT_COUNT 1)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/../version.txt")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(nuvoxel_panel_cyd)
