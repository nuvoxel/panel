// NuVoxel Relay — the Panel's network side on a plain ESP32 board: it connects nuvoxel.com
// to the Spoolman, printers and machines on its network. No screen: it is set up from a
// phone, over its own Wi-Fi. See relay/README.md.
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "fiq_report.h"
#include "gateway.h"
#include "machine_adapter.h"
#include "mdns_lite.h"
#include "netcfg.h"
#include "ota.h"
#include "panel_model.h"
#include "relay.h"
#include "shelf_label.h"
#include "spoolman.h"
#include "update.h"

static const char *TAG = "relay";

// The BOOT button, which every board has on the same pin for its chip. Held 5 s, it
// forgets the Wi-Fi.
#if CONFIG_IDF_TARGET_ESP32 || CONFIG_IDF_TARGET_ESP32S3
#define BOOT_BUTTON   GPIO_NUM_0
#else
#define BOOT_BUTTON   GPIO_NUM_9
#endif
#define FORGET_MS     5000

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
    panel_model_init(g_machine_adapter.id, g_machine_adapter.consumable);
    netcfg_hostname_override(host, sizeof(host));
    if (!host[0]) snprintf(host, sizeof(host), "nuvoxel-relay-%02x%02x", mac[4], mac[5]);
    snprintf(ap, sizeof(ap), "NuVoxel-Relay-%02X%02X", mac[4], mac[5]);
    panel_model_t *m = panel_model_lock();
    strlcpy(m->hostname, host, sizeof(m->hostname));
    panel_model_unlock();

    ota_init(&g_machine_adapter);
    ota_note_ui_up();                 // there is no screen to wait for
    update_start();
    mdns_lite_start();
    relay_wifi_start(host, ap);
    mdns_lite_set_hostname(host);
    relay_web_start();
    relay_usb_start();
    fiq_report_start(g_machine_adapter.fiq_protocol);
    spoolman_start();
    gateway_start();
#if CONFIG_NUVOXEL_RELAY_EINK213
    shelf_label_start();
#endif
    ESP_LOGI(TAG, "NuVoxel Relay up: http://%s.local", host);

    gpio_config_t io = { .pin_bit_mask = 1ULL << BOOT_BUTTON, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE };
    gpio_config(&io);
    for (int held = 0;; vTaskDelay(pdMS_TO_TICKS(100))) {
        held = gpio_get_level(BOOT_BUTTON) ? 0 : held + 100;
        if (held >= FORGET_MS) relay_wifi_forget();
    }
}
