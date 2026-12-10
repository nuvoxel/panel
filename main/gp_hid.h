// FillaPanel — HID report descriptor parser and the W3C "standard gamepad" mapping
// for a Bluetooth LE game controller (HID over GATT). Pure C, no ESP-IDF: the host
// tests compile it (test/host/).
//
// The Report Map (characteristic 0x2A4B) is parsed into input fields; each input
// report then updates a small state (sticks, triggers, hat, buttons) from which the
// standard layout is computed:
//
//   axes    0 left x, 1 left y, 2 right x, 3 right y, in -1..1, y positive DOWN
//   buttons 0 A, 1 B, 2 X, 3 Y, 4 LB, 5 RB, 6 LT, 7 RT, 8 View, 9 Menu, 10 L3, 11 R3,
//           12-15 D-pad up, down, left, right, 16 Home
//
// Xbox Wireless Controllers (Series and the BLE One S) and 8BitDo pads in their BLE
// (Android) mode describe the same layout: sticks on Generic Desktop X/Y and Z/Rz,
// triggers on Simulation Brake / Accelerator, a hat switch, and 15 buttons numbered
// like Android's gamepad (1 A, 2 B, 4 X, 5 Y, 7 LB, 8 RB, 11 View, 12 Menu, 13 Home,
// 14 L3, 15 R3). Pads with fewer buttons are mapped in plain order.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GPH_MAX_FIELDS 64
#define GPH_BUTTONS    17          // standard buttons 0..16

typedef struct {
    uint8_t  report_id;            // 0 when the descriptor has no report IDs
    bool     array;                // array item: the value selects a usage
    uint16_t usage_page;
    uint16_t usage;                // variable: the usage; array: the first usage
    uint16_t usage_max;            // array: the last usage
    uint16_t bit_off;              // in the report, after the report ID byte
    uint8_t  bit_size;
    int32_t  lmin, lmax;
} gph_field_t;

typedef struct {
    gph_field_t f[GPH_MAX_FIELDS];
    int         n;
    bool        has_ids;
    bool        android_buttons;   // 15+ buttons: the Android / Xbox numbering
    uint16_t    max_button;
} gph_map_t;

// What the reports said so far (several reports can carry parts of one pad).
typedef struct {
    float    gd[6];                // Generic Desktop X, Y, Z, Rx, Ry, Rz, -1..1
    bool     gd_has[6];
    float    brake, accel;         // 0..1
    bool     has_brake, has_accel;
    int      hat;                  // -1 released, 0..7 = N, NE, E, SE, S, SW, W, NW
    uint32_t btn;                  // HID button n -> bit n-1
    uint32_t extra;                // standard bits from other pages (Home, View, Menu)
} gph_state_t;

// Parse a Report Map. False if it has no usable input field.
bool gph_parse(const uint8_t *desc, size_t len, gph_map_t *out);

void gph_state_init(gph_state_t *s);

// Apply one input report. `report_id` comes from the characteristic's Report
// Reference descriptor (0x2908), so `data` does NOT start with the ID. False if no
// field of the map belongs to this report.
bool gph_apply(const gph_map_t *m, gph_state_t *s, uint8_t report_id, const uint8_t *data, size_t len);

// The standard gamepad from the state.
void gph_standard(const gph_map_t *m, const gph_state_t *s, float axes[4], uint32_t *buttons);
