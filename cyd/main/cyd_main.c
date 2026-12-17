// NuVoxel Panel for the ESP32-S3 CYD — a small screen for the printers and machines on the
// network. The Panel's network side (../../main) and the relay's setup (../../relay/main)
// with screens of its own. See cyd/README.md.
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "bsp_cyd.h"
#include "fiq_report.h"
#include "gamepad.h"
#include "gateway.h"
#include "lp.h"
#include "machine_adapter.h"
#include "mdns_lite.h"
#include "netcfg.h"
#include "ota.h"
#include "panel_model.h"
#include "prefs.h"
#include "relay.h"
#include "spoolman.h"
#include "ui_cyd.h"
#include "update.h"

static const char *TAG = "panel";

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base; (void)id; (void)data;
    mdns_lite_announce();
}

void app_main(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        e = nvs_flash_init();
    }
    ESP_ERROR_CHECK(e);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL));

    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);
    char host[40], ap[33];
    netcfg_init();
    prefs_init();
    panel_model_init(g_machine_adapter.id, g_machine_adapter.consumable);
    netcfg_hostname_override(host, sizeof(host));
    if (!host[0]) snprintf(host, sizeof(host), "nuvoxel-panel-%02x%02x", mac[4], mac[5]);
    snprintf(ap, sizeof(ap), "NuVoxel-Panel-%02X%02X", mac[4], mac[5]);
    panel_model_t *m = panel_model_lock();
    strlcpy(m->hostname, host, sizeof(m->hostname));
    panel_model_unlock();
    ota_init(&g_machine_adapter);

    prefs_t p;
    prefs_get(&p);
    bsp_cyd_start();
    lvgl_port_lock(0);
    bsp_cyd_flip(p.flipped);
    ui_cyd_start(ap);
    lv_refr_now(NULL);
    lvgl_port_unlock();
    bsp_cyd_backlight(p.brightness);
    ota_note_ui_up();

    update_start();
    mdns_lite_start();
    relay_wifi_start(host, ap);
    mdns_lite_set_hostname(host);
    relay_web_start();
#if CONFIG_NUVOXEL_CYD_DEMO
    void demo_run(void);
    demo_run();
#else
    relay_usb_start();
    fiq_report_start(g_machine_adapter.fiq_protocol);
    spoolman_start();
    gateway_start();
    lp_start();
    gp_ble_start();
#endif
    ESP_LOGI(TAG, "NuVoxel Panel up: http://%s.local", host);

    // BOOT held five seconds forgets the Wi-Fi, as on a relay.
    gpio_config_t io = { .pin_bit_mask = 1ULL << GPIO_NUM_0, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE };
    gpio_config(&io);
    for (int held = 0;; vTaskDelay(pdMS_TO_TICKS(100))) {
        held = gpio_get_level(GPIO_NUM_0) ? 0 : held + 100;
        if (held >= 5000) relay_wifi_forget();
    }
}
