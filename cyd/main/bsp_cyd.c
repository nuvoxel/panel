// NuVoxel Panel for the ESP32-S3 CYD — screen, touch and backlight. See board_cyd.h.
//
// Adapted from the Media Keypad's S3 bsp.c (github.com/nuvoxel/MMKeypad, Apache-2.0), whose
// panel setup, touch reading and buffer choices were proven on this board. The ILI9341V
// takes the same addressing and orientation commands as an ST7789, so ESP-IDF's own driver
// for that one draws, after the panel maker's power and gamma settings.
#include "bsp_cyd.h"
#include "board_cyd.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "bsp";
static lv_display_t *s_disp;
static i2c_master_dev_handle_t s_touch;

typedef struct { uint8_t cmd, n, d[15]; } lcd_cmd_t;
static const lcd_cmd_t k_init[] = {          // the maker's sequence for this panel
    {0xB0, 1, {0x40}},                       // back to its default: an ST7789's means something else
    {0xCF, 3, {0x00, 0xC1, 0x30}}, {0xED, 4, {0x64, 0x03, 0x12, 0x81}}, {0xE8, 3, {0x85, 0x00, 0x78}},
    {0xCB, 5, {0x39, 0x2C, 0x00, 0x34, 0x02}}, {0xF7, 1, {0x20}}, {0xEA, 2, {0x00, 0x00}},
    {0xC0, 1, {0x13}}, {0xC1, 1, {0x13}}, {0xC5, 2, {0x22, 0x35}}, {0xC7, 1, {0xBD}},
    {0xB6, 2, {0x0A, 0x82}}, {0xF6, 2, {0x01, 0x30}}, {0xB1, 2, {0x00, 0x1B}}, {0xF2, 1, {0x00}}, {0x26, 1, {0x01}},
    {0xE0, 15, {0x0F, 0x35, 0x31, 0x0B, 0x0E, 0x06, 0x49, 0xA7, 0x33, 0x07, 0x0F, 0x03, 0x0C, 0x0A, 0x00}},
    {0xE1, 15, {0x00, 0x0A, 0x0F, 0x04, 0x11, 0x08, 0x36, 0x58, 0x4D, 0x07, 0x10, 0x0C, 0x32, 0x34, 0x0F}},
};

void bsp_cyd_backlight(uint8_t pct)
{
    if (pct > 100) pct = 100;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, (uint32_t)pct * 255 / 100);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

void bsp_cyd_flip(bool flipped)
{
    if (s_disp) lv_display_set_rotation(s_disp, flipped ? LV_DISPLAY_ROTATION_270 : LV_DISPLAY_ROTATION_90);
}

static void touch_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    static int32_t x, y;
    uint8_t reg = 0x02, b[5] = {0};          // points, then the first one's X and Y
    data->state = LV_INDEV_STATE_RELEASED;
    if (s_touch && i2c_master_transmit_receive(s_touch, &reg, 1, b, sizeof(b), 50) == ESP_OK && (b[0] & 0x0F)) {
        int rx = ((b[1] & 0x0F) << 8) | b[2], ry = ((b[3] & 0x0F) << 8) | b[4];
        // In the native portrait frame, mirrored as the panel is; LVGL turns it with the screen.
        x = LV_CLAMP(0, LCD_W - 1 - rx, LCD_W - 1);
        y = LV_CLAMP(0, LCD_H - 1 - ry, LCD_H - 1);
        data->state = LV_INDEV_STATE_PRESSED;
    }
    data->point.x = x;
    data->point.y = y;
}

static void touch_start(void)
{
    i2c_master_bus_config_t bc = {
        .i2c_port = 0, .sda_io_num = PIN_TOUCH_SDA, .scl_io_num = PIN_TOUCH_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bc, &bus));
    gpio_config_t rst = { .pin_bit_mask = 1ULL << PIN_TOUCH_RST, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&rst);
    gpio_set_level(PIN_TOUCH_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(PIN_TOUCH_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(300));          // it takes this long to start
    if (i2c_master_probe(bus, TOUCH_ADDR, 100) != ESP_OK) { ESP_LOGE(TAG, "no touch controller"); return; }
    i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = TOUCH_ADDR, .scl_speed_hz = 400000 };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dc, &s_touch));
}

lv_display_t *bsp_cyd_start(void)
{
    gpio_config_t amp = { .pin_bit_mask = 1ULL << PIN_AMP_ENABLE, .mode = GPIO_MODE_OUTPUT };
    gpio_config(&amp);
    gpio_set_level(PIN_AMP_ENABLE, 1);

    ledc_timer_config_t t = { .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_8_BIT,
                              .timer_num = LEDC_TIMER_0, .freq_hz = 5000, .clk_cfg = LEDC_AUTO_CLK };
    ledc_timer_config(&t);
    ledc_channel_config_t ch = { .gpio_num = PIN_LCD_BL, .speed_mode = LEDC_LOW_SPEED_MODE,
                                 .channel = LEDC_CHANNEL_0, .timer_sel = LEDC_TIMER_0, .duty = 0 };
    ledc_channel_config(&ch);                // dark until there is something to see

    spi_bus_config_t bus = { .sclk_io_num = PIN_LCD_SCK, .mosi_io_num = PIN_LCD_MOSI, .miso_io_num = PIN_LCD_MISO,
                             .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = LCD_H * 40 * 2 };
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_SPI_HOST, &bus, SPI_DMA_CH_AUTO));
    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_io_spi_config_t ic = { .cs_gpio_num = PIN_LCD_CS, .dc_gpio_num = PIN_LCD_DC, .pclk_hz = LCD_SPI_HZ,
                                         .trans_queue_depth = 10, .lcd_cmd_bits = 8, .lcd_param_bits = 8 };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_SPI_HOST, &ic, &io));
    esp_lcd_panel_handle_t panel;
    esp_lcd_panel_dev_config_t pc = { .reset_gpio_num = -1, .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR, .bits_per_pixel = 16 };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io, &pc, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    vTaskDelay(pdMS_TO_TICKS(120));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    for (size_t i = 0; i < sizeof(k_init) / sizeof(*k_init); i++)
        ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io, k_init[i].cmd, k_init[i].d, k_init[i].n));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel, false, true));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
    touch_start();

    lvgl_port_cfg_t lc = ESP_LVGL_PORT_INIT_CONFIG();
    // Drawing a new glyph from the TrueType fonts goes deep. In PSRAM: see psram_task.h.
    lc.task_stack = 16384;
    lc.task_stack_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    ESP_ERROR_CHECK(lvgl_port_init(&lc));
    // Small draw buffers in internal DMA memory: sending from PSRAM stalled the keypad's
    // screen for good when the network was busy. Turned to landscape by LVGL, since the
    // panel's own axis swap sheared the picture.
    const lvgl_port_display_cfg_t dc = {
        .io_handle = io, .panel_handle = panel, .buffer_size = LCD_W * 40, .double_buffer = true,
        .hres = LCD_W, .vres = LCD_H,
        // The port sets these again when it turns the screen.
        .rotation = { .swap_xy = false, .mirror_x = false, .mirror_y = true },
        .flags = { .buff_dma = true, .sw_rotate = true, .swap_bytes = true },
    };
    s_disp = lvgl_port_add_disp(&dc);
    lvgl_port_lock(0);
    lv_indev_t *in = lv_indev_create();
    lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(in, touch_read);
    lv_indev_set_display(in, s_disp);
    lvgl_port_unlock();
    ESP_LOGI(TAG, "screen up, touch %s", s_touch ? "up" : "missing");
    return s_disp;
}

bool bsp_has_display(void) { return true; }          // this board always comes with one
const char *bsp_touch_chip(void) { return ""; }
