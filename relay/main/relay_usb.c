// NuVoxel Relay — its Wi-Fi over the USB cable, from the browser that installed it
// (Improv, ../main/improv.h). Answers on the board's own USB port, where the chip has
// one, and on the UART behind a USB-serial chip. The same wires carry the log.
#include "relay.h"
#include "fiq_report.h"
#include "improv.h"
#include "panel_model.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include "soc/soc_caps.h"
#if SOC_USB_SERIAL_JTAG_SUPPORTED
#include "driver/usb_serial_jtag.h"
#endif

#define JOIN_MS     22000      // the browser gives up after 30 s
#define BAD_MS      9000       // this long without a better answer: it won't join
#define CODE_MS     7000       // joined: how long to wait for nuvoxel.com's code

#if CONFIG_IDF_TARGET_ESP32
#define CHIP "ESP32"
#elif CONFIG_IDF_TARGET_ESP32S3
#define CHIP "ESP32-S3"
#elif CONFIG_IDF_TARGET_ESP32C3
#define CHIP "ESP32-C3"
#elif CONFIG_IDF_TARGET_ESP32C6
#define CHIP "ESP32-C6"
#else
#define CHIP CONFIG_IDF_TARGET
#endif

static SemaphoreHandle_t s_line;      // a log line and a packet never mix
static vprintf_like_t s_log;
static bool s_to_usb;                 // where the command being answered came from

static int log_line(const char *fmt, va_list a)
{
    bool got = xSemaphoreTake(s_line, pdMS_TO_TICKS(200)) == pdTRUE;
    int n = s_log(fmt, a);
    if (got) xSemaphoreGive(s_line);
    return n;
}

static void send(const uint8_t *b, size_t n)
{
    if (!n) return;
    xSemaphoreTake(s_line, portMAX_DELAY);
#if SOC_USB_SERIAL_JTAG_SUPPORTED
    if (s_to_usb) {
        fflush(stdout);
        for (size_t at = 0; at < n;) {
            int w = usb_serial_jtag_write_bytes(b + at, n - at, pdMS_TO_TICKS(200));
            if (w <= 0) break;                        // nobody is reading
            at += w;
        }
        usb_serial_jtag_wait_tx_done(pdMS_TO_TICKS(200));
    } else
#endif
    {
        uart_write_bytes(UART_NUM_0, b, n);
        uart_wait_tx_done(UART_NUM_0, pdMS_TO_TICKS(200));
    }
    xSemaphoreGive(s_line);
}

static void send_byte(uint8_t type, uint8_t v)
{
    uint8_t o[IMPROV_MAX];
    send(o, improv_byte(o, type, v));
}

static void send_result(uint8_t cmd, const char *const *s, int n)
{
    uint8_t o[IMPROV_MAX];
    send(o, improv_result(o, cmd, s, n));
}

static bool joined(void) { return !strcmp(relay_wifi_state(), "joined"); }

// Where the browser goes next: nuvoxel.com, with the code filled in while there is one.
static void send_link(uint8_t cmd)
{
    char url[80], code[16];
    panel_model_t *m = panel_model_lock();
    strlcpy(code, m->fiq_code, sizeof(code));
    panel_model_unlock();
    snprintf(url, sizeof(url), "https://nuvoxel.com/hardware/devices%s%s",
             code[0] && !fiq_report_registered() ? "?pair=" : "", fiq_report_registered() ? "" : code);
    send_result(cmd, (const char *[]){ url }, 1);
}

static void join(const improv_cmd_t *c)
{
    char ssid[33], pass[65];
    bool ok = improv_wifi(c, ssid, pass);
    if (ok) {
        send_byte(IMPROV_ERROR, IMPROV_E_NONE);
        send_byte(IMPROV_STATE, IMPROV_JOINING);
        ok = relay_wifi_join(ssid, pass);
    }
    memset(pass, 0, sizeof(pass));
    if (!ok) {
        send_byte(IMPROV_ERROR, IMPROV_E_INVALID);
        send_byte(IMPROV_STATE, joined() ? IMPROV_JOINED : IMPROV_READY);
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(500));                   // leave the network it was on, if any
    int bad = 0;
    for (int ms = 500; ms < JOIN_MS && bad < BAD_MS && !joined(); ms += 100) {
        bad = strcmp(relay_wifi_state(), "joining") ? bad + 100 : 0;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (!joined()) {
        send_byte(IMPROV_ERROR, IMPROV_E_CONNECT);
        send_byte(IMPROV_STATE, IMPROV_READY);
        return;
    }
    for (int ms = 0; ms < CODE_MS && !fiq_report_registered(); ms += 100) {
        panel_model_t *m = panel_model_lock();
        bool have = m->fiq_code[0];
        panel_model_unlock();
        if (have) break;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    send_byte(IMPROV_STATE, IMPROV_JOINED);
    send_link(IMPROV_WIFI);
}

static void scan(void)
{
    cJSON *l = cJSON_CreateArray(), *o;
    relay_wifi_scan_json(l);
    cJSON_ArrayForEach(o, l) {
        char rssi[8];
        snprintf(rssi, sizeof(rssi), "%d", cJSON_GetObjectItem(o, "rssi")->valueint);
        send_result(IMPROV_SCAN, (const char *[]){ cJSON_GetObjectItem(o, "ssid")->valuestring, rssi,
                                                   cJSON_IsTrue(cJSON_GetObjectItem(o, "open")) ? "NO" : "YES" }, 3);
    }
    cJSON_Delete(l);
    send_result(IMPROV_SCAN, NULL, 0);
}

static void answer(const improv_cmd_t *c)
{
    switch (c->cmd) {
    case IMPROV_WIFI: join(c); break;
    case IMPROV_GET_STATE:
        send_byte(IMPROV_STATE, joined() ? IMPROV_JOINED : IMPROV_READY);
        if (joined()) send_link(IMPROV_GET_STATE);
        break;
    case IMPROV_INFO: {
        char name[40];
        panel_model_t *m = panel_model_lock();
        strlcpy(name, m->hostname, sizeof(name));
        panel_model_unlock();
        send_result(IMPROV_INFO, (const char *[]){ "NuVoxel " RELAY_PRODUCT, esp_app_get_description()->version, CHIP, name }, 4);
        break;
    }
    case IMPROV_SCAN: scan(); break;
    default: send_byte(IMPROV_ERROR, IMPROV_E_UNKNOWN);
    }
}

static void usb_task(void *arg)
{
    (void)arg;
    static improv_rx_t rx[2];
    uint8_t b[64];
    improv_cmd_t c;
    for (;;) {
        int n = 0;
#if SOC_USB_SERIAL_JTAG_SUPPORTED
        n = usb_serial_jtag_read_bytes(b, sizeof(b), pdMS_TO_TICKS(20));
        s_to_usb = true;
        for (int i = 0; i < n; i++) if (improv_feed(&rx[0], b[i], &c)) answer(&c);
        s_to_usb = false;
#endif
        n = uart_read_bytes(UART_NUM_0, b, sizeof(b), pdMS_TO_TICKS(20));
        for (int i = 0; i < n; i++) if (improv_feed(&rx[1], b[i], &c)) answer(&c);
    }
}

void relay_usb_start(void)
{
    s_line = xSemaphoreCreateMutex();
    if (!s_line || uart_driver_install(UART_NUM_0, 512, 0, 0, NULL, 0) != ESP_OK) return;
#if SOC_USB_SERIAL_JTAG_SUPPORTED
    usb_serial_jtag_driver_config_t u = { .rx_buffer_size = 512, .tx_buffer_size = 512 };
    if (usb_serial_jtag_driver_install(&u) != ESP_OK) return;
#endif
    s_log = esp_log_set_vprintf(log_line);
    xTaskCreate(usb_task, "relay_usb", 5120, NULL, 3, NULL);
}
