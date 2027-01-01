// See sensors.h.
//
// Sharp does not publish the distance sensor's registers. The set-up values and what the
// two results mean are from xorbit's MIT-licensed driver, found by experiment:
// https://github.com/xorbit/GP2AP03VT00F_Arduino. It gives a coarse result (about 70 mm a
// step, 3 at contact) and a fine one (about 0.7 mm a step near the sensor). The millimeters
// here are made from those two figures and are rough: slots are taught, not measured.
// The color sensor follows Lite-On's datasheet.
#include "sensors.h"
#include "bay.h"
#include "shelf_proto.h"
#include "slot_sense.h"
#include <Wire.h>

#define TOF    0x29
#define COLOR  0x53

static TwoWire s_i2c2(PB11, PB10);
static TwoWire *const s_bus[2] = {&Wire, &s_i2c2};
static bool s_tof[2], s_color[2], s_running[2];
static uint32_t s_started[2];
static uint8_t s_raw[2][3], s_miss[2];
static uint32_t s_blink_at[2], s_blink_ms[2];   // since when, and how long. 0: not
static bool s_hurry[2];
static uint32_t s_test_at, s_test_ms;      // trying out: since when, and how long. 0: not
static uint8_t s_test;                     // the white lights held lit meanwhile
static bool s_lit;                         // blinking, and on now
static bool s_hold;                        // no distance readings while a white light is on

static bool wr(int s, uint8_t dev, uint8_t reg, uint8_t v)
{
    s_bus[s]->beginTransmission(dev);
    s_bus[s]->write(reg);
    s_bus[s]->write(v);
    return s_bus[s]->endTransmission() == 0;
}
static bool rd(int s, uint8_t dev, uint8_t reg, uint8_t *d, uint8_t n)
{
    s_bus[s]->beginTransmission(dev);
    s_bus[s]->write(reg);
    if (s_bus[s]->endTransmission() != 0) return false;
    if (s_bus[s]->requestFrom(dev, n) != n) return false;
    for (uint8_t i = 0; i < n; i++) d[i] = (uint8_t)s_bus[s]->read();
    return true;
}

static bool tof_setup(int s)
{
    static const uint8_t init[][2] = {
        {0x2B, 0x03}, {0x02, 0x34}, {0x03, 0x00}, {0x04, 0x0F}, {0x05, 0x0C}, {0x06, 0x6F}, {0x07, 0xDF},
        {0x0D, 0x82}, {0x0E, 0x02}, {0x11, 0xAD}, {0x12, 0x00}, {0x13, 0x15}, {0x14, 0x14}, {0x15, 0x01},
        {0x1A, 0xAA}, {0x1B, 0xAA}, {0x1C, 0xAA}, {0x1D, 0xAA}, {0x1E, 0xF4}, {0x1F, 0xF7}, {0x28, 0x84},
        {0x2A, 0x0B}, {0x43, 0xD0}, {0x45, 0x04}, {0x47, 0x00}, {0x4D, 0x06}, {0x4E, 0x3E},
    };
    uint8_t id = 0;
    if (!wr(s, TOF, 0x02, 0x01) || !wr(s, TOF, 0x00, 0x80)) return false;
    delay(2);
    wr(s, TOF, 0x00, 0x00);
    wr(s, TOF, 0x2E, 0x00);
    if (!rd(s, TOF, 0x41, &id, 1) || id != 0x2F) { logf("slot %d distance sensor: id %02X, not 2F", s, id); return false; }
    for (auto &r : init) if (!wr(s, TOF, r[0], r[1])) return false;
    return true;
}

// Each register's other value in https://github.com/sharpsensoruser/sharp-sensor-demos (GP2AP02VT00F), a chip
// with the same id: its short range, which has the laser weaker, and two it has commented out.
static uint8_t s_look, s_set_n[2], s_set[2][10][2], s_out[SP_TOF_LEN];
static bool s_looked, s_apply[2];
void tof_look(int s) { s_look |= 1 << s; }
bool tof_set(int s, uint8_t reg, uint8_t v)
{
    static const uint8_t may[][2] = {
        {0x04, 0x07}, {0x06, 0x67}, {0x14, 0x28}, {0x43, 0xC0}, {0x47, 0x20},
        {0x11, 0x98}, {0x1A, 0x75}, {0x1B, 0x57}, {0x1C, 0x75}, {0x1D, 0x57},
    };
    bool ok = false;
    for (auto &m : may) ok = ok || (m[0] == reg && m[1] == v);
    if (!ok) return false;
    for (int i = 0; i < s_set_n[s]; i++) if (s_set[s][i][0] == reg) return true;
    s_set[s][s_set_n[s]][0] = reg;
    s_set[s][s_set_n[s]++][1] = v;
    return s_apply[s] = true;
}
void tof_reset(int s) { s_set_n[s] = 0; s_apply[s] = true; }
const uint8_t *tof_looked() { bool l = s_looked; s_looked = false; return l ? s_out : nullptr; }
static void look(int s)
{
    memset(s_out, 0, sizeof(s_out));
    s_out[0] = (uint8_t)s;
    for (int r = 0; r < SP_TOF_REGS; r += 16) rd(s, TOF, (uint8_t)r, s_out + 2 + r, 16);
    for (int i = 0; i < SP_TOF_DATA; i++) {
        uint8_t d[3] = {0};
        if (!wr(s, TOF, 0x38, (uint8_t)i) || !rd(s, TOF, 0x38, d, 3)) break;
        memcpy(s_out + 2 + SP_TOF_REGS + i * 2, d + 1, 2);
    }
    s_look &= ~(1 << s);
    s_looked = true;
}

static bool color_setup(int s)
{
    uint8_t id = 0, st;
    if (!rd(s, COLOR, 0x06, &id, 1) || (id & 0xF0) != 0xC0) { logf("slot %d color sensor: id %02X, not C2", s, id); return false; }
    rd(s, COLOR, 0x07, &st, 1);
    return wr(s, COLOR, 0x04, 0x22) && wr(s, COLOR, 0x05, 0x01) && wr(s, COLOR, 0x00, 0x00);   // 18 bit, 100 ms, x3
}

void sensors_begin()
{
    for (int s = 0; s < 2; s++) {
        digitalWrite(PIN_WHITE[s], HIGH);
        pinMode(PIN_WHITE[s], OUTPUT_OPEN_DRAIN);
        digitalWrite(PIN_WHITE[s], HIGH);
        pinMode(PIN_TOF_EN[s], OUTPUT);
        digitalWrite(PIN_TOF_EN[s], LOW);
    }
    delay(5);
    for (int s = 0; s < 2; s++) digitalWrite(PIN_TOF_EN[s], HIGH);
    delay(200);                            // its start-up time is not published
    Wire.setSDA(PB7);
    Wire.setSCL(PB6);
    for (int s = 0; s < 2; s++) {
        s_bus[s]->begin();
        s_bus[s]->setClock(400000);
        s_tof[s] = tof_setup(s);
        s_color[s] = color_setup(s);
    }
}

bool tof_ok(int s) { return s_tof[s]; }
void tof_hurry(int s, bool on) { s_hurry[s] = on; }
bool color_ok(int s) { return s_color[s]; }
void tof_raw(int s, uint8_t *st, uint8_t *c, uint8_t *f) { *st = s_raw[s][0]; *c = s_raw[s][1]; *f = s_raw[s][2]; }

static bool result(int s, uint8_t what, uint8_t *v)
{
    uint8_t d[2];
    if (!wr(s, TOF, 0x38, what) || !rd(s, TOF, 0x38, d, 2)) return false;
    *v = d[1];
    return true;
}

bool tof_light(int s, uint16_t v[SS_LIGHT_BINS])
{
    static const uint8_t at[SS_LIGHT_BINS] = SS_LIGHT_AT;
    for (int i = 0; i < SS_LIGHT_BINS; i++) {
        uint8_t d[3];
        if (!wr(s, TOF, 0x38, at[i]) || !rd(s, TOF, 0x38, d, 3)) return false;
        v[i] = (uint16_t)(d[1] | d[2] << 8);
    }
    return true;
}

// The results the distance is worked out from: 40 of them at 0.3 ms each, so some at a time. They stand until the next
// reading starts, which waits for them a little (FINE_WAIT_MS): with only the 30 ms between two readings they were never
// all read on a real board.
static uint16_t s_fine[2][2][SS_FINE_BINS];
static uint8_t s_fine_at[2];               // the next one, from 1. 0: none wanted
static bool s_fine_after[2];               // the reading after them is not to be believed
#define FINE_WAIT_MS 160u                  // from the start of the reading they are of
void tof_fine(int s) { s_fine_at[s] = 1; s_fine_after[s] = true; }
bool tof_fine_poll(int s, int16_t *out)
{
    static const uint8_t at[SS_FINE_BINS] = SS_FINE_AT;
    for (int k = 0; k < 10 && s_fine_at[s]; k++) {
        int i = s_fine_at[s] - 1;
        uint8_t d[3], ref = i >= SS_FINE_BINS;
        if (ref) i -= SS_FINE_BINS;
        if (!wr(s, TOF, 0x38, (uint8_t)(at[i] + (ref ? SS_FINE_REF : 0))) || !rd(s, TOF, 0x38, d, 3)) { s_fine_at[s] = 0; return false; }
        s_fine[s][ref][i] = (uint16_t)(d[1] | d[2] << 8);
        if (++s_fine_at[s] <= 2 * SS_FINE_BINS) continue;
        s_fine_at[s] = 0;
        return ss_center(s_fine[s][0], s_fine[s][1], out);
    }
    return false;
}

bool tof_poll(int s, uint16_t *mm)
{
    if (!s_tof[s]) return false;
    uint32_t now = millis();
    if (!s_running[s]) {
        if (s_hold || s_lit || now - s_started[s] < (s_hurry[s] ? 32u : 60u)) return false;
        if (s_fine_at[s] && !s_hurry[s] && now - s_started[s] < FINE_WAIT_MS) return false;
        if (s_apply[s]) {
            s_apply[s] = false;
            tof_setup(s);
            for (int i = 0; i < s_set_n[s]; i++) wr(s, TOF, s_set[s][i][0], s_set[s][i][1]);
        }
        s_started[s] = now;
        s_fine_at[s] = 0;
        s_running[s] = wr(s, TOF, 0x01, 0x0D) && wr(s, TOF, 0x00, 0x80);
        if (!s_running[s] && ++s_miss[s] > 20) s_tof[s] = false;
        return false;
    }
    if (now - s_started[s] < 30) return false;
    uint8_t flag = 0;
    if (!rd(s, TOF, 0x01, &flag, 1) || !(flag & 0x02)) {
        if (now - s_started[s] > 200) {
            s_running[s] = false;
            if (++s_miss[s] > 20) { logf("slot %d distance sensor stopped answering", s); s_tof[s] = false; }
        }
        return false;
    }
    s_running[s] = false;
    s_miss[s] = 0;
    // The chip marks the reading that follows them as a poor one, every time, and too little light is in it: it would
    // count as the spool moving, and the fine readings were thrown away for it. It is left out.
    if (s_fine_after[s]) { s_fine_after[s] = false; return false; }
    uint8_t *r = s_raw[s];
    if (!rd(s, TOF, 0x2E, &r[0], 1) || !result(s, 100, &r[1]) || !result(s, 110, &r[2])) return false;
    if (s_look & 1 << s && !s_looked) look(s);
    // 0x10 ("WAF" in the driver) is set on every reading of the r1.0 boards, good ones too.
    if (r[0] & ~0x10) *mm = SS_NONE;                           // too little light back, or too much around
    // The fine one counts whatever the coarse one says: spools at 50 to 70 mm read a coarse 5. It stops at 115.
    else if (r[2] < 115 || r[1] <= 4) *mm = (uint16_t)(r[2] * 7 / 10);
    else *mm = (uint16_t)((r[1] - 3) * 70);
    return true;
}

static bool sample(int s, uint32_t v[4], uint32_t ms = 100)
{
    uint8_t st, d[12];
    if (!wr(s, COLOR, 0x00, 0x06)) return false;               // writing this starts afresh
    uint32_t t = millis();
    wait_ms(ms + 10);
    for (;;) {
        if (rd(s, COLOR, 0x07, &st, 1) && (st & 0x08)) break;
        if (millis() - t > ms + 300) return false;
        wait_ms(5);
    }
    if (!rd(s, COLOR, 0x0A, d, 12)) return false;
    static const uint8_t from[4] = {2, 1, 3, 0};               // the chip's order is ir, g, r, b
    for (int i = 0; i < 4; i++) {
        const uint8_t *p = d + from[i] * 3;
        v[i] = p[0] | (p[1] << 8) | ((uint32_t)(p[2] & 0x0F) << 16);
    }
    return true;
}

#define BLINK_MS     500
#define BLINK_LIT_MS 150                   // dark for long enough to read both distances
void white_off()
{
    for (int s = 0; s < 2; s++) digitalWrite(PIN_WHITE[s], HIGH);
    s_lit = false;
}
void white_blink(uint8_t slots, uint8_t seconds)
{
    for (int s = 0; s < 2; s++) if (slots & (1 << s)) { s_blink_at[s] = millis(); s_blink_ms[s] = seconds * 1000u; }
}
bool white_blinking(bool *lit) { *lit = s_lit; return s_blink_ms[0] || s_blink_ms[1]; }
void white_test(uint8_t slots, uint8_t seconds)
{
    s_test = slots;
    s_test_at = millis();
    s_test_ms = seconds * 1000u;
}
bool white_testing()
{
    if (s_test_ms && millis() - s_test_at >= s_test_ms) s_test_ms = 0;
    return s_test_ms;
}
void white_poll()
{
    if (s_hold) return;                                        // a color is being measured
    uint32_t now = millis();
    if (white_testing()) {
        for (int s = 0; s < 2; s++) digitalWrite(PIN_WHITE[s], s_test & (1 << s) ? LOW : HIGH);
        s_lit = false;
        return;
    }
    for (int s = 0; s < 2; s++) if (s_blink_ms[s] && now - s_blink_at[s] >= s_blink_ms[s]) s_blink_ms[s] = 0;
    bool lit = (s_blink_ms[0] || s_blink_ms[1]) && now % BLINK_MS < BLINK_LIT_MS;
    if (lit && !s_lit && (s_running[0] || s_running[1])) return;   // let a distance reading finish
    for (int s = 0; s < 2; s++) digitalWrite(PIN_WHITE[s], lit && s_blink_ms[s] ? LOW : HIGH);
    s_lit = lit;
}

bool color_try(int s, uint8_t how, bool laser, uint32_t lit[4], uint32_t dark[4])
{
    if (!s_color[s] || how >> 4 > 4 || (how & 15) > 4) return false;
    uint32_t ms = 400 >> (how >> 4);
    bool was = s_hurry[s];
    s_hold = true;
    white_off();
    wait_ms(60);
    bool ok = wr(s, COLOR, 0x04, (uint8_t)((how & 0x70) | 2)) && wr(s, COLOR, 0x05, how & 7) && sample(s, dark, ms);
    if (laser) { s_hold = false; s_hurry[s] = true; } else digitalWrite(PIN_WHITE[s], LOW);
    wait_ms(10);
    ok = ok && sample(s, lit, ms);
    digitalWrite(PIN_WHITE[s], HIGH);
    wr(s, COLOR, 0x00, 0x00);
    wr(s, COLOR, 0x04, 0x22);
    wr(s, COLOR, 0x05, 0x01);
    s_hold = false;
    s_hurry[s] = was;
    return ok;
}

bool color_read(int s, uint32_t out[4], uint32_t dark[4])
{
    if (!s_color[s]) return false;
    uint32_t lit[4];
    s_hold = true;
    white_off();
    wait_ms(60);                                               // let a distance reading finish
    bool ok = sample(s, dark);
    digitalWrite(PIN_WHITE[s], LOW);
    wait_ms(10);
    ok = ok && sample(s, lit);
    digitalWrite(PIN_WHITE[s], HIGH);
    wr(s, COLOR, 0x00, 0x00);
    s_hold = false;
    for (int i = 0; ok && i < 4; i++) out[i] = lit[i] > dark[i] ? lit[i] - dark[i] : 0;
    return ok;
}
