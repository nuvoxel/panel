// NuVoxel Panel — new firmware for the ESP32-C6 beside the P4, which is its Wi-Fi and
// Bluetooth: Espressif's esp_hosted slave (network_adapter.bin), sent over the link the two
// already have, as the Media Keypad does (c6_ota.c there). The C6 writes it to its spare slot
// and changes over once the whole image is there and its hash is right.
//
// The Panel's firmware carries the C6's (main/c6/, made by tools/build-c6.sh from the
// esp_hosted it is built with), so installing or updating a Panel is all there is to do: when
// the C6 is found to run an older one it gets this, once the Panel's own is known to be good
// and the machine is idle.
#pragma once
#include <stdbool.h>
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>

// NULL when img is a C6 image of esp_hosted, with its version in ver; else what is wrong.
const char *c6_image_check(const uint8_t *img, size_t n, char ver[32]);
// Is the C6's version ("2.12.9"; "" when it does not say, as the factory's) older than ours?
static inline bool c6_is_older(const char *has, int major, int minor, int patch)
{
    int a = 0, b = 0, c = 0;
    if (sscanf(has, "%d.%d.%d", &a, &b, &c) != 3) return true;
    return a != major ? a < major : b != minor ? b < minor : c < patch;
}
void c6_update_auto(void);                      // main.c: watch for it, on a task of its own
// Takes img (heap), and frees it. Runs on a task of its own, then restarts the Panel.
bool c6_update_start(uint8_t *img, size_t n);
void c6_note_version(const char *ver);          // gp_ble.c, when it has asked; "" it does not say
typedef struct { char version[32], message[96]; bool busy; int percent; } c6_info_t;
void c6_info(c6_info_t *out);                    // asks the C6 when its version is not known yet
const char *c6_version(void);                   // what is known now, "" nothing
