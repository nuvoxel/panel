// See swd.h. ARM Debug Interface v5 (SW-DP, one AHB-AP) and the STM32F10x flash
// programming manual (PM0075).
#include "swd.h"
#include <stddef.h>

#define DP_IDCODE    0x0
#define DP_ABORT     0x0
#define DP_CTRL      0x4
#define DP_SELECT    0x8
#define DP_RDBUFF    0xC
#define AP_CSW       0x0
#define AP_TAR       0x4
#define AP_DRW       0xC
#define CSW_WORD     0x23000012u     // 32-bit, address counts up
#define CSW_HALF     0x23000001u     // 16-bit, one address

#define DHCSR        0xE000EDF0u
#define DEMCR        0xE000EDFCu
#define AIRCR        0xE000ED0Cu
#define DBGMCU_ID    0xE0042000u
#define DBGMCU_CR    0xE0042004u
#define FLASH_KEYR   0x40022004u
#define FLASH_SR     0x4002200Cu
#define FLASH_CR     0x40022010u
#define FLASH_AR     0x40022014u
#define FLASH_OBR    0x4002201Cu

static const swd_pins_t *P;

static uint32_t s_half = 1;                           // us for half a clock: longer after each fault, for a poor cable
static void clock_bit(void) { P->clk(false); P->delay_us(s_half); P->clk(true); P->delay_us(s_half); }
static void out_bits(uint32_t v, int n) { while (n--) { P->dio(v & 1); v >>= 1; clock_bit(); } }
static uint32_t in_bits(int n)
{
    uint32_t v = 0;
    for (int i = 0; i < n; i++) {
        P->clk(false); P->delay_us(s_half);
        if (P->dio_read()) v |= 1u << i;
        P->clk(true); P->delay_us(s_half);
    }
    return v;
}
static bool parity(uint32_t v) { v ^= v >> 16; v ^= v >> 8; v ^= v >> 4; v ^= v >> 2; v ^= v >> 1; return v & 1; }

static void line_reset(void)
{
    P->dio_drive(true);
    for (int i = 0; i < 2; i++) out_bits(0xFFFFFFFF, 28);
    out_bits(0, 4);
}

// One transfer. ACK: 1 OK, 2 WAIT, 4 FAULT, 7 nobody.
static int xfer(bool ap, bool read, uint8_t addr, uint32_t *v)
{
    int ack = 0;
    for (int tries = 0; tries < 50; tries++) {
        uint8_t a = (addr >> 2) & 3;
        uint8_t req = (uint8_t)(0x81 | (ap << 1) | (read << 2) | (a << 3));
        if (parity((uint32_t)(ap | (read << 1) | (a << 2)))) req |= 0x20;
        out_bits(req, 8);
        P->dio_drive(false);
        clock_bit();                                  // turnaround
        ack = (int)in_bits(3);
        if (ack == 1 && read) {
            uint32_t d = in_bits(32);
            bool pb = in_bits(1);
            clock_bit();
            P->dio_drive(true);
            out_bits(0, 8);
            if (pb != parity(d)) return 8;
            *v = d;
            return 1;
        }
        clock_bit();
        P->dio_drive(true);
        if (ack == 1) {
            out_bits(*v, 32);
            out_bits(parity(*v), 1);
            out_bits(0, 8);
            return 1;
        }
        if (ack != 2) break;
        P->delay_us(20);
    }
    if (ack == 4 || ack == 2) {                       // clear the sticky errors for the next try
        uint8_t req = 0x81;
        out_bits(req, 8);
        P->dio_drive(false); clock_bit(); (void)in_bits(3); clock_bit(); P->dio_drive(true);
        out_bits(0x1E, 32); out_bits(parity(0x1E), 1); out_bits(0, 8);
    }
    return ack;
}

static bool dp_w(uint8_t a, uint32_t v) { return xfer(false, false, a, &v) == 1; }
static bool dp_r(uint8_t a, uint32_t *v) { return xfer(false, true, a, v) == 1; }
static bool ap_w(uint8_t a, uint32_t v) { return xfer(true, false, a, &v) == 1; }

static uint32_t s_csw;
static bool csw(uint32_t v) { if (s_csw == v) return true; if (!ap_w(AP_CSW, v)) return false; s_csw = v; return true; }
// Reading RDBUFF waits for the write to reach memory, so a fault shows here, not later.
static bool settle(void) { uint32_t x; return dp_r(DP_RDBUFF, &x); }
static bool mem_w1(uint32_t a, uint32_t v) { return csw(CSW_WORD) && ap_w(AP_TAR, a) && ap_w(AP_DRW, v) && settle(); }
static bool mem_r1(uint32_t a, uint32_t *v)
{
    uint32_t x;
    return csw(CSW_WORD) && ap_w(AP_TAR, a) && xfer(true, true, AP_DRW, &x) == 1 && dp_r(DP_RDBUFF, v);
}
static bool mem_w16_1(uint32_t a, uint16_t v)
{
    return csw(CSW_HALF) && ap_w(AP_TAR, a) && ap_w(AP_DRW, (uint32_t)v << ((a & 2) * 8)) && settle();
}

// One bad bit and the two ends no longer agree on where they are. Start the wire over, the chip
// stays stopped, and do that one access again.
#define TRIES 8
static void resync(void)
{
    uint32_t id;
    if (s_half < 4) s_half++;
    line_reset();
    (void)dp_r(DP_IDCODE, &id);
    (void)dp_w(DP_ABORT, 0x1E);
    (void)dp_w(DP_SELECT, 0);
    s_csw = 0;
}
static bool mem_w(uint32_t a, uint32_t v) { for (int i = 0; i < TRIES; i++) { if (mem_w1(a, v)) return true; resync(); } return false; }
static bool mem_r(uint32_t a, uint32_t *v) { for (int i = 0; i < TRIES; i++) { if (mem_r1(a, v)) return true; resync(); } return false; }
static bool mem_w16(uint32_t a, uint16_t v)
{
    for (int i = 0; i < TRIES; i++) {
        uint32_t is;
        if (mem_w16_1(a, v)) return true;
        resync();
        P->delay_us(80);
        if (mem_r(a & ~3u, &is) && (uint16_t)(is >> ((a & 2) * 8)) == v) return true;     // it did arrive: a cell takes only one write
    }
    return false;
}

swd_err_t swd_connect(const swd_pins_t *p, bool *blank)
{
    P = p;
    s_csw = 0;
    uint32_t id = 0, v = 0;
    P->clk(true);
    line_reset();
    out_bits(0xFFFFFFFF, 32); out_bits(0xFFFFFFFF, 24);
    out_bits(0xE79E, 16);                             // JTAG to SWD
    line_reset();
    if (!dp_r(DP_IDCODE, &id) || id == 0 || id == 0xFFFFFFFF) return SWD_NO_ANSWER;
    if (!dp_w(DP_ABORT, 0x1E) || !dp_w(DP_SELECT, 0) || !dp_w(DP_CTRL, 0x50000000)) return SWD_FAULT;
    for (int i = 0;; i++) {
        if (!dp_r(DP_CTRL, &v)) return SWD_FAULT;
        if ((v & 0xA0000000) == 0xA0000000) break;
        if (i > 100) return SWD_FAULT;
        P->delay_us(100);
    }
    // Stop it, then reset it so that it stops at its first instruction with everything off.
    // Its watchdog must stand still while it is stopped, or it resets half way through.
    if (!mem_w(DHCSR, 0xA05F0003) || !mem_w(DEMCR, 1)) return SWD_FAULT;
    (void)mem_w1(AIRCR, 0x05FA0004);                  // the reset can cut its own answer short
    P->delay_us(20000);
    (void)dp_w(DP_ABORT, 0x1E);
    s_csw = 0;
    for (int i = 0;; i++) {
        if (mem_r(DHCSR, &v) && (v & 0x00020000)) break;
        if (i > 50) return SWD_FAULT;
        P->delay_us(1000);
    }
    if (!mem_w(DBGMCU_CR, 0x00000300)) return SWD_FAULT;
    if (!mem_r(DBGMCU_ID, &v)) return SWD_FAULT;
    uint32_t dev = v & 0xFFF;
    if (dev != 0x410 && dev != 0) return SWD_WRONG_CHIP;     // 0: some F103s answer nothing here (errata)
    if (!mem_r(FLASH_OBR, &v)) return SWD_FAULT;
    if (v & 2) return SWD_LOCKED;
    if (!mem_r(SWD_FLASH_BASE, &v)) return SWD_FAULT;
    if (blank) *blank = v == 0xFFFFFFFF;
    return SWD_OK;
}

static bool flash_wait(uint32_t *sr, int ms)
{
    for (int i = 0; i < ms * 10; i++) {
        if (!mem_r(FLASH_SR, sr)) return false;
        if (!(*sr & 1)) return true;
        P->delay_us(100);
    }
    return false;
}

static swd_err_t erase(uint32_t at)
{
    uint32_t v;
    if (!mem_w(FLASH_SR, 0x34) || !mem_w(FLASH_CR, 0x02) || !mem_w(FLASH_AR, SWD_FLASH_BASE + at) || !mem_w(FLASH_CR, 0x42)) return SWD_FAULT;
    return !flash_wait(&v, 100) || (v & 0x14) ? SWD_ERASE : SWD_OK;
}
static swd_err_t write_page(uint32_t at, const uint8_t *image, uint32_t len)
{
    uint32_t v;
    if (!mem_w(FLASH_CR, 0x01)) return SWD_FAULT;
    for (uint32_t a = at; a < at + SWD_PAGE && a < len; a += 2) {
        uint16_t h = (uint16_t)(image[a] | ((a + 1 < len ? image[a + 1] : 0xFF) << 8));
        if (h == 0xFFFF) continue;
        if (!mem_w16(SWD_FLASH_BASE + a, h)) return SWD_FAULT;
        P->delay_us(80);                              // a half-word takes at most 70 us
    }
    return !flash_wait(&v, 10) || (v & 0x14) ? SWD_WRITE : SWD_OK;
}
static swd_err_t check_page(uint32_t at, const uint8_t *image, uint32_t len)
{
    for (uint32_t a = at; a < at + SWD_PAGE && a < len; a += 4) {
        bool same = false;
        for (int i = 0; i < 3 && !same; i++) {        // it can be the reading that went wrong
            uint32_t v;
            if (!mem_r(SWD_FLASH_BASE + a, &v)) return SWD_FAULT;
            same = true;
            for (uint32_t k = 0; k < 4 && a + k < len; k++) if ((uint8_t)(v >> (k * 8)) != image[a + k]) same = false;
        }
        if (!same) return SWD_VERIFY;
    }
    return SWD_OK;
}

swd_err_t swd_program(const swd_pins_t *p, const uint8_t *image, uint32_t len)
{
    P = p;
    uint32_t v;
    swd_err_t e = SWD_OK;
    if (len == 0 || len > SWD_APP_MAX) return SWD_TOO_BIG;
    if (!mem_r(FLASH_CR, &v)) return SWD_FAULT;
    if (v & 0x80) { if (!mem_w1(FLASH_KEYR, 0x45670123) || !mem_w1(FLASH_KEYR, 0xCDEF89AB)) return SWD_FAULT; }   // a key sent twice locks it until a reset
    // The first page goes first and is written last: a job cut short leaves a board that
    // reads as blank, so it is found and programmed again.
    for (uint32_t a = 0; a < len; a += SWD_PAGE) {
        for (int i = 0; i < 4; i++) if ((e = erase(a)) == SWD_OK) break;
        if (e != SWD_OK) return e;
        if (P->idle) P->idle();
    }
    // Each page is read back at once, and done over when a bit went wrong. Then all of them once
    // more before the first: an address that went wrong lands in another page.
    uint32_t pages = (len + SWD_PAGE - 1) / SWD_PAGE;
    for (int round = 0; round < 2; round++)
        for (uint32_t pg = pages; pg-- > (round ? 0u : 1u);) {
            uint32_t at = pg * SWD_PAGE;
            bool fresh = !round || !pg;               // not written yet
            for (int i = 0; i < 25; i++) {
                e = SWD_OK;
                if (i) e = erase(at);
                if (e == SWD_OK && (i || fresh)) e = write_page(at, image, len);
                if (e == SWD_OK) e = check_page(at, image, len);
                if (e == SWD_OK) break;
            }
            if (e != SWD_OK) return e;
            if (P->idle) P->idle();
        }
    return mem_w(FLASH_CR, 0x80) ? SWD_OK : SWD_FAULT;
}

void swd_release(const swd_pins_t *p)
{
    P = p;
    for (int i = 0; i < 5; i++) {                     // until it is seen to run: one left stopped is a dead board
        uint32_t v;
        (void)mem_w(DEMCR, 0);
        (void)mem_w(DHCSR, 0xA05F0000);
        (void)mem_w1(AIRCR, 0x05FA0004);              // reset and run
        P->delay_us(5000);
        resync();
        if (mem_r(DHCSR, &v) && !(v & 0x00020001)) break;
    }
    P->dio_drive(false);
    P->clk(false);
}

swd_err_t swd_job(const swd_pins_t *p, const uint8_t *image, uint32_t len, bool force, bool *blank)
{
    swd_err_t e = SWD_NO_ANSWER;
    bool wrote = false;
    *blank = false;
    s_half = 1;
    for (int i = 0; i < 6; i++) {
        bool b = false;
        if (i) { p->delay_us(20000); if (p->idle) p->idle(); }
        e = swd_connect(p, &b);
        if (e == SWD_OK && !wrote) *blank = b;
        if (e == SWD_OK) {
            if (!b && !force && !wrote) break;
            wrote = true;
            e = swd_program(p, image, len);
        }
        if (e == SWD_OK || e == SWD_WRONG_CHIP || e == SWD_LOCKED || e == SWD_TOO_BIG) break;
        if (s_half < 4) s_half++;
    }
    if (e != SWD_NO_ANSWER) swd_release(p);
    return e;
}

const char *swd_err_text(swd_err_t e)
{
    switch (e) {
    case SWD_OK:         return "ok";
    case SWD_NO_ANSWER:  return "no answer (is it plugged in and powered?)";
    case SWD_WRONG_CHIP: return "not an STM32F103";
    case SWD_FAULT:      return "stopped answering";
    case SWD_LOCKED:     return "its flash is read protected";
    case SWD_ERASE:      return "could not erase";
    case SWD_WRITE:      return "could not write";
    case SWD_VERIFY:     return "read back differently";
    case SWD_TOO_BIG:    return "image too big";
    }
    return "?";
}
