// Host checks of z1_policy.c: the cases of Chris (didlawowo)'s test_policy.py for his
// OpenSpindle Pi panel (MIT), in C, plus the quiet, rest, Idle and unit rules.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "z1_policy.h"
#include "z1_frame.h"

static z1p_state_t st(bool linked, bool pilot, int32_t xfer, bool running)
{
    return (z1p_state_t){ .machine_linked = linked, .pilot_connected = pilot, .last_transfer_age_ms = xfer,
                          .last_pilot_command_age_ms = -1, .program_running = running,
                          .machine_state = Z1_ST_IDLE, .status_age_ms = 0, .inch = 0 };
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
                         "G0 X10", "M3 S1000", "play /sd/x.nc", "$J A1 F0.1", "$J X1 F0.12345", "$J X1F0.1", "$J X. F0.1"};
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
    puts("policy all ok");
    return 0;
}
