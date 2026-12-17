// NuVoxel Panel for the ESP32-S3 CYD — Bluetooth is for a label printer (../../main/lp.c).
// Its transport (gp_ble.c) also carries the 4.3 inch Panel's gamepad, which jogs a machine:
// there is none on this board, so no pad is ever paired and these are never told of one.
#include "gamepad.h"
#include "esp_log.h"

void gamepad_tp_supported(bool up, const char *detail) { if (!up) ESP_LOGW("bt", "%s", detail); }
void gamepad_tp_detail(const char *detail) { (void)detail; }
void gamepad_tp_checked(void) {}
void gamepad_tp_paired(const char *name, const char *address) { (void)name; (void)address; }
void gamepad_tp_connected(bool on) { (void)on; }
void gamepad_tp_report(const float axes[4], uint32_t buttons) { (void)axes; (void)buttons; }
void gamepad_tp_battery(int pct) { (void)pct; }
void gamepad_tp_alive(int rssi) { (void)rssi; }
void gamepad_tp_pairing_done(void) {}
bool gamepad_tp_pairing(void) { return false; }
