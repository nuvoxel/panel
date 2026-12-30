// FillaPanel — machine-side panel for Filla IQ: shows the running job and the
// tool / filament to load next, bridges the machine onto wired Ethernet, and can
// report to Filla IQ. See docs/FILLA-PANEL.md.
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "memstat.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_eth.h"
#include "nvs_flash.h"
#include "esp_lvgl_port.h"

#include "board.h"
#include "bsp.h"
#include "eth.h"
#include "halo.h"
#include "ui.h"
#include "panel_model.h"
#include "machine_adapter.h"
#include "usb_port.h"
#include "c6_update.h"
#include "fiq_report.h"
#include "ui_demo.h"
#include "panel_id.h"
#include "machine_choice.h"
#include "panel_wifi.h"
#include "netcfg.h"
#include "prefs.h"
#include "mdns_lite.h"
#include "webapi.h"
#include "gamepad.h"
#include "gateway.h"
#include "spoolman.h"
#include "lp.h"
#include "ota.h"
#include "crash.h"
#include "update.h"
#include "console.h"
#include "logbuf.h"
#include "sdkconfig.h"
#if CONFIG_FILLA_PANEL_SHELF
#include "shelf.h"
#endif

static const char *TAG = "main";

// Wired address -> panel_model (shown on screen, sent in telemetry).
static void on_net(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == IP_EVENT && id == IP_EVENT_ETH_GOT_IP) {
        const ip_event_got_ip_t *e = data;
        char ip[16];
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&e->ip_info.ip));
        panel_model_set_eth(true, ip);
        mdns_lite_announce();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        mdns_lite_announce();
    } else if (base == ETH_EVENT && id == ETHERNET_EVENT_DISCONNECTED) {
        panel_model_set_eth(false, NULL);
    }
}

// The hostname follows the paired machine ("fillapanel-z1p-000123"): DHCP on both
// interfaces and mDNS.
static void apply_hostname(const char *host)
{
    eth_set_hostname(host);
    panel_wifi_set_hostname(host);
    mdns_lite_set_hostname(host);
}

void app_main(void)
{
    logbuf_init();
    memstat_trace_start();            // bench builds only (CONFIG_FILLA_PANEL_MEM_TRACE)
    memstat_mark("app_main");
    crash_init();                     // why we restarted; a stored crash, if any
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        e = nvs_flash_init();
    }
    ESP_ERROR_CHECK(e);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_net, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_net, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(ETH_EVENT, ETHERNET_EVENT_DISCONNECTED, on_net, NULL));

    panel_model_init(g_machine_adapter.id, g_machine_adapter.consumable);
    netcfg_init();
    prefs_init();
    mc_init();                        // which machine this Panel is for
    mdns_lite_start();
    panel_id_on_hostname(apply_hostname);
    panel_id_init();                  // last paired machine -> name + hostname before DHCP
    ota_init(&g_machine_adapter);
    ota_health_start();               // new firmware: mark valid once screen + network are up
    update_start();                   // daily check of the Panel's GitHub releases
    memstat_mark("core services");

    // Halo first (needs the GPIO39-48 LDO), so the ring shows "starting" at once.
    bsp_io_ldo_start();
    halo_init();
    prefs_t pr;
    prefs_get(&pr);
    halo_set_brightness(pr.halo);
    halo_show(HALO_CHASE, (halo_rgb_t){0, 60, 255}, (halo_rgb_t){0});

    memstat_mark("halo");
    lv_display_t *disp = bsp_display_start();
    memstat_mark("display + LVGL");
    if (!disp) ESP_LOGI(TAG, "no screen: running without one");
    else if (lvgl_port_lock(0)) {
        bsp_apply_orientation(pr.flipped ? 2 : 0);
        ui_start(disp, &g_machine_adapter);
        lvgl_port_unlock();
    }
    bsp_set_backlight(pr.brightness);
    ota_note_ui_up();
    memstat_mark("UI");

    // The adapter comes up before Ethernet has an address: a USB-attached machine
    // and the screen work with no network at all.
#if CONFIG_FILLA_PANEL_UI_DEMO
    // Bench preview: no adapter, no bridge, nothing talks to a machine.
    ESP_LOGW(TAG, "UI DEMO MODE: machine adapter not started; showing made-up data");
    ui_demo_start(&g_machine_adapter);
#else
    g_machine_adapter.start();
    usb_port_start();     // after it: its USB driver has to be ready
#if CONFIG_FILLA_PANEL_SHELF
    shelf_start();        // waits for one
#endif
#endif
    memstat_mark("machine adapter");
    eth_start();          // includes the IP101 rev-C loopback clear — do not reorder inside
    panel_wifi_start();   // the panel's own Wi-Fi, only if configured (Ethernet stays primary)
    memstat_mark("ethernet + wifi");
    webapi_start(&g_machine_adapter);
    memstat_mark("http api");
    gamepad_start();
    memstat_mark("gamepad");
    lp_start();           // a Bluetooth label printer (shares the gamepad's Bluetooth host)      // Bluetooth pad + its link to Spinnvill (wakes the C6 only once a pad is paired)
#if !CONFIG_FILLA_PANEL_UI_DEMO
    fiq_report_start(g_machine_adapter.fiq_protocol);   // never report made-up demo data
    spoolman_start();     // a Spoolman on this network, for nuvoxel.com to sync with
    gateway_start();      // other machines on the network, status only (and Zebra labels)
#endif
    c6_update_auto();     // the C6's firmware comes with the Panel's
    console_start();
#if CONFIG_FILLA_PANEL_SHELF && !CONFIG_FILLA_PANEL_UI_DEMO
    shelf_api_start();
#endif
    memstat_mark("boot done");

    ESP_LOGI(TAG, "NuVoxel Panel up: %s adapter", g_machine_adapter.display_name);
}
