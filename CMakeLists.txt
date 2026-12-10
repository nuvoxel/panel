# FillaPanel — ESP-IDF firmware for the ws43 + backbox-poe stack (Filla IQ machine-side panel).
#
#   source ~/esp/esp-idf/export.sh
#   idf.py set-target esp32p4 && idf.py build
#
# OFFLINE BY DESIGN. The IDF Component Manager is switched off for this project
# (it would otherwise contact components.espressif.com on every configure), and
# the few third-party components we need are taken from an already-downloaded
# cache on disk instead:
#
#   FILLA_PANEL_COMPONENT_CACHE  (env var or -D) — a directory laid out like an IDF
#   project's managed_components/ (espressif__esp_lvgl_port, lvgl__lvgl, …).
#   Default: the mmkeypad open-source checkout next to this repo,
#   ~/git/mmkeypad-oss/firmware-idf/managed_components — the same versions the
#   keypad ships on this exact hardware (see COMPONENTS.md for the pinned list).
#
# Managed-component directories are named <namespace>__<name>, but other
# components REQUIRE them by their short name. So at configure time we symlink
# each one into the build dir under its short name and hand that directory to
# EXTRA_COMPONENT_DIRS. Nothing outside the build dir is written.
cmake_minimum_required(VERSION 3.16)

set(ENV{IDF_COMPONENT_MANAGER} 0)

if(NOT DEFINED FILLA_PANEL_COMPONENT_CACHE)
    if(DEFINED ENV{FILLA_PANEL_COMPONENT_CACHE})
        set(FILLA_PANEL_COMPONENT_CACHE "$ENV{FILLA_PANEL_COMPONENT_CACHE}")
    else()
        get_filename_component(_home "~" ABSOLUTE)
        set(FILLA_PANEL_COMPONENT_CACHE "${_home}/git/mmkeypad-oss/firmware-idf/managed_components")
    endif()
endif()

# short-name => cache directory name
set(_fp_components
    "lvgl=lvgl__lvgl"
    "esp_lvgl_port=espressif__esp_lvgl_port"
    "esp_lcd_st7701=espressif__esp_lcd_st7701"
    "esp_lcd_touch=espressif__esp_lcd_touch"
    "esp_lcd_touch_gt911=espressif__esp_lcd_touch_gt911"
    "led_strip=espressif__led_strip"
    "cmake_utilities=espressif__cmake_utilities"
    # The panel's own Wi-Fi through the ws43's ESP32-C6 (main/panel_wifi.c).
    "esp_hosted=espressif__esp_hosted"
    "esp_wifi_remote=espressif__esp_wifi_remote"
    "wifi_remote_over_eppp=espressif__wifi_remote_over_eppp"
    "eppp_link=espressif__eppp_link")

set(_fp_links "${CMAKE_BINARY_DIR}/fp_components")
file(MAKE_DIRECTORY "${_fp_links}")
foreach(_pair ${_fp_components})
    string(REPLACE "=" ";" _kv "${_pair}")
    list(GET _kv 0 _short)
    list(GET _kv 1 _dir)
    if(NOT EXISTS "${FILLA_PANEL_COMPONENT_CACHE}/${_dir}/CMakeLists.txt")
        message(FATAL_ERROR
            "filla-panel: component '${_short}' not found at ${FILLA_PANEL_COMPONENT_CACHE}/${_dir}.\n"
            "Set FILLA_PANEL_COMPONENT_CACHE to a managed_components directory that has it "
            "(see COMPONENTS.md). Nothing is downloaded automatically.")
    endif()
    if(NOT EXISTS "${_fp_links}/${_short}")
        file(CREATE_LINK "${FILLA_PANEL_COMPONENT_CACHE}/${_dir}" "${_fp_links}/${_short}" SYMBOLIC)
    endif()
endforeach()
# The shared updater (github.com/nuvoxel/nv-update), from a checkout on disk like
# the components above. NV_UPDATE_DIR (env var or -D) overrides ~/git/nv-update.
if(NOT DEFINED NV_UPDATE_DIR)
    if(DEFINED ENV{NV_UPDATE_DIR})
        set(NV_UPDATE_DIR "$ENV{NV_UPDATE_DIR}")
    else()
        get_filename_component(NV_UPDATE_DIR "~/git/nv-update" ABSOLUTE)
    endif()
endif()
if(NOT EXISTS "${NV_UPDATE_DIR}/include/nv_update.h")
    message(FATAL_ERROR "filla-panel: nv_update not found at ${NV_UPDATE_DIR}. "
        "Clone github.com/nuvoxel/nv-update there or set NV_UPDATE_DIR.")
endif()
if(NOT EXISTS "${_fp_links}/nv_update")
    file(CREATE_LINK "${NV_UPDATE_DIR}" "${_fp_links}/nv_update" SYMBOLIC)
endif()
set(EXTRA_COMPONENT_DIRS "${_fp_links}")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(filla_panel)
