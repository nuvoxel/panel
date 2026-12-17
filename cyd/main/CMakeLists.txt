# The Panel's network side, the relay's setup, and this board's own screen.
set(P "../../main")
set(R "../../relay/main")
idf_component_register(
    SRCS "cyd_main.c" "bsp_cyd.c" "ui_cyd.c" "demo.c" "bt_cyd.c"
         "${R}/relay_wifi.c" "${R}/relay_web.c" "${R}/relay_usb.c" "${R}/relay_absent.c"
         "${P}/psram_task.c" "${P}/lp.c" "${P}/gp_ble.c" "${P}/gp_hid.c"
         "${P}/machine_view.c" "${P}/screenshot.c" "${P}/prefs.c" "${P}/fonts/mmk_roboto.c" "${P}/fonts/mmk_lucide.c"
         "${P}/improv.c" "${P}/fiq_report.c" "${P}/gateway.c" "${P}/gw_bambu.c" "${P}/bambu_status.c" "${P}/bambu_slot.c" "${P}/ruida_proto.c"
         "${P}/prusa_status.c" "${P}/gw_sdcp.c" "${P}/sdcp_proto.c"
         "${P}/zebra_hs.c" "${P}/spoolman.c" "${P}/spoolman_rules.c"
         "${P}/panel_model.c" "${P}/gcode_scan.c" "${P}/netcfg.c" "${P}/mdns_lite.c" "${P}/ota.c" "${P}/update.c"
    INCLUDE_DIRS "." "${R}" "${P}"
    EMBED_TXTFILES "${P}/certs/bambu_ca.pem" "${R}/setup.html"
    REQUIRES nvs_flash esp_netif esp_event lwip esp_timer esp_wifi esp_driver_gpio esp_driver_uart esp_driver_usb_serial_jtag
             esp_driver_spi esp_driver_i2c esp_driver_ledc esp_lcd mqtt json mbedtls nv_update lvgl esp_lvgl_port
             esp_app_format app_update esp_http_server esp_http_client bt espcoredump)
target_compile_definitions(${COMPONENT_LIB} PRIVATE RELAY_PRODUCT="Panel")
# Stacks of ESP-IDF's own tasks go to PSRAM too, as on the 4.3 inch Panel (main/psram_task.h).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=xTaskCreatePinnedToCore" "-Wl,--wrap=vTaskDelete")
