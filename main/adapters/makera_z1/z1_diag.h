// NuVoxel Panel, Makera Z1 adapter: the reply to "diagnose" (frame type 0x82).
//
// What Makera's own app shows on its Diagnose page. Format (MakeraZ1Firmware
// src/modules/utils/simpleshell/SimpleShell.cpp, diagnose_command), one line:
//   {S:on,rpm,0,0,spindle_temp,power_temp|L:on,power|V:on,%,beep,ext_in,ext_out_on,ext_out_%|
//    F:on,%|G:on|T:on|R:on|C:on|E:x,y,z,a,-,cover[,a_home,motor_alarm]|P:probe,calibrate|I:estop}
// V: on a Z1 is the power fan (a machine with an ATC reports its vacuum there).
// E: holds the enabled limit switches in config order (X, Y, Z, A on a Z1), then
// the cover at index 5; with a 4th axis the same field goes on with
// its home switch and motor alarm.
// ext_in is the extend input's frequency, as a code: 0 none, 1 20 Hz, 2 10 Hz,
// 3 5 Hz, 4 2.5 Hz, 5 2 Hz. Fields a build does not have are left out.
// Pure: no ESP-IDF, so test/host checks it.
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    bool spindle_on;    int spindle_rpm;
    int  spindle_temp, power_temp;     // °C
    bool laser_on;      int laser_power;
    bool power_fan_on;  int power_fan;  // %
    bool beep_on;
    int  ext_in;                        // frequency code, 0 = nothing on it
    bool ext_out_on;    int ext_out;    // %
    bool spindle_fan_on; int spindle_fan;
    bool light_on;
    bool probe_laser_on;                // T: the tool sensor's power ("Probe Laser")
    bool charger_on;                    // C: the wireless probe's charger
    bool x_limit, y_limit, z_limit, a_limit, cover;
    bool probe, calibrate;              // P: the 3D probe and the tool length setter
    bool estop;
    bool has_s, has_v_ext, has_e, has_p, has_i, has_a;
} z1_diag_t;

bool z1_diag_parse(const char *text, size_t len, z1_diag_t *out);
