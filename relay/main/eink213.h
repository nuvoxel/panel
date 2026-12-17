// The 2.13 inch e-ink screen of the Elecrow CrowPanel (ESP32-S3), 250 x 122 dots, black
// and white, with an SSD1680 controller.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define EINK213_W        250
#define EINK213_H        122
#define EINK213_STRIDE   ((EINK213_W + 7) / 8)
#define EINK213_BYTES    (EINK213_STRIDE * EINK213_H)

// Find the screen. False when there is none this driver knows (a CrowPanel with the
// JD79661 controller, or another board): the pins are then let go.
bool eink213_init(void);

// Draw a whole picture: rows from the top, most significant bit first, 1 = black, as
// nuvoxel.com's label renderer sends it. Takes about 2.5 s, and the screen flashes. The
// picture stays with the power off. False when the screen did not answer.
bool eink213_show(const uint8_t *bits);
