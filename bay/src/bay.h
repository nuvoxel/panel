// Bay board r1.0 pins, from boards/bay/bay-card.kicad_sch.
#pragma once
#include <Arduino.h>

#define PIN_NFC_IRQ    PA1
#define PIN_NFC_RST    PA2
#define PIN_NFC_BUSY   PA3
#define PIN_NFC_NSS    PA4          // SPI1: SCK PA5, MISO PA6, MOSI PA7
#define PIN_LOOP_DET   PA8          // low: a loop board is in the slot
#define PIN_ID_IN      PB14         // the DIO wire from the board before (shared with SWDIO: never drive it)
#define PIN_DIO_OUT    PB15         // the DIO wire to the next board; high through its pull-up when there is one
#define PIN_CLK_OUT    PB12         // the CLK wire to the next board
#define PIN_TERM_ON    PB13         // high: the 120 ohm end resistor is in
#define PIN_LED        PC13         // low: on
// Slot 0 is the left one, slot 1 the right one. Each has its own I2C bus, because both
// distance sensors answer at one address, and so do both color sensors.
static const uint32_t PIN_TOF_EN[2] = {PB0, PB1};
static const uint32_t PIN_WHITE[2]  = {PB3, PB4};   // open drain, low: on
// Left: PB7 SDA, PB6 SCL (with the Qwiic socket). Right: PB11 SDA, PB10 SCL.

// Called inside every wait: feeds the watchdog, answers the bus, samples the distance.
void service();
void wait_ms(uint32_t ms);
void logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
