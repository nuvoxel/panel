// NuVoxel Shelf bay board: reads the tags and sensors of two slots and tells the
// controller over CAN. It decides nothing about spools. See ../README.md.
#include "bay.h"
#include "can.h"
#include "sensors.h"
#include "settings.h"
#include "shelf_proto.h"
#include "slot_sense.h"
#include "swd.h"
#include "tags.h"
#include <IWatchdog.h>
#include <stdarg.h>

static uint8_t  s_node;                    // 0: no number yet
static uint32_t s_uid;                     // from the chip's own id
static uint8_t  s_reset;
static bool     s_passing, s_last;
static slot_sense_t s_slot[2];
static uint16_t s_mm[2] = {SS_NONE, SS_NONE};
static bool     s_state_due;
static uint32_t s_turn_at;                 // the last SP_CMD_TURN, 0: none yet
static bool     s_my_turn;
static ss_cal_t s_learned;                 // from the controller, for a slot that was not taught
static bool     s_busy = true;             // service() must not run now: set-up, or in the middle of something

// Asked for over the bus, done in loop(): they take long, or use the reader.
static volatile int8_t s_do_color = -1, s_do_clone = -1;

// ── sending ──────────────────────────────────────────────────────────────────
void send_msg(uint8_t type, const uint8_t *p, uint16_t len)
{
    if (!s_node) return;
    sp_tx_t t;
    uint8_t d[8];
    int n;
    bool was = s_busy;
    s_busy = true;                         // no other message in between this one's frames
    sp_tx_begin(&t, type, p, len);
    while ((n = sp_tx_next(&t, d)) > 0) if (!can_send(SP_ID(SP_K_MSG_UP, s_node), false, d, (uint8_t)n)) break;
    s_busy = was;
}

void logf(const char *fmt, ...)
{
    char b[96];
    va_list a;
    va_start(a, fmt);
    int n = vsnprintf(b, sizeof(b), fmt, a);
    va_end(a);
    if (n >= (int)sizeof(b)) n = sizeof(b) - 1;
    Serial.println(b);
    send_msg(SP_MSG_LOG, (const uint8_t *)b, (uint16_t)n);
}

static void ack(uint8_t cmd, uint8_t result, uint8_t arg = 0)
{
    uint8_t d[8] = {cmd, result, arg, SP_BAY_FW, (uint8_t)s_uid, (uint8_t)(s_uid >> 8), (uint8_t)(s_uid >> 16), (uint8_t)(s_uid >> 24)};
    if (s_node) can_send(SP_ID(SP_K_ACK, s_node), false, d, 8);
}

static void send_state()
{
    sp_state_t s = {};
    for (int i = 0; i < 2; i++) {
        if (s_slot[i].known && s_slot[i].occupied) s.flags |= SP_S_OCC(i);
        if (tof_ok(i)) s.sensors |= SP_N_TOF(i);
        if (color_ok(i)) s.sensors |= SP_N_COLOR(i);
        if (g_set.cal[i].full_mm || g_set.cal[i].empty_mm) s.sensors |= SP_N_CAL(i);
        s.mm[i] = s_mm[i];
    }
    if (tags_ok()) s.flags |= SP_S_NFC;
    if (digitalRead(PIN_LOOP_DET) == LOW) s.flags |= SP_S_LOOP;
    if (s_last) s.flags |= SP_S_LAST;
    s.tags = (uint8_t)tags_count();
    s.fw = SP_BAY_FW;
    uint8_t d[8];
    sp_state_pack(&s, d);
    can_send(SP_ID(SP_K_STATE, s_node), false, d, 8);
}

// ── what the slots go by ─────────────────────────────────────────────────────
static bool sense_set(int i, bool keep)    // keep: the limits change, the spool in it did not
{
    slot_sense_t was = s_slot[i];
    const ss_cal_t *k = &g_set.cal[i];
    bool ok = ss_init(&s_slot[i], k->full_mm || k->empty_mm ? k : &s_learned);
    if (keep) { s_slot[i].known = was.known; s_slot[i].occupied = was.occupied; }
    return ok;
}
static void send_cal()
{
    uint8_t d[SP_CAL_LEN];
    for (int i = 0; i < 2; i++) {
        const uint16_t v[2] = {g_set.cal[i].empty_mm, g_set.cal[i].full_mm};
        memcpy(d + i * 4, v, 4);
    }
    send_msg(SP_MSG_CAL, d, sizeof(d));
}

// ── the wire to the next board ───────────────────────────────────────────────
static void pass(bool on)
{
    s_passing = on;
    if (on) { digitalWrite(PIN_DIO_OUT, LOW); pinMode(PIN_DIO_OUT, OUTPUT); }
    else pinMode(PIN_DIO_OUT, INPUT);
}
// A next board's pull-up holds the line high against our 100k. With nothing there the antenna's
// field gets into the line, so one look proves nothing: it has to be high nearly all the time.
static bool next_there()
{
    int high = 0;
    for (int i = 0; i < 40; i++) {
        if (digitalRead(PIN_DIO_OUT) == HIGH) high++;
        delayMicroseconds(50);
    }
    return high >= 34;
}
static void end_resistor()
{
    if (s_passing) return;
    static bool first = true;
    static uint32_t high;                  // since when
    static uint8_t low;                    // looks in a row
    bool there = next_there();
    if (first) { first = false; s_last = !there; }
    else if (!there) { if (low < 2) low++; if (low == 2) { high = 0; s_last = true; } }
    else {
        low = 0;
        if (!high) high = millis() | 1;
        else if (millis() - high > 3000) s_last = false;
    }
    digitalWrite(PIN_TERM_ON, s_last ? HIGH : LOW);
}

// ── commands ─────────────────────────────────────────────────────────────────
static void calibrate(uint8_t slot, uint8_t what)
{
    if (slot > 1 || what > SP_CAL_CLEAR) { ack(SP_CMD_CALIBRATE, SP_E_ARG, slot); return; }
    if (what != SP_CAL_CLEAR && !tof_ok(slot)) { ack(SP_CMD_CALIBRATE, SP_E_SENSOR, slot); return; }
    uint8_t st, c, f;
    tof_raw(slot, &st, &c, &f);
    logf("slot %d taught %s at %u (status %02X, coarse %u, fine %u)", slot, what == SP_CAL_FULL ? "full" : what == SP_CAL_EMPTY ? "empty" : "nothing", s_mm[slot], st, c, f);
    ss_cal_t *k = &g_set.cal[slot];
    if (what == SP_CAL_CLEAR) *k = {};
    else {
        uint16_t mm = s_mm[slot] ? s_mm[slot] : 1;
        if (what == SP_CAL_FULL && mm == SS_NONE) { ack(SP_CMD_CALIBRATE, SP_E_SENSOR, slot); return; }
        (what == SP_CAL_FULL ? k->full_mm : k->empty_mm) = mm;
    }
    bool apart = sense_set(slot, false);
    ack(SP_CMD_CALIBRATE, !settings_save() ? SP_E_FLASH : apart ? SP_OK : SP_E_ARG, slot);
    send_cal();
}

static int s_try[3] = {-1};                 // SP_TOF_LIGHT
static void command(const uint8_t *d, uint8_t n, bool mine, bool picked)
{
    switch (d[0]) {
    case SP_CMD_ENUM_BEGIN: s_node = 0; pass(false); break;
    case SP_CMD_ASSIGN:
        if (n < 2 || (s_node && s_node != d[1]) || d[1] < 1 || d[1] > SP_NODES || !picked) break;
        s_node = d[1];
        ack(SP_CMD_ASSIGN, SP_OK, SP_ASSIGN_ARG(SP_TYPE_BAY, next_there()));
        break;
    case SP_CMD_PASS: if (mine && n > 1) { pass(d[1]); ack(SP_CMD_PASS, SP_OK); } break;
    case SP_CMD_ENUM_END: pass(false); s_state_due = true; break;
    case SP_CMD_RESCAN: tags_rescan(); break;
    case SP_CMD_RESEND: if (mine) { tags_resend(nullptr); send_cal(); } break;
    case SP_CMD_DEFAULTS:
        if (n > 4) {
            uint16_t v[2];
            memcpy(v, d + 1, 4);
            if (v[0] == s_learned.empty_mm && v[1] == s_learned.full_mm) break;
            s_learned = {v[0], v[1]};
            for (int i = 0; i < 2; i++) sense_set(i, true);
        }
        break;
    case SP_CMD_READ: if (mine && n > 7) tags_resend(d + 1); break;
    case SP_CMD_CALIBRATE: if (mine && n > 2) calibrate(d[1], d[2]); break;
    case SP_CMD_COLOR: if (mine && n > 1 && d[1] < 2) s_do_color = (int8_t)d[1]; break;
    case SP_CMD_BLINK: if (mine && n > 2) { white_blink(d[1], d[2]); ack(SP_CMD_BLINK, SP_OK); } break;
    case SP_CMD_TURN: if (n > 1) { s_turn_at = millis() | 1; s_my_turn = s_node && d[1] == s_node; } break;
    case SP_CMD_SIGNAL: tags_signal(); break;
    case SP_CMD_TUNE: if (n > SP_TUNES) tags_tune(d + 1); break;
    case SP_CMD_TOF:
        if (!mine || n < 3 || d[1] > 1) break;
        if (d[2] == SP_TOF_LOOK) tof_look(d[1]);
        else if (d[2] == SP_TOF_RESET) tof_reset(d[1]);
        else if (d[2] == SP_TOF_LIGHT && n > 4) { s_try[0] = (int8_t)d[1]; s_try[1] = d[3]; s_try[2] = d[4]; }
        else if (n > 4) ack(SP_CMD_TOF, tof_set(d[1], d[3], d[4]) ? SP_OK : SP_E_ARG, d[3]);
        break;
    case SP_CMD_TEST: if (n > 2) white_test(d[1], d[2]); break;
    case SP_CMD_NO_KEYS: if (mine && n > 4) tags_no_keys(d + 1); break;
    case SP_CMD_CLONE: if (mine) s_do_clone = n > 1 && d[1] ? 1 : 0; break;
    case SP_CMD_REBOOT: NVIC_SystemReset(); break;
    }
}

// ── all the time ─────────────────────────────────────────────────────────────
void service()
{
    static uint32_t second, hello;
    static uint8_t down[SP_DOWN_MAX];
    static sp_rx_t rx = {down, sizeof(down), 0, 0, 0, 0, 0, false};
    if (s_busy) return;
    s_busy = true;
    IWatchdog.reload();
    CanFrame f;
    while (can_read(&f)) {
        if (f.ext || f.len < 1) continue;
        uint8_t to = SP_NODE(f.id);
        bool mine = s_node && to == s_node;
        if (!mine && to != 0) continue;
        if (SP_KIND(f.id) == SP_K_CMD) command(f.d, f.len, mine, f.picked);
        else if (SP_KIND(f.id) == SP_K_MSG_DOWN && mine && sp_rx_frame(&rx, f.d, f.len)) {
            if (rx.type == SP_MSG_KEYS && rx.len == SP_KEYS_LEN) tags_keys(down);
            else if (rx.type == SP_MSG_WRITE) tags_write(down, rx.len);
            memset(down, 0, sizeof(down));
        }
    }
    for (int i = 0; i < 2; i++) {
        uint16_t mm;
        static ss_still_t still[2];
        static uint8_t every[2];
        if (!tof_poll(i, &mm)) {
            int16_t v, mid;
            if (!tof_fine_poll(i, &v) || !ss_still(&still[i], v, &mid) || !s_node) continue;
            uint8_t d[SP_LEFT_LEN] = {(uint8_t)i, 0, (uint8_t)mid, (uint8_t)((uint16_t)mid >> 8)};
            send_msg(SP_MSG_LEFT, d, sizeof(d));
            continue;
        }
        uint16_t light[SS_LIGHT_BINS];
        bool lit = tof_light(i, light);
        if (tof_after_fine(i)) continue;
        if (lit) mm = ss_judge(&s_slot[i], mm, light);
        s_mm[i] = mm == SS_GONE ? SS_NONE : mm;
        if (ss_feed(&s_slot[i], mm)) s_state_due = true;
        tof_hurry(i, ss_leaving(&s_slot[i]));
        if (!s_slot[i].known || !s_slot[i].occupied || s_slot[i].run > 2) still[i].n = 0;  // not standing still: one odd reading is not that
        else if (s_mm[i] != SS_NONE && !(++every[i] & 7)) tof_fine(i);                       // twice a second
    }
    if (const uint8_t *t = s_node ? tof_looked() : nullptr) send_msg(SP_MSG_TOF, t, SP_TOF_LEN);
    white_poll();
    uint32_t now = millis();
    static uint32_t raw_at;
    if (s_node && white_testing() && now - raw_at >= 500) {
        raw_at = now;
        uint8_t d[SP_RAW_LEN] = {0};
        for (int i = 0; i < 2; i++) tof_raw(i, &d[1 + i * 3], &d[2 + i * 3], &d[3 + i * 3]);
        send_msg(SP_MSG_RAW, d, sizeof(d));
    }
    if (now - second >= 1000) { second = now; s_state_due = true; end_resistor(); }
    // Until both sensors have settled, a full slot would be reported empty.
    bool settled = (s_slot[0].known || !tof_ok(0)) && (s_slot[1].known || !tof_ok(1));
    if (s_node && s_state_due && settled) { s_state_due = false; send_state(); }
    if (!s_node && now - hello >= 1000) {
        hello = now;
        sp_hello_t h = {s_uid, SP_VERSION, SP_BAY_FW, (uint8_t)(!s_passing && next_there() ? SP_HELLO_F_NEXT : 0), s_reset};
        uint8_t d[8];
        sp_hello_pack(&h, d);
        can_send(SP_HELLO_ID(s_uid), true, d, 8);
    }
    // Steady: numbered and well. Slow blink: no controller. Fast: something on it does not work.
    bool well = tags_ok() && tof_ok(0) && tof_ok(1);
    bool lit;
    if (white_blinking(&lit)) digitalWrite(PIN_LED, !lit);              // somebody is looking for it
    else digitalWrite(PIN_LED, !(s_node && well ? true : s_node ? (now / 125) & 1 : now % 1000 < 100));
    s_busy = false;
}

// The core calls this in every delay(), and the reader's library in every wait: so slots are
// watched and the bus answered while the reader is slow, too.
extern "C" void yield(void) { service(); }

void wait_ms(uint32_t ms)
{
    uint32_t t = millis();
    do { service(); delay(1); } while (millis() - t < ms);
}

// ── programming the next board ───────────────────────────────────────────────
static void c_drive(bool on) { pinMode(PIN_DIO_OUT, on ? OUTPUT : INPUT); }
static void c_dio(bool l) { digitalWrite(PIN_DIO_OUT, l); }
static bool c_read() { return digitalRead(PIN_DIO_OUT); }
static void c_clk(bool l) { digitalWrite(PIN_CLK_OUT, l); }
static void c_us(uint32_t us) { if (us >= 5000) { IWatchdog.reload(); delay(us / 1000); } else delayMicroseconds(us); }
static void c_idle() { IWatchdog.reload(); }

static void clone(bool force)
{
    static const swd_pins_t pins = {c_drive, c_dio, c_read, c_clk, c_us, c_idle};
    white_off();
    s_busy = true;                         // service() looks at the same wires
    // Everything up to the last byte in use is this firmware.
    const uint8_t *me = (const uint8_t *)SWD_FLASH_BASE;
    uint32_t len = SWD_APP_MAX;
    while (len > 4 && me[len - 1] == 0xFF) len--;
    pinMode(PIN_CLK_OUT, OUTPUT);
    bool blank = false;
    // Whether one is there is for the wires to say: a blank board's line is not always high.
    bool there = next_there();
    swd_err_t e = swd_job(&pins, me, len, force, &blank);
    uint8_t r = SP_OK;
    if (e == SWD_OK && !blank && !force) r = SP_E_NOT_BLANK;
    if (e != SWD_OK) { r = e == SWD_VERIFY ? SP_E_VERIFY : e == SWD_NO_ANSWER && !there ? SP_E_NO_NEXT : SP_E_SWD; logf("next board: %s", swd_err_text(e)); }
    pinMode(PIN_CLK_OUT, INPUT);
    pinMode(PIN_DIO_OUT, INPUT);
    s_busy = false;
    ack(SP_CMD_CLONE, r, (uint8_t)e);
}

static void color_trial()
{
    int s = s_try[0];
    if (s < 0) return;
    s_try[0] = -1;
    uint32_t l[4] = {0}, k[4] = {0};
    bool ok = color_try(s, (uint8_t)s_try[1], s_try[2], l, k);
    logf("light %d %02X %d %d %lu %lu %lu %lu %lu %lu %lu %lu", s, s_try[1], s_try[2], ok, l[0], l[1], l[2], l[3], k[0], k[1], k[2], k[3]);
}

static void color(int slot)
{
    uint32_t v[4], dark[4];
    uint8_t m[SP_COLOR_LEN] = {(uint8_t)slot};
    if (!color_read(slot, v, dark)) { ack(SP_CMD_COLOR, SP_E_SENSOR, (uint8_t)slot); return; }
    if (white_testing()) {
        uint8_t r[SP_COLOR_LEN] = {1, (uint8_t)slot};
        memcpy(r + 2, dark, 16);
        send_msg(SP_MSG_RAW, r, sizeof(r));
    }
    memcpy(m + 2, v, 16);
    send_msg(SP_MSG_COLOR, m, sizeof(m));
}

void setup()
{
    s_reset = (uint8_t)(RCC->CSR >> 24);
    __HAL_RCC_CLEAR_RESET_FLAGS();
    s_uid = HAL_GetUIDw0() ^ (HAL_GetUIDw1() * 2654435761u) ^ (HAL_GetUIDw2() * 40503u);
    digitalWrite(PIN_LED, HIGH);
    pinMode(PIN_LED, OUTPUT);
    pinMode(PIN_ID_IN, INPUT);
    pinMode(PIN_DIO_OUT, INPUT);
    pinMode(PIN_CLK_OUT, INPUT);
    pinMode(PIN_LOOP_DET, INPUT);
    digitalWrite(PIN_TERM_ON, LOW);
    pinMode(PIN_TERM_ON, OUTPUT);
    Serial.begin(115200);
    IWatchdog.begin(10000000);
    settings_load();
    can_begin();
    end_resistor();
    logf("NuVoxel Shelf bay board, firmware %d, id %08lX, reset %02X", SP_BAY_FW, (unsigned long)s_uid, s_reset);
    for (int i = 0; i < 2; i++) sense_set(i, false);
    sensors_begin();
    tags_begin();
    s_busy = false;
}

void loop()
{
    service();
    if (s_do_clone >= 0) { bool f = s_do_clone; s_do_clone = -1; clone(f); }
    color_trial();
    if (s_do_color >= 0) { int s = s_do_color; s_do_color = -1; color(s); }
    if (s_turn_at && millis() - s_turn_at > SP_TURN_MS) s_turn_at = 0;
    if (!s_turn_at) {
        tags_poll();
        wait_ms(150);
    } else if (s_my_turn) {
        tags_poll();
        s_my_turn = false;
        ack(SP_CMD_TURN, SP_OK);
    } else wait_ms(1);
}
