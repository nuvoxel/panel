// swd.c against a simulated STM32F103: a model of its debug port, bit by bit, and of its
// flash controller (locked until unlocked, erased by page, 16-bit writes to erased cells).
#include "check.h"
#include "../../bay/common/swd.h"
#include <stdlib.h>
#include <string.h>
int g_fail, g_run;

static uint8_t flash[65536]; static int noise;
static uint32_t cr = 0x80, sr, ar, csw_, tar, sel, ctrl, rdbuff, dhcsr, demcr, dbgcr;
static int keys, resets, busy, wait_every, xfers, bad_erase, dead, break_after = -1, locked_chip;

static uint32_t rd(uint32_t a)
{
    if (a >= 0x08000000 && a < 0x08010000) { uint32_t v; memcpy(&v, flash + (a & 0xFFFC), 4); return v; }
    switch (a) {
    case 0xE000EDF0: return dhcsr & 1 ? (dhcsr & 3) | 0x00020000 : 0;
    case 0xE0042000: return 0x20036410;
    case 0x4002200C: if (busy) { busy--; return sr | 1; } return sr;
    case 0x40022010: return cr;
    case 0x4002201C: return locked_chip ? 2 : 0;
    }
    return 0;
}
static void wr(uint32_t a, uint32_t v)
{
    int half = (csw_ & 7) == 1;
    if (a >= 0x08000000 && a < 0x08010000) {
        if (noise && (!half || (cr & 0x81) != 1)) return;
        CHECK(half); CHECK((cr & 0x81) == 1); CHECK(noise || !busy);
        uint16_t h = (uint16_t)(v >> ((a & 2) * 8)), old;
        memcpy(&old, flash + (a & 0xFFFF), 2);
        if (old != 0xFFFF) { sr |= 4; return; }
        memcpy(flash + (a & 0xFFFF), &h, 2);
        return;
    }
    if (noise && half) return;
    CHECK(!half);
    switch (a) {
    case 0xE000EDF0: if (v >> 16 == 0xA05F) dhcsr = v & 0xFFFF; break;
    case 0xE000EDFC: demcr = v; break;
    case 0xE000ED0C: if (v == 0x05FA0004) { resets++; cr = 0x80; keys = 0; if (!(demcr & 1)) dhcsr &= ~2u; } break;
    case 0xE0042004: dbgcr = v; break;
    case 0x40022004: if (v == 0x45670123) keys = 1; else if (v == 0xCDEF89AB && keys == 1) cr &= ~0x80u; break;
    case 0x4002200C: sr &= ~v; break;
    case 0x40022014: ar = v; break;
    case 0x40022010:
        if (cr & 0x80) break;
        cr = v;
        if ((v & 0x42) == 0x42) { if (!bad_erase) memset(flash + (ar & 0xFC00), 0xFF, 1024); busy = 3; CHECK((ar & 0xFFFF) < SWD_APP_MAX); CHECK(dbgcr & 0x100); }
        break;
    }
}

// The wire. The target looks at SWDIO on each rising edge and changes it there.
static bool noisy(void) { static uint32_t x = 5; x = x * 1664525u + 1013904223u; return noise && (x >> 8) % (uint32_t)noise == 0; }
static bool clk_, host_drives, host_bit, tgt_bit = 1;
static int st, cnt, ones; static uint32_t sh; static uint8_t req; static uint32_t txv; static int ackv;
enum { S_RESET, S_IDLE, S_REQ, S_TURN, S_ACK, S_RDATA, S_RTURN, S_WTURN, S_WDATA };
static int par(uint32_t v) { return __builtin_parity(v); }
static void rise(void)
{
    if (dead) { tgt_bit = 1; return; }
    if (host_drives) { ones = host_bit ? ones + 1 : 0; if (ones >= 50) { st = S_RESET; return; } }
    switch (st) {
    case S_RESET: if (host_drives && !host_bit) st = S_IDLE; break;
    case S_IDLE: if (host_drives && host_bit) { st = S_REQ; sh = 1; cnt = 1; } break;
    case S_REQ:
        sh |= (uint32_t)host_bit << cnt++;
        if (cnt == 8) {
            req = (uint8_t)sh;
            if (!(req & 0x80) || (req & 0x40) || par((req >> 1) & 15) != ((req >> 5) & 1)) { st = S_RESET; tgt_bit = 1; break; }
            xfers++;
            ackv = wait_every && xfers % wait_every == 0 ? 2 : 1;
            if (break_after >= 0 && xfers > break_after) dead = 1;
            if (ackv == 1 && (req & 4)) {
                uint8_t a = (req >> 1) & 0xC;
                if (req & 2) { txv = rdbuff; rdbuff = a == 0xC ? rd(tar) : a == 4 ? tar : csw_; }
                else txv = a == 0 ? 0x1BA01477 : a == 4 ? ctrl | ((ctrl & 0x50000000) << 1) : rdbuff;
            }
            st = S_ACK; cnt = 0;
        }
        break;
    case S_ACK:                                        // this edge is the turnaround, then each ACK bit
        if (cnt < 3) { tgt_bit = (ackv >> cnt) & 1; cnt++; break; }
        cnt = 0;
        if (ackv != 1) { st = S_IDLE; tgt_bit = 1; CHECK(1); st = S_WTURN; cnt = -1; break; }
        if (req & 4) { st = S_RDATA; tgt_bit = txv & 1; cnt = 1; }
        else { st = S_WTURN; cnt = 0; }
        break;
    case S_RDATA:
        if (cnt < 32) tgt_bit = (txv >> cnt) & 1;
        else if (cnt == 32) tgt_bit = par(txv);
        else { st = S_RTURN; break; }
        cnt++;
        break;
    case S_RTURN: st = S_IDLE; if (host_drives && host_bit) { CHECK(noise); st = S_RESET; } break;
    case S_WTURN:
        if (cnt < 0) { st = S_IDLE; break; }
        st = S_WDATA; sh = 0; cnt = 0; /* fall through */
    case S_WDATA:
        if (!host_drives) break;                       // still turning round
        if (cnt < 32) { sh |= (uint32_t)host_bit << cnt; cnt++; break; }
        if (noise && host_bit != par(sh)) { st = S_RESET; tgt_bit = 1; break; }
        CHECK(host_bit == par(sh));
        {
            uint8_t a = (req >> 1) & 0xC;
            if (req & 2) { if (a == 0) csw_ = sh; else if (a == 4) tar = sh; else if (a == 0xC) wr(tar, sh); }
            else if (a == 4) ctrl = sh; else if (a == 8) sel = sh;
        }
        st = S_IDLE;
        break;
    }
}
static void p_drive(bool d) { host_drives = d; }
static void p_dio(bool l) { host_bit = l; }
static bool p_read(void) { CHECK(!host_drives); return tgt_bit; }
static void p_clk(bool l) { if (l && !clk_) { rise(); if (noisy()) rise(); } clk_ = l; }     // noise: one edge taken for two
static void p_us(uint32_t us) { (void)us; }
static const swd_pins_t pins = {p_drive, p_dio, p_read, p_clk, p_us, NULL};

static void fresh(uint8_t fill) { memset(flash, fill, sizeof(flash)); cr = 0x80; sr = keys = busy = dead = 0; dhcsr = demcr = dbgcr = 0; st = S_RESET; xfers = 0; ones = 0; tgt_bit = 1; break_after = -1; }

int main(void)
{
    static uint8_t img[41003];
    for (size_t i = 0; i < sizeof(img); i++) img[i] = (uint8_t)(rand() >> 3);
    memset(img + 5000, 0xFF, 3000);
    bool blank = false;

    for (wait_every = 0; wait_every <= 7; wait_every += 7) {
        fresh(0xFF);
        CHECK(swd_connect(&pins, &blank) == SWD_OK); CHECK(blank);
        CHECK(swd_program(&pins, img, sizeof(img)) == SWD_OK);
        CHECK(!memcmp(flash, img, sizeof(img)));
        int r = resets; swd_release(&pins); CHECK(resets == r + 1); CHECK(!(dhcsr & 2)); CHECK(!host_drives);
    }
    wait_every = 0;
    // Over an old firmware; the board's settings in the last page stay.
    fresh(0x5A);
    CHECK(swd_connect(&pins, &blank) == SWD_OK); CHECK(!blank);
    CHECK(swd_program(&pins, img, sizeof(img)) == SWD_OK);
    CHECK(!memcmp(flash, img, sizeof(img))); CHECK(flash[63 * 1024] == 0x5A && flash[65535] == 0x5A);
    // Pulled out half way: it must read as blank, so that it is found and done again.
    fresh(0x5A); CHECK(swd_connect(&pins, &blank) == SWD_OK); break_after = xfers + 30000;
    CHECK(swd_program(&pins, img, sizeof(img)) != SWD_OK); CHECK(flash[0] == 0xFF && flash[3] == 0xFF);
    dead = 0; st = S_RESET; break_after = -1; csw_ = 0;
    CHECK(swd_connect(&pins, &blank) == SWD_OK); CHECK(blank); CHECK(swd_program(&pins, img, sizeof(img)) == SWD_OK); CHECK(!memcmp(flash, img, sizeof(img)));

    fresh(0xFF); dead = 1; CHECK(swd_connect(&pins, &blank) == SWD_NO_ANSWER);
    fresh(0xFF); locked_chip = 1; CHECK(swd_connect(&pins, &blank) == SWD_LOCKED); locked_chip = 0;
    fresh(0x5A); bad_erase = 1; CHECK(swd_connect(&pins, &blank) == SWD_OK); CHECK(swd_program(&pins, img, 2048) != SWD_OK); bad_erase = 0;
    CHECK(swd_program(&pins, img, SWD_APP_MAX + 1) == SWD_TOO_BIG);
    // A poor cable: a bad bit in every so many thousand. It still gets there, runs, and keeps its settings.
    for (int k = 0; k < 12; k++) {
        fresh(k & 1 ? 0x5A : 0xFF); noise = 22000 + 6000 * k;
        CHECK(swd_job(&pins, img, sizeof(img), k & 1, &blank) == SWD_OK); CHECK(blank == !(k & 1)); CHECK(!memcmp(flash, img, sizeof(img))); CHECK(!(dhcsr & 3)); CHECK(flash[63 * 1024] == (k & 1 ? 0x5A : 0xFF));
        noise = 0;
    }
    // Not blank and not asked to: left as it is, and running.
    fresh(0x5A); CHECK(swd_job(&pins, img, sizeof(img), false, &blank) == SWD_OK); CHECK(!blank && flash[0] == 0x5A && !(dhcsr & 3));
    fresh(0xFF); dead = 1; CHECK(swd_job(&pins, img, sizeof(img), false, &blank) == SWD_NO_ANSWER);
    printf("swd: %d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
