#include "c6_update.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static c6_info_t s_i;

const char *c6_image_check(const uint8_t *img, size_t n, char ver[32])
{
    const esp_image_header_t *h = (const void *)img;
    const esp_app_desc_t *d = (const void *)(img + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t));
    ver[0] = 0;
    if (n < 64 * 1024 || h->magic != ESP_IMAGE_HEADER_MAGIC || d->magic_word != ESP_APP_DESC_MAGIC_WORD) return "That is not an app image.";
    if (h->chip_id != ESP_CHIP_ID_ESP32C6) return "That image is for another chip, not the ESP32-C6.";
    if (strncmp(d->project_name, "network_adapter", sizeof(d->project_name))) return "That is not esp_hosted's network_adapter.";
    if (!h->hash_appended) return "That image has no hash to check it by.";
    snprintf(ver, 32, "%.31s", d->version);
    return NULL;
}
void c6_note_version(const char *v) { strlcpy(s_i.version, v, sizeof(s_i.version)); }
const char *c6_version(void) { return s_i.version; }

#if CONFIG_ESP_HOSTED_ENABLED || CONFIG_ESP_HOSTED_ENABLE_BT_NIMBLE
#include "esp_hosted.h"
#include "fiq_report.h"
#include "esp_hosted_ota.h"
#include "ota.h"
#include "panel_wifi.h"

static const char *TAG = "c6";
uint8_t is_transport_tx_ready(void);                   // in esp_hosted, but in none of its public headers
void c6_info(c6_info_t *o)
{
    if (!s_i.version[0] && !s_i.busy && is_transport_tx_ready()) {       // Bluetooth has not asked it
        esp_hosted_coprocessor_fwver_t v = {0};
        panel_c6_lock();
        if (esp_hosted_get_coprocessor_fwversion(&v) == ESP_OK)
            snprintf(s_i.version, sizeof(s_i.version), "%lu.%lu.%lu", (unsigned long)v.major1, (unsigned long)v.minor1, (unsigned long)v.patch1);
        panel_c6_unlock();
    }
    *o = s_i;
}
typedef struct { uint8_t *img; size_t n; } job_t;
#define CHUNK 1500

static void say(const char *t) { strlcpy(s_i.message, t, sizeof(s_i.message)); ESP_LOGW(TAG, "%s", t); }
static const char *send_image(const job_t *j)
{
    char why[96];
    if (ota_gate(why, sizeof(why))) return "The machine is busy.";
    esp_hosted_connect_to_slave();
    esp_hosted_coprocessor_fwver_t v = {0};
    bool known = esp_hosted_get_coprocessor_fwversion(&v) == ESP_OK;
    ESP_LOGW(TAG, "the C6 runs %lu.%lu.%lu%s", (unsigned long)v.major1, (unsigned long)v.minor1, (unsigned long)v.patch1, known ? "" : " (it does not say)");
    if (esp_hosted_slave_ota_begin() != ESP_OK) return "The C6 did not take the update. It is as it was.";
    static uint8_t chunk[CHUNK];                       // internal RAM: it goes out by DMA
    for (size_t at = 0; at < j->n; ) {
        size_t k = j->n - at < CHUNK ? j->n - at : CHUNK;
        memcpy(chunk, j->img + at, k);
        if (esp_hosted_slave_ota_write(chunk, k) != ESP_OK) { esp_hosted_slave_ota_end(); return "The C6 stopped taking the update. It keeps the firmware it had."; }
        at += k;
        int p = (int)((uint64_t)at * 100 / j->n);
        if (p / 20 != s_i.percent / 20) ESP_LOGI(TAG, "%d%%", p);
        s_i.percent = p;
    }
    if (esp_hosted_slave_ota_end() != ESP_OK) return "The C6 found the image damaged. It keeps the firmware it had.";
    // Before 2.6.0 the change-over was part of the end, and there is no such request.
    bool asks = known && (v.major1 > 2 || (v.major1 == 2 && v.minor1 >= 6));
    if (asks && esp_hosted_slave_ota_activate() != ESP_OK) return "The C6 did not change over to the new firmware.";
    return NULL;
}
static void task(void *arg)
{
    job_t j = *(job_t *)arg;
    free(arg);
    panel_c6_lock();
    const char *why = send_image(&j);
    panel_c6_unlock();
    free(j.img);
    say(why ? why : "The C6 has its new firmware. The Panel restarts to meet it.");
    if (!why) {
        ota_err_t e;                                   // restarting the P4 resets the C6 too
        while (!ota_restart("new C6 firmware", true, &e)) vTaskDelay(pdMS_TO_TICKS(5000));
    }
    s_i.busy = why == NULL;
    vTaskDelete(NULL);
}
bool c6_update_start(uint8_t *img, size_t n)
{
    job_t *j = malloc(sizeof(*j));
    if (s_i.busy || !j) { free(j); free(img); return false; }
    *j = (job_t){img, n};
    s_i.busy = true;
    s_i.percent = 0;
    say("Updating the C6");
    if (xTaskCreate(task, "c6_update", 6144, j, 4, NULL) == pdPASS) return true;
    s_i.busy = false;
    free(j); free(img);
    return false;
}

// ── the one the Panel carries ────────────────────────────────────────────────
#include "c6/c6_image.h"
#include "esp_heap_caps.h"
#include "esp_hosted_host_fw_ver.h"
#include "esp_ota_ops.h"
#include "miniz.h"
#include "nvs.h"
_Static_assert(C6_IMAGE_MAJOR == ESP_HOSTED_VERSION_MAJOR_1 && C6_IMAGE_MINOR == ESP_HOSTED_VERSION_MINOR_1 &&
               C6_IMAGE_PATCH == ESP_HOSTED_VERSION_PATCH_1, "main/c6 is not the C6 firmware of this esp_hosted: run tools/build-c6.sh");
extern const uint8_t c6_z[] asm("_binary_network_adapter_z_start"), c6_z_end[] asm("_binary_network_adapter_z_end");
#define TRIES 2

static uint8_t *unpack(void)
{
    uint8_t *img = heap_caps_malloc(C6_IMAGE_SIZE, MALLOC_CAP_SPIRAM);
    tinfl_decompressor *d = heap_caps_malloc(sizeof(*d), MALLOC_CAP_SPIRAM);
    size_t in = (size_t)(c6_z_end - c6_z), out = C6_IMAGE_SIZE;
    bool ok = false;
    if (img && d) {
        tinfl_init(d);
        ok = tinfl_decompress(d, c6_z, &in, img, img, &out, TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF | TINFL_FLAG_COMPUTE_ADLER32) == TINFL_STATUS_DONE && out == C6_IMAGE_SIZE;
    }
    free(d);
    if (!ok) { free(img); img = NULL; }
    return img;
}
// Counts the tries for this version, so that a C6 that will not take it is not asked at every start.
static bool may_try(void)
{
    nvs_handle_t h;
    uint32_t ours = C6_IMAGE_MAJOR << 16 | C6_IMAGE_MINOR << 8 | C6_IMAGE_PATCH, was = 0;
    uint8_t n = 0;
    if (nvs_open("fp_c6", NVS_READWRITE, &h) != ESP_OK) return false;
    nvs_get_u32(h, "ver", &was);
    if (was == ours) nvs_get_u8(h, "tries", &n);
    bool ok = n < TRIES;
    if (ok) ok = nvs_set_u32(h, "ver", ours) == ESP_OK && nvs_set_u8(h, "tries", n + 1) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}
static void auto_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(45000));                  // Wi-Fi, Bluetooth and the machine first
    // The link to the C6 is only up when the Panel uses its Wi-Fi or Bluetooth.
    while (!is_transport_tx_ready()) vTaskDelay(pdMS_TO_TICKS(10000));
    c6_info_t i;
    for (int k = 0; k < 3; k++) { c6_info(&i); if (i.version[0]) break; vTaskDelay(pdMS_TO_TICKS(3000)); }
    if (!c6_is_older(i.version, C6_IMAGE_MAJOR, C6_IMAGE_MINOR, C6_IMAGE_PATCH)) { ESP_LOGI(TAG, "the C6 runs %s: up to date", i.version); fiq_report_caps_changed(); vTaskDelete(NULL); }
    // Not while the Panel's own firmware is on trial, nor during a job or another update.
    char why[96];
    esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
    while ((esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) ||
           ota_in_progress() || ota_gate(why, sizeof(why))) vTaskDelay(pdMS_TO_TICKS(10000));
    if (!may_try()) say("The C6 would not take its new firmware.");
    else {
        uint8_t *img = unpack();
        char ver[32];
        const char *bad = img ? c6_image_check(img, C6_IMAGE_SIZE, ver) : "The C6 firmware in this image is damaged.";
        if (bad) { free(img); say(bad); }
        else c6_update_start(img, C6_IMAGE_SIZE);
    }
    vTaskDelete(NULL);
}
void c6_update_auto(void) { xTaskCreate(auto_task, "c6_auto", 4096, NULL, 2, NULL); }   // internal stack: it writes NVS
#else
void c6_update_auto(void) {}
void c6_info(c6_info_t *o) { *o = s_i; }
bool c6_update_start(uint8_t *img, size_t n) { (void)n; free(img); return false; }
#endif
