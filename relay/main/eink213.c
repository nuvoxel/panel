// See eink213.h. Pins and the controller's settings are the board maker's
// (github.com/Elecrow-RD, CrowPanel ESP32 2.13 E-paper), checked on a real board.
#include "eink213.h"
#include "eink_gfx.h"
#include "sdkconfig.h"
#if CONFIG_NUVOXEL_RELAY_EINK213
#include <stdlib.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "eink";

enum { P_PWR = 7, P_BUSY = 9, P_RES = 10, P_MOSI = 11, P_SCK = 12, P_DC = 13, P_CS = 14 };

// The controller's memory runs along the short side: 16 bytes a line, 250 lines
// (eink_gfx.c gfx_to_ram, checked at every edge by test/host/test_eink.c).
#define RAM_STRIDE GFX_RAM_STRIDE
#define RAM_BYTES  GFX_RAM_BYTES

static spi_device_handle_t s_spi;

static esp_err_t send(bool data, const uint8_t *b, size_t n)
{
    gpio_set_level(P_DC, data);
    spi_transaction_t t = { .length = n * 8, .tx_buffer = b };
    return spi_device_polling_transmit(s_spi, &t);
}

static esp_err_t cmd(uint8_t c, const uint8_t *args, size_t n)
{
    esp_err_t e = send(false, &c, 1);
    return e == ESP_OK && n ? send(true, args, n) : e;
}
#define CMD(c, ...) cmd(c, (const uint8_t[]){ __VA_ARGS__ }, sizeof((const uint8_t[]){ __VA_ARGS__ }))

// BUSY is high while the controller works.
static bool wait_ready(int ms)
{
    int64_t end = esp_timer_get_time() + (int64_t)ms * 1000;
    while (gpio_get_level(P_BUSY)) {
        if (esp_timer_get_time() > end) return false;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    return true;
}

static void reset(void)
{
    gpio_set_level(P_RES, 1); vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(P_RES, 0); vTaskDelay(pdMS_TO_TICKS(100));
    gpio_set_level(P_RES, 1); vTaskDelay(pdMS_TO_TICKS(200));
}

static int busy_with(gpio_pull_mode_t pull)
{
    gpio_set_pull_mode(P_BUSY, pull);
    vTaskDelay(pdMS_TO_TICKS(5));
    return gpio_get_level(P_BUSY);
}

bool eink213_init(void)
{
    const gpio_config_t out = { .pin_bit_mask = 1ULL << P_PWR | 1ULL << P_RES | 1ULL << P_DC, .mode = GPIO_MODE_OUTPUT };
    const gpio_config_t in = { .pin_bit_mask = 1ULL << P_BUSY, .mode = GPIO_MODE_INPUT };
    gpio_config(&out);
    gpio_config(&in);
    gpio_set_level(P_PWR, 1);
    vTaskDelay(pdMS_TO_TICKS(100));
    reset();
    // A controller holds BUSY itself, whatever the pull: an SSD1680 low when idle, a
    // JD79661 (some newer boards) high. With nothing there it follows the pull.
    int up = busy_with(GPIO_PULLUP_ONLY), down = busy_with(GPIO_PULLDOWN_ONLY);
    gpio_set_pull_mode(P_BUSY, GPIO_FLOATING);
    bool found = !up && !down;
    if (found) {
        const spi_bus_config_t bus = { .mosi_io_num = P_MOSI, .miso_io_num = -1, .sclk_io_num = P_SCK,
                                       .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = RAM_BYTES };
        const spi_device_interface_config_t dev = { .clock_speed_hz = 4000000, .mode = 0, .spics_io_num = P_CS, .queue_size = 1 };
        bool bus_up = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO) == ESP_OK;
        found = bus_up && spi_bus_add_device(SPI2_HOST, &dev, &s_spi) == ESP_OK;
        if (bus_up && !found) spi_bus_free(SPI2_HOST);
    }
    if (!found) {
        ESP_LOGW(TAG, "%s", up && down ? "this screen's controller is not supported (JD79661)" : "no screen found");
        const int pins[] = { P_PWR, P_RES, P_DC, P_BUSY };
        for (int i = 0; i < 4; i++) gpio_reset_pin(pins[i]);
    }
    return found;
}

// Set the controller up after a reset (it sleeps between pictures): its RAM window is
// the whole panel, 16 bytes (128 dots, 122 of them on the panel) along each of 250 lines.
static bool wake(bool partial)
{
    reset();                                          // wakes it from deep sleep
    bool ok = cmd(0x12, NULL, 0) == ESP_OK;           // start from its defaults
    vTaskDelay(pdMS_TO_TICKS(10));
    ok = ok && wait_ready(2000);
    if (!ok) return false;
    CMD(0x01, EINK213_W - 1, 0, 0);                   // 250 lines
    CMD(0x11, 0x03);                                  // fill along, then down
    CMD(0x44, 0, RAM_STRIDE - 1);
    CMD(0x45, 0, 0, EINK213_W - 1, 0);
    // The border: follows the picture on a full refresh; left as it is on a partial
    // one, which would otherwise flash it.
    CMD(0x3C, partial ? 0x80 : 0x05);
    CMD(0x18, 0x80);                                  // its own temperature sensor
    // Full: ignore the last picture (RAM 0x26). Partial: drive only the dots that
    // change from it.
    CMD(0x21, partial ? 0x00 : 0x40, 0x00);
    return true;
}

static bool load(uint8_t reg, const uint8_t *bits, uint8_t *ram)
{
    gfx_to_ram(bits, ram, CONFIG_NUVOXEL_RELAY_EINK213_FIRST_ROW);
    CMD(0x4E, 0);
    CMD(0x4F, 0, 0);
    return cmd(reg, ram, RAM_BYTES) == ESP_OK;
}

static bool refresh(uint8_t mode, int max_ms)
{
    CMD(0x22, mode);
    bool ok = cmd(0x20, NULL, 0) == ESP_OK;
    vTaskDelay(pdMS_TO_TICKS(50));
    ok = ok && gpio_get_level(P_BUSY) && wait_ready(max_ms);   // it has to have started
    CMD(0x10, 0x01);                                  // deep sleep until the next reset; RAM kept
    return ok;
}

static bool show(const uint8_t *bits, const uint8_t *prev)
{
    uint8_t *ram = heap_caps_malloc(RAM_BYTES, MALLOC_CAP_DMA);
    if (!ram || !s_spi) { free(ram); return false; }
    int64_t t0 = esp_timer_get_time();
    bool ok = wake(prev != NULL);
    if (ok && prev) ok = load(0x26, prev, ram);       // what is on the panel now
    if (ok) ok = load(0x24, bits, ram);
    // 0xF7: clock, analog, temperature, LUT, display mode 1 (full), then off.
    // 0xFF: the same with display mode 2, the partial waveform.
    if (ok) ok = refresh(prev ? 0xFF : 0xF7, prev ? 5000 : 20000);
    free(ram);
    if (!ok) ESP_LOGE(TAG, "the screen did not take the picture");
    else ESP_LOGI(TAG, "%s refresh in %d ms", prev ? "partial" : "full", (int)((esp_timer_get_time() - t0) / 1000));
    return ok;
}

bool eink213_show(const uint8_t *bits) { return show(bits, NULL); }

bool eink213_show_partial(const uint8_t *bits, const uint8_t *prev) { return prev ? show(bits, prev) : show(bits, NULL); }
#endif
