// NuVoxel Panel — new firmware for the ESP32-C6 beside the P4, which is its Wi-Fi and
// Bluetooth: Espressif's esp_hosted slave (network_adapter.bin), sent over the link the two
// already have, as the Media Keypad does (c6_ota.c there). The C6 writes it to its spare slot
// and changes over once the whole image is there and its hash is right.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// NULL when img is a C6 image of esp_hosted, with its version in ver; else what is wrong.
const char *c6_image_check(const uint8_t *img, size_t n, char ver[32]);
// Takes img (heap), and frees it. Runs on a task of its own, then restarts the Panel.
bool c6_update_start(uint8_t *img, size_t n);
void c6_note_version(const char *ver);          // gp_ble.c, when it has asked; "" it does not say
typedef struct { char version[32], message[96]; bool busy; int percent; } c6_info_t;
void c6_info(c6_info_t *out);
