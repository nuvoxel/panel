# The Panel's sources that have nothing to do with its screen, plus this board's own.
set(P "../../main")
# The CrowPanel e-ink screen's pages, fonts and QR codes: plain C (test/host draws them
# too), built only into that image.
set(EINK "")
if(CONFIG_NUVOXEL_RELAY_EINK213)
    set(EINK "eink_gfx.c" "eink_font.c" "eink_ui.c" "qrcodegen.c")
endif()
idf_component_register(
    SRCS "relay_main.c" "relay_wifi.c" "relay_web.c" "relay_usb.c" "relay_absent.c"
         "shelf_label.c" "eink213.c" "eink_keys.c" ${EINK}
         "${P}/improv.c" "${P}/fiq_report.c" "${P}/gateway.c" "${P}/gw_bambu.c" "${P}/bambu_status.c" "${P}/bambu_slot.c" "${P}/ruida_proto.c"
         "${P}/prusa_status.c" "${P}/flashforge_status.c" "${P}/http_once.c" "${P}/gw_sdcp.c" "${P}/sdcp_proto.c"
         "${P}/zebra_hs.c" "${P}/spoolman.c" "${P}/spoolman_rules.c"
         "${P}/panel_model.c" "${P}/gcode_scan.c" "${P}/netcfg.c" "${P}/mdns_lite.c" "${P}/ota.c" "${P}/update.c" "${P}/usb_port.c" "${P}/usb_printer.c"
    INCLUDE_DIRS "." "${P}"
    EMBED_TXTFILES "${P}/certs/bambu_ca.pem" "setup.html"
    REQUIRES nvs_flash esp_netif esp_event lwip esp_timer esp_wifi esp_driver_gpio esp_driver_spi esp_driver_uart esp_driver_usb_serial_jtag mqtt json mbedtls nv_update
             esp_app_format app_update esp_http_server esp_http_client spi_flash esp_psram)
