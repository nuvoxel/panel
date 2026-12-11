// Host checks of z1_policy.c: the cases of Chris (didlawowo)'s test_policy.py for his
// OpenSpindle Pi panel (MIT), in C, plus the quiet, rest, Idle and unit rules.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "z1_policy.h"
#include "z1_frame.h"
#include "z1_diag.h"

static z1p_state_t st(bool linked, bool pilot, int32_t xfer, bool running)
{
    return (z1p_state_t){ .machine_linked = linked, .pilot_connected = pilot, .last_transfer_age_ms = xfer,
                          .last_pilot_command_age_ms = -1, .program_running = running,
                          .machine_state = Z1_ST_IDLE, .status_age_ms = 0, .inch = 0, .tool = -1 };
}

static const char *cmd(const char *t, const z1p_state_t *s)
{
    return z1p_screen_frame_verdict(Z1F_CTRL_MULTI, (const uint8_t *)t, strlen(t), s);
}
static const char *ctl(uint8_t b, const z1p_state_t *s) { return z1p_screen_frame_verdict(Z1F_CTRL_SINGLE, &b, 1, s); }
static void eq(const char *got, const char *want)
{
    if (!(got == want || (got && want && !strcmp(got, want)))) {
        printf("got %s, want %s\n", got ? got : "forward", want ? want : "forward");
        assert(0);
    }
}

int main(void)
{
    z1p_state_t idle = st(true, false, -1, false), sending = st(true, true, 500, false),
                running = st(true, false, -1, true), both = st(true, true, 500, true),
                quiet = st(true, true, Z1P_TRANSFER_QUIET_MS, false), gone = st(true, false, 500, false),
                never = st(true, true, -1, false), nomach = st(false, false, -1, false);
    const z1p_state_t *busy[] = {&idle, &sending, &running, &both};
    const char *manual[] = {"$X", "reset", "$J X1 F0.1"};

    for (int i = 0; i < 4; i++) { eq(ctl(0x18, busy[i]), NULL); eq(ctl('?', busy[i]), NULL); }   // Stop, '?' always
    eq(ctl(0x18, &nomach), "no machine"); eq(ctl('?', &nomach), "no machine"); eq(cmd("$X", &nomach), "no machine");
    eq(z1p_screen_frame_verdict(Z1F_FILE_START, (const uint8_t *)"d", 1, &nomach), "no machine");

    const char *ok[] = {"$X", "reset", "$J X1 F0.1", "$J Z-0.1 F0.25", "$J Y10 F0.02",
                        "$J X0.01 F0.01", "$J X10 F0.25", "$J X-10 F0.25", "$J X-0.01 F0.01", " $X \n"};
    for (size_t i = 0; i < sizeof(ok) / sizeof(*ok); i++) eq(cmd(ok[i], &idle), NULL);
    for (int i = 0; i < 3; i++) {
        for (int b = 1; b < 4; b++) eq(cmd(manual[i], busy[b]), "a program is being sent or played");
        eq(cmd(manual[i], &quiet), NULL); eq(cmd(manual[i], &gone), NULL); eq(cmd(manual[i], &never), NULL);
    }
    const char *bad[] = {"$J X10.5 F0.1", "$J X50 F0.1", "$J X0 F0.1", "$J X1 F0.5", "$J X1 Y1 F0.1",
                         "G0 X10", "M4 S1000", "play /sd/x.nc", "$J A1 F0.1", "$J X1 F0.12345", "$J X1F0.1", "$J X. F0.1"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) eq(cmd(bad[i], &idle), "command not allowed");
    for (int t = Z1F_FILE_START; t <= Z1F_FILE_RETRY; t++)
        eq(z1p_screen_frame_verdict((uint8_t)t, (const uint8_t *)"d", 1, &idle), "frame type not allowed");
    eq(ctl(0x00, &idle), "control frame not allowed"); eq(ctl(0x19, &idle), "control frame not allowed");
    eq(ctl('!', &idle), "control frame not allowed");
    eq(z1p_screen_frame_verdict(Z1F_STATUS_RES, (const uint8_t *)"d", 1, &idle), "frame type not allowed");

    // program_busy / manual_allowed tables
    assert(!z1p_program_busy(&idle) && z1p_program_busy(&sending) && z1p_program_busy(&running) && z1p_program_busy(&both));
    assert(!z1p_program_busy(&quiet) && !z1p_program_busy(&gone) && !z1p_program_busy(&never));
    assert(z1p_manual_allowed(&idle) && !z1p_manual_allowed(&sending) && !z1p_manual_allowed(&running));
    assert(z1p_manual_allowed(&quiet) && z1p_manual_allowed(&gone) && z1p_manual_allowed(&never) && !z1p_manual_allowed(&nomach));

    // The app has just sent a command: 2 s quiet.
    z1p_state_t pilot = idle; pilot.pilot_connected = true; pilot.last_pilot_command_age_ms = 1999;
    eq(cmd("$X", &pilot), "the app has just sent a command"); eq(ctl(0x18, &pilot), NULL);
    pilot.last_pilot_command_age_ms = 2000; eq(cmd("$X", &pilot), NULL);
    // Rest: a fresh status showing Idle or Alarm.
    z1p_state_t s = idle; s.status_age_ms = 2000; eq(cmd("$X", &s), "the machine is not at rest");
    s = idle; s.status_age_ms = -1; eq(cmd("$X", &s), "the machine is not at rest");
    s = idle; s.machine_state = Z1_ST_RUN; eq(cmd("$X", &s), "the machine is not at rest"); eq(ctl(0x18, &s), NULL);
    s = idle; s.machine_state = Z1_ST_HOLD; eq(cmd("reset", &s), "the machine is not at rest");
    // Alarm: unlock and reset yes, jog no. Inches or unknown units: no jog.
    s = idle; s.machine_state = Z1_ST_ALARM;
    eq(cmd("$X", &s), NULL); eq(cmd("reset", &s), NULL); eq(cmd("$J X1 F0.1", &s), "jog needs Idle");
    assert(z1p_jog_refusal(&s) && !z1p_manual_refusal(&s));
    s = idle; s.inch = 1; eq(cmd("$J X1 F0.1", &s), "the controller's unit mode is inches or unknown"); eq(cmd("$X", &s), NULL);
    s.inch = -1; eq(cmd("$J X1 F0.1", &s), "the controller's unit mode is inches or unknown");
    assert(!z1p_jog_refusal(&idle) && !z1p_manual_refusal(&idle));
    eq(z1p_manual_refusal(&nomach), "No machine"); eq(z1p_manual_refusal(&running), "A program is being sent or played");

    // Queries the app sends that do not count as commands.
    assert(z1p_is_pilot_query(Z1F_CTRL_SINGLE, (const uint8_t *)"?", 1));
    assert(z1p_is_pilot_query(Z1F_CTRL_MULTI, (const uint8_t *)"diagnose\n", 9));
    assert(!z1p_is_pilot_query(Z1F_CTRL_MULTI, (const uint8_t *)"$X", 2));
    assert(!z1p_is_pilot_query(Z1F_CTRL_SINGLE, (const uint8_t *)"!", 1));

    // The screen's own jogs.
    char j[32];
    assert(z1p_jog_command('X', -0.1f, 0.1f, j, sizeof(j)) && !strcmp(j, "$J X-0.1 F0.1"));
    assert(z1p_jog_command('Z', 10, 0.25f, j, sizeof(j)) && !strcmp(j, "$J Z10 F0.25"));
    assert(z1p_jog_command('Y', 1, 0.02f, j, sizeof(j)) && !strcmp(j, "$J Y1 F0.02"));
    assert(!z1p_jog_command('X', 25, 0.1f, j, sizeof(j)));

    // Unit mode from the status report's C field (whole field only).
    z1_status_t r;
    const char *mm = "<Idle|MPos:0,0,0,0,0|C:4,1,0,1>", *in = "<Idle|MPos:0,0,0,0,0|C:4,1,1,1>", *part = "<Idle|C:4>";
    assert(z1_status_parse(mm, strlen(mm), &r) && r.inch == 0);
    assert(z1_status_parse(in, strlen(in), &r) && r.inch == 1);
    assert(z1_status_parse(part, strlen(part), &r) && r.inch == -1);
    // Machine diagnostics: what Makera's Diagnose page sends, and when.
    eq(cmd("diagnose", &running), NULL);                          // read-only, even mid-program
    eq(cmd("diagnose", &nomach), "no machine");
    const char *on[] = {"M821", "M831", "M801 S20", "M811 S100", "M851 S1", "M3 S10000", "M331.4"};
    const char *off[] = {"M5", "M802", "M812", "M822", "M832", "M852", "M332.4"};
    z1p_state_t app_now = st(true, true, -1, false);
    app_now.last_pilot_command_age_ms = 100;
    for (int i = 0; i < 7; i++) {
        eq(cmd(on[i], &idle), NULL);
        eq(cmd(off[i], &idle), NULL);
        eq(cmd(off[i], &app_now), NULL);                         // off is fine while the app works,
        eq(cmd(on[i], &app_now), "The app has just sent a command");      // on is not,
        eq(cmd(off[i], &running), "a program is being sent or played");   // and neither during a program
        eq(cmd(off[i], &sending), "a program is being sent or played");
        eq(cmd(on[i], &running), "A program is being sent or played");
    }
    const char *bad_diag[] = {"M801 S0", "M801 S101", "M811 S-5", "M3 S14001", "M3 S0", "M3", "M801", "M3 S1000 M8",
                         "M851 S50.5", "M7", "M321", "M322", "M6 T0"};
    for (size_t i = 0; i < sizeof(bad_diag) / sizeof(bad_diag[0]); i++) eq(cmd(bad_diag[i], &idle), "command not allowed");
    // The spindle: Idle only, and never with the probe or the laser module in it.
    z1p_state_t alarm = idle, probe = idle, laser = idle, bit = idle;
    alarm.machine_state = Z1_ST_ALARM; probe.tool = Z1_TOOL_PROBE; laser.tool = Z1_TOOL_LASER; bit.tool = 3;
    eq(cmd("M821", &alarm), NULL);
    eq(cmd("M3 S8000", &alarm), "The spindle needs Idle: unlock first");
    eq(cmd("M3 S8000", &probe), "The probe is in the spindle");
    z1p_state_t probe3d = idle; probe3d.tool = Z1_TOOL_3D_PROBE;
    eq(cmd("M3 S8000", &probe3d), "The 3D probe is in the spindle");
    eq(cmd("M831", &probe3d), NULL);
    eq(cmd("M3 S8000", &laser), "The laser module is in the spindle");
    eq(cmd("M3 S8000", &bit), NULL);
    // The laser pulse (test mode): laser module in, laser mode, Idle; off like any output.
    z1p_state_t lz = laser; lz.laser_mode = true;
    eq(cmd("M323", &lz), NULL);
    eq(cmd("M323", &laser), "Laser mode is off: switch to it in the app");
    eq(cmd("M323", &idle), "The laser module is not in the spindle");
    z1p_state_t lz_alarm = lz; lz_alarm.machine_state = Z1_ST_ALARM;
    eq(cmd("M323", &lz_alarm), "The laser needs Idle: unlock first");
    z1p_state_t lz_run = lz; lz_run.program_running = true;
    eq(cmd("M323", &lz_run), "A program is being sent or played");
    eq(cmd("M324", &lz), NULL); eq(cmd("M324", &idle), NULL);
    eq(cmd("M323 S50", &lz), "command not allowed"); eq(cmd("M325 S100", &lz), "command not allowed");
    eq(cmd("M831", &probe), NULL);                                // the probe laser is how the probe is tested
    eq(cmd("M5", &probe), NULL);

    // The diagnose reply.
    z1_diag_t d;
    const char *z1 = "{S:1,10000,0,0,21,19|L:0,0|V:1,20,0,0,1,60|F:0,0|G:1|T:1|C:0|E:0,1,0,1,0,1|P:1,0|I:0}\n";
    assert(z1_diag_parse(z1, strlen(z1), &d));
    assert(d.spindle_on && d.spindle_rpm == 10000 && d.spindle_temp == 21 && d.power_temp == 19);
    assert(d.power_fan_on && d.power_fan == 20 && d.has_v_ext && d.ext_out_on && d.ext_out == 60 && !d.ext_in);
    assert(!d.spindle_fan_on && d.light_on && d.probe_laser_on && !d.charger_on);
    assert(!d.x_limit && d.y_limit && !d.z_limit && d.a_limit && d.cover && d.probe && !d.calibrate && !d.estop);
    const char *fourth = "{S:0,0|E:0,0,0,0,0,0,1,0|P:0,1|I:1}";
    assert(z1_diag_parse(fourth, strlen(fourth), &d) && d.a_limit && d.has_a && d.calibrate && d.estop);
    assert(!z1_diag_parse("<Idle>", 6, &d) && !z1_diag_parse("{}", 2, &d));
    puts("policy all ok");
    return 0;
}
