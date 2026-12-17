// The lcdwiki 2.8 inch ESP32-S3 display board ("Cheap Yellow Display", S3 version):
// ESP32-S3 with 16 MB flash and 8 MB octal PSRAM, ILI9341V 240x320 over SPI, FT6336 touch.
//
// Pins from the Media Keypad's s3_lcdwiki board (github.com/nuvoxel/MMKeypad, Apache-2.0,
// firmware-idf/main/board.h before it was retired), which ran on this hardware.
#pragma once

#define LCD_W            240      // native portrait; the screens are 320x240 landscape
#define LCD_H            320
#define LCD_SPI_HOST     SPI2_HOST
#define LCD_SPI_HZ       40000000
#define PIN_LCD_SCK      12
#define PIN_LCD_MOSI     11
#define PIN_LCD_MISO     13
#define PIN_LCD_CS       10
#define PIN_LCD_DC       46
#define PIN_LCD_BL       45       // backlight, active high; reset is the chip's own

#define TOUCH_ADDR       0x38
#define PIN_TOUCH_SDA    16
#define PIN_TOUCH_SCL    15
#define PIN_TOUCH_RST    18       // active low

#define PIN_AMP_ENABLE   1        // speaker amplifier, active low: kept off
