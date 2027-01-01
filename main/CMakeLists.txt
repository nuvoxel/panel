# FillaPanel — the panel core plus exactly one machine adapter (Kconfig "Machine").
# A new adapter adds an elseif() here and a choice entry in Kconfig.projbuild.
if(CONFIG_FILLA_PANEL_ADAPTER_MAKERA_Z1)
  set(ADAPTER_SRCS
    "adapters/makera_z1/z1_adapter.c" "adapters/makera_z1/z1_frame.c"
    "adapters/makera_z1/z1_status.c"  "adapters/makera_z1/z1_bridge.c"
    "adapters/makera_z1/z1_discovery.c" "adapters/makera_z1/z1_policy.c" "adapters/makera_z1/z1_diag.c" "adapters/makera_z1/z1_camera.c"
    "adapters/makera_z1/link.c" "adapters/makera_z1/link_usb.c"   "adapters/makera_z1/link_tcp.c")
  set(ADAPTER_DIRS "adapters/makera_z1")
endif()

if(CONFIG_FILLA_PANEL_SHELF)
  set(SHELF_SRCS "shelf/shelf_core.c" "shelf/shelf_bus.c" "shelf/shelf_cloud.c" "shelf/shelf_leds.c" "shelf/shelf_ui.c" "shelf/shelf_api.c" "shelf/shelf_print.c" "shelf/shelf_logo.c" "shelf/shelf_tags.c" "shelf/tag_link.c" "shelf/tag_item.c" "shelf/tag_test.c"
    "../bay/common/shelf_proto.c" "../bay/common/slot_map.c" "../bay/common/slot_sense.c" "../bay/common/swd.c")
  set(SHELF_DIRS "shelf" "../bay/common")
  set(SHELF_BIN "shelf/bay.bin")          # the bay boards' firmware, made by ../bay/build.sh
endif()

if(CONFIG_ESP_HOSTED_ENABLED)
  set(C6_BIN "c6/network_adapter.z")      # the C6's firmware, made by ../tools/build-c6.sh
endif()

idf_component_register(
    SRCS "main.c" "bsp_ws43.c" "eth.c" "halo.c" "ui.c" "gateway.c" "spoolman.c" "spoolman_rules.c" "zebra_hs.c" "lp.c" "gw_bambu.c" "bambu_status.c" "bambu_slot.c" "ruida_proto.c" "prusa_status.c" "flashforge_status.c" "http_once.c" "gw_sdcp.c" "sdcp_proto.c" "ui_demo.c" "nuvoxel_logo.c" "fp_icons.c"
         "fonts/mmk_roboto.c" "fonts/mmk_lucide.c"
         "panel_model.c" "gcode_scan.c" "fiq_report.c"
         "panel_id.c" "usb_port.c" "usb_kind.c" "usb_printer.c" "usb_scanner.c" "machine_choice.c" "machine_view.c" "netcfg.c" "prefs.c" "ota.c" "update.c" "webapi.c" "panel_wifi.c" "c6_update.c" "perf.c" "style_same.c" "mdns_lite.c" "console.c" "logbuf.c" "memstat.c" "psram_task.c" "screenshot.c" "crash.c"
         "gamepad.c" "gp_ble.c" "gp_hid.c" "rgp.c"
         ${ADAPTER_SRCS} ${SHELF_SRCS}
    INCLUDE_DIRS "." ${ADAPTER_DIRS} ${SHELF_DIRS}
    EMBED_FILES ${SHELF_BIN} ${C6_BIN}
    # Bambu Lab's CAs (from ha-bambulab; BBL CA matches what the H2D presents)
    EMBED_TXTFILES "certs/bambu_ca.pem"
    REQUIRES nvs_flash esp_netif esp_event lwip esp_timer esp_eth
             esp_driver_gpio esp_driver_i2c esp_driver_twai esp_driver_ledc esp_driver_ppa esp_mm esp_lcd esp_psram
             usb mqtt json mbedtls nv_update esp_app_format app_update esp_http_server esp_http_client
             console espcoredump esp_partition spi_flash esp_wifi bt esp_hosted lvgl esp_lvgl_port esp_lcd_st7701 esp_lcd_touch esp_lcd_touch_gt911 led_strip)

# crash.c records a panic's pc/ra/stack across the restart (no coredump partition).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
# psram_task.c moves named ESP-IDF tasks' stacks to PSRAM and frees them on delete.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=xTaskCreatePinnedToCore" "-Wl,--wrap=vTaskDelete" "-Wl,--wrap=lv_obj_set_local_style_prop" "-Wl,-u,__wrap_lv_obj_set_local_style_prop")
