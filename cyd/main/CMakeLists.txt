# The Panel's software (../../main) with its 320x240 layout, the relay's Wi-Fi setup, and this
# board's display.
set(P "../../main")
set(R "../../relay/main")
set(Z "${P}/adapters/makera_z1")
idf_component_register(
    SRCS "cyd_main.c" "bsp_cyd.c" "demo.c"
         "${R}/relay_wifi.c" "${R}/relay_web.c" "${R}/relay_usb.c" "${R}/relay_absent.c"
         "${P}/psram_task.c" "${P}/lp.c" "${P}/gp_ble.c" "${P}/gp_hid.c" "${P}/gamepad.c" "${P}/rgp.c"
         "${P}/ui.c" "nuvoxel_logo_280.c" "${P}/fp_icons.c" "${P}/webapi.c" "${P}/panel_id.c" "${P}/machine_choice.c" "${P}/crash.c" "${P}/logbuf.c" "${P}/memstat.c"
         "${Z}/z1_adapter.c" "${Z}/z1_frame.c" "${Z}/z1_status.c" "${Z}/z1_bridge.c" "${Z}/z1_discovery.c" "${Z}/z1_policy.c" "${Z}/z1_diag.c" "${Z}/z1_camera.c" "${Z}/link.c" "${Z}/link_tcp.c"
         "${P}/machine_view.c" "${P}/screenshot.c" "${P}/prefs.c" "${P}/usb_port.c" "${P}/usb_printer.c" "${P}/c6_update.c" "${P}/style_same.c" "${P}/fonts/mmk_roboto.c" "${P}/fonts/mmk_lucide.c"
         "${P}/improv.c" "${P}/fiq_report.c" "${P}/gateway.c" "${P}/gw_bambu.c" "${P}/bambu_status.c" "${P}/bambu_slot.c" "${P}/ruida_proto.c"
         "${P}/prusa_status.c" "${P}/flashforge_status.c" "${P}/http_once.c" "${P}/gw_sdcp.c" "${P}/sdcp_proto.c"
         "${P}/zebra_hs.c" "${P}/spoolman.c" "${P}/spoolman_rules.c"
         "${P}/panel_model.c" "${P}/gcode_scan.c" "${P}/netcfg.c" "${P}/mdns_lite.c" "${P}/ota.c" "${P}/update.c"
    INCLUDE_DIRS "." "${R}" "${P}" "${Z}"
    EMBED_TXTFILES "${P}/certs/bambu_ca.pem" "${R}/setup.html"
    REQUIRES nvs_flash esp_netif esp_event lwip esp_timer esp_wifi esp_driver_gpio esp_driver_uart esp_driver_usb_serial_jtag
             esp_driver_spi esp_driver_i2c esp_driver_ledc esp_lcd mqtt json mbedtls nv_update lvgl esp_lvgl_port
             esp_app_format app_update esp_http_server esp_http_client bt espcoredump esp_partition spi_flash esp_psram)
target_compile_definitions(${COMPONENT_LIB} PRIVATE RELAY_PRODUCT="Panel")
# Stacks of ESP-IDF's own tasks go to PSRAM too, as on the 4.3 inch Panel (main/psram_task.h).
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=xTaskCreatePinnedToCore" "-Wl,--wrap=vTaskDelete" "-Wl,--wrap=lv_obj_set_local_style_prop" "-Wl,-u,__wrap_lv_obj_set_local_style_prop")
