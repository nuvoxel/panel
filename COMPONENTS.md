# Third-party components (offline build)

The ESP32-S3 CYD Panel (`cyd/`) uses `lvgl`, `esp_lvgl_port` and `esp_lcd_touch` from the
same cache, and ESP-IDF's own ST7789 driver for its screen.

The build does **not** use the IDF Component Manager (it is switched off in
`CMakeLists.txt`) and does not download anything. It links these components from
an existing `managed_components/` cache, by default
`~/git/mmkeypad-oss/firmware-idf/managed_components` (override with
`FILLA_PANEL_COMPONENT_CACHE=/path/to/managed_components`). They are the versions the
mmkeypad ships on the same ws43 hardware.

| Short name | Cache directory | Version | Why |
|---|---|---|---|
| `lvgl` | `lvgl__lvgl` | 9.5.0 | UI |
| `esp_lvgl_port` | `espressif__esp_lvgl_port` | 2.9.0 | LVGL task, DSI display + touch glue |
| `esp_lcd_st7701` | `espressif__esp_lcd_st7701` | 2.0.2~2 | ws43 panel controller (MIPI-DSI) |
| `esp_lcd_touch` | `espressif__esp_lcd_touch` | 1.2.1 | touch base |
| `esp_lcd_touch_gt911` | `espressif__esp_lcd_touch_gt911` | 1.2.1 | ws43 touch controller |
| `led_strip` | `espressif__led_strip` | 2.5.5 | halo ring (RMT) |
| `cmake_utilities` | `espressif__cmake_utilities` | 0.5.3 | needed by `esp_lcd_st7701`'s CMake |
| `esp_hosted` | `espressif__esp_hosted` | 2.12.13 | panel Wi-Fi and the gamepad's Bluetooth through the ws43's ESP32-C6 (SDIO) |
| `esp_wifi_remote` | `espressif__esp_wifi_remote` | 1.6.4 | `esp_wifi_*` API on the P4, forwarded to the C6 |
| `wifi_remote_over_eppp` | `espressif__wifi_remote_over_eppp` | 0.3.3 | dependency of `esp_wifi_remote` (unused transport) |
| `eppp_link` | `espressif__eppp_link` | 1.1.6 | dependency of `wifi_remote_over_eppp` |

Everything else is in ESP-IDF v5.5.5 itself, including the USB Host Library
(`usb`) that the Z1 link is built on and the NimBLE Bluetooth host (`bt`) for the
gamepad, whose controller is the C6 through `esp_hosted` above. No FTDI, CDC-ACM or other class driver is
needed: the Z1 enumerates as a vendor-class bulk device (see `docs/FILLA-PANEL-MAKERA-Z1.md` §1),
and `main/link_usb.c` drives its bulk endpoints directly.

If the cache is ever lost, these exact versions are what to approve for download
(`idf.py add-dependency` with the versions above, then remove the
`IDF_COMPONENT_MANAGER 0` line). Nothing in this table needs downloading today.
