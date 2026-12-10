// FillaPanel — HID report descriptor parser and standard gamepad mapping. See gp_hid.h.
// Items per the USB HID 1.11 specification, section 6.2.2.
#include "gp_hid.h"
#include <string.h>

#define UP_GENERIC_DESKTOP 0x01
#define UP_SIMULATION      0x02
#define UP_BUTTON          0x09
#define UP_CONSUMER        0x0C

#define GD_X 0x30
#define GD_RZ 0x35
#define GD_HAT 0x39
#define GD_SYSTEM_MENU 0x85
#define SIM_ACCEL 0xC4
#define SIM_BRAKE 0xC5
#define CON_MENU 0x40
#define CON_AC_HOME 0x223
#define CON_AC_BACK 0x224

#define MAX_USAGES 16
#define MAX_IDS 16

typedef struct {
    uint16_t usage_page;
    int32_t  lmin, lmax;
    uint32_t rsize, rcount;
    uint8_t  rid;
} globals_t;

static int32_t sext(uint32_t v, int bytes)
{
    if (bytes == 1) return (int8_t)v;
    if (bytes == 2) return (int16_t)v;
    return (int32_t)v;
}

bool gph_parse(const uint8_t *d, size_t len, gph_map_t *out)
{
    memset(out, 0, sizeof(*out));
    globals_t g = {0}, stack[4];
    int sp = 0;
    uint32_t usages[MAX_USAGES];          // full 32-bit usages (page << 16 | id) or 16-bit ids
    bool usage_ext[MAX_USAGES];
    int nu = 0;
    uint32_t umin = 0, umax = 0;
    bool have_min = false, have_max = false;
    uint16_t off[MAX_IDS + 1] = {0};      // input bit offset per report ID (index MAX_IDS = id 0)
    uint8_t ids[MAX_IDS];
    int nids = 0;
    uint32_t lmax_raw = 0;
    int lmax_bytes = 0;

    for (size_t i = 0; i < len;) {
        uint8_t b = d[i++];
        if (b == 0xFE) {                  // long item: skip
            if (i + 1 >= len) break;
            i += 2 + d[i];
            continue;
        }
        int sz = b & 3; if (sz == 3) sz = 4;
        if (i + sz > len) break;
        uint32_t v = 0;
        for (int k = 0; k < sz; k++) v |= (uint32_t)d[i + k] << (8 * k);
        i += sz;
        uint8_t tag = b & 0xFC;
        switch (tag) {
        // ── global ───────────────────────────────────────────────
        case 0x04: g.usage_page = (uint16_t)v; break;
        case 0x14: g.lmin = sz ? sext(v, sz) : 0; break;
        case 0x24: g.lmax = sz ? sext(v, sz) : 0; lmax_raw = v; lmax_bytes = sz; break;
        case 0x74: g.rsize = v; break;
        case 0x84: g.rid = (uint8_t)v; out->has_ids = true; break;
        case 0x94: g.rcount = v; break;
        case 0xA4: if (sp < 4) stack[sp++] = g; break;
        case 0xB4: if (sp > 0) g = stack[--sp]; break;
        // ── local ────────────────────────────────────────────────
        case 0x08: if (nu < MAX_USAGES) { usages[nu] = v; usage_ext[nu] = sz == 4; nu++; } break;
        case 0x18: umin = v; have_min = true; break;
        case 0x28: umax = v; have_max = true; break;
        // ── main ─────────────────────────────────────────────────
        case 0x80: {                      // Input
            // A Logical Maximum written in too few bytes reads negative ("25 FF" = 255).
            int32_t lmin = g.lmin, lmax = g.lmax;
            if (lmax < lmin && lmax_bytes > 0 && lmax_bytes < 4) lmax = (int32_t)lmax_raw;
            int slot = MAX_IDS;
            if (g.rid) {
                slot = -1;
                for (int k = 0; k < nids; k++) if (ids[k] == g.rid) slot = k;
                if (slot < 0 && nids < MAX_IDS) { ids[nids] = g.rid; slot = nids++; }
                if (slot < 0) goto clear_locals;
            }
            bool constant = v & 1, variable = v & 2;
            uint32_t bits = g.rsize * g.rcount;
            if (!constant && g.rsize >= 1 && g.rsize <= 32) {
                if (!variable) {          // array: one field per element, usages min..max
                    uint32_t first = have_min ? umin : nu ? usages[0] : 0;
                    uint32_t last = have_max ? umax : nu ? usages[nu - 1] : first;
                    for (uint32_t e = 0; e < g.rcount && out->n < GPH_MAX_FIELDS; e++) {
                        gph_field_t *f = &out->f[out->n++];
                        f->report_id = g.rid; f->array = true;
                        f->usage_page = (have_min && umin > 0xFFFF) ? (uint16_t)(umin >> 16) : g.usage_page;
                        f->usage = (uint16_t)first; f->usage_max = (uint16_t)last;
                        f->bit_off = (uint16_t)(off[slot] + e * g.rsize); f->bit_size = (uint8_t)g.rsize;
                        f->lmin = lmin; f->lmax = lmax;
                    }
                } else {
                    for (uint32_t e = 0; e < g.rcount && out->n < GPH_MAX_FIELDS; e++) {
                        uint32_t u; uint16_t page = g.usage_page;
                        if (nu) {
                            int k = e < (uint32_t)nu ? (int)e : nu - 1;
                            u = usages[k];
                            if (usage_ext[k]) { page = (uint16_t)(u >> 16); u &= 0xFFFF; }
                        } else if (have_min) {
                            u = umin + e;
                            if (have_max && u > umax) u = umax;
                            if (umin > 0xFFFF) { page = (uint16_t)(umin >> 16); u &= 0xFFFF; }
                        } else continue;
                        gph_field_t *f = &out->f[out->n++];
                        f->report_id = g.rid; f->array = false;
                        f->usage_page = page; f->usage = (uint16_t)u;
                        f->bit_off = (uint16_t)(off[slot] + e * g.rsize); f->bit_size = (uint8_t)g.rsize;
                        f->lmin = lmin; f->lmax = lmax;
                        if (page == UP_BUTTON && u > out->max_button) out->max_button = (uint16_t)u;
                    }
                }
            }
            off[slot] = (uint16_t)(off[slot] + bits);
            goto clear_locals;
        }
        case 0x90: case 0xB0: case 0xA0: case 0xC0:   // Output, Feature, Collection, End
        clear_locals:
            nu = 0; have_min = have_max = false; umin = umax = 0;
            break;
        default: break;
        }
    }
    out->android_buttons = out->max_button >= 15;
    return out->n > 0;
}

void gph_state_init(gph_state_t *s)
{
    memset(s, 0, sizeof(*s));
    s->hat = -1;
}

static uint32_t bits_at(const uint8_t *d, size_t len, unsigned off, unsigned n)
{
    uint32_t v = 0;
    for (unsigned k = 0; k < n; k++) {
        unsigned bit = off + k;
        if (bit / 8 >= len) break;
        if (d[bit / 8] >> (bit % 8) & 1) v |= 1u << k;
    }
    return v;
}

static int32_t field_value(const gph_field_t *f, const uint8_t *d, size_t len)
{
    uint32_t raw = bits_at(d, len, f->bit_off, f->bit_size);
    if (f->lmin < 0 && f->bit_size < 32 && (raw >> (f->bit_size - 1) & 1))
        return (int32_t)(raw | ~((1u << f->bit_size) - 1));     // sign-extend
    return (int32_t)raw;
}

static float norm(const gph_field_t *f, int32_t v, float lo, float hi)
{
    if (f->lmax <= f->lmin) return lo;
    float t = (float)((double)(v - f->lmin) / (double)(f->lmax - f->lmin));
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    return lo + t * (hi - lo);
}

static void usage_on(gph_state_t *s, uint16_t page, uint16_t usage, bool on)
{
    uint32_t bit = 0;
    if (page == UP_BUTTON && usage >= 1 && usage <= 32) {
        if (on) s->btn |= 1u << (usage - 1); else s->btn &= ~(1u << (usage - 1));
        return;
    }
    if (page == UP_CONSUMER && usage == CON_AC_HOME) bit = 1u << 16;
    else if (page == UP_CONSUMER && usage == CON_AC_BACK) bit = 1u << 8;
    else if (page == UP_CONSUMER && usage == CON_MENU) bit = 1u << 9;
    else if (page == UP_GENERIC_DESKTOP && usage == GD_SYSTEM_MENU) bit = 1u << 16;
    if (!bit) return;
    if (on) s->extra |= bit; else s->extra &= ~bit;
}

bool gph_apply(const gph_map_t *m, gph_state_t *s, uint8_t report_id, const uint8_t *d, size_t len)
{
    bool any = false;
    bool arrays_cleared[4] = {0};          // array fields: clear what they select, once per page kind
    for (int i = 0; i < m->n; i++) {
        const gph_field_t *f = &m->f[i];
        if (m->has_ids && f->report_id != report_id) continue;
        if ((size_t)(f->bit_off + f->bit_size + 7) / 8 > len) continue;   // short report
        any = true;
        int32_t v = field_value(f, d, len);
        if (f->array) {
            int k = f->usage_page == UP_BUTTON ? 0 : f->usage_page == UP_CONSUMER ? 1 : 2;
            if (!arrays_cleared[k]) {
                arrays_cleared[k] = true;
                for (uint32_t u = f->usage; u <= f->usage_max && u - f->usage < 1024; u++)
                    usage_on(s, f->usage_page, (uint16_t)u, false);
            }
            if (v >= f->lmin && v <= f->lmax && v != 0) {
                uint32_t u = f->usage + (uint32_t)(v - f->lmin);
                if (u <= f->usage_max) usage_on(s, f->usage_page, (uint16_t)u, true);
            }
            continue;
        }
        if (f->usage_page == UP_GENERIC_DESKTOP && f->usage >= GD_X && f->usage <= GD_RZ) {
            int a = f->usage - GD_X;
            s->gd[a] = norm(f, v, -1.0f, 1.0f);
            s->gd_has[a] = true;
        } else if (f->usage_page == UP_GENERIC_DESKTOP && f->usage == GD_HAT) {
            int range = f->lmax - f->lmin + 1;
            int pos = v - f->lmin;
            // 8 positions (N clockwise); a value outside the range is "released".
            s->hat = (v >= f->lmin && v <= f->lmax && range == 8) ? pos
                   : (v >= f->lmin && v <= f->lmax && range == 4) ? pos * 2 : -1;
        } else if (f->usage_page == UP_SIMULATION && f->usage == SIM_BRAKE) {
            s->brake = norm(f, v, 0.0f, 1.0f); s->has_brake = true;
        } else if (f->usage_page == UP_SIMULATION && f->usage == SIM_ACCEL) {
            s->accel = norm(f, v, 0.0f, 1.0f); s->has_accel = true;
        } else if (f->bit_size == 1 || f->lmax == 1) {
            usage_on(s, f->usage_page, f->usage, v != 0);
        }
    }
    return any;
}

void gph_standard(const gph_map_t *m, const gph_state_t *s, float axes[4], uint32_t *buttons)
{
    // Sticks: X/Y left; Z/Rz right (Xbox, Android), else Rx/Ry.
    axes[0] = s->gd_has[0] ? s->gd[0] : 0;
    axes[1] = s->gd_has[1] ? s->gd[1] : 0;
    if (s->gd_has[2] && s->gd_has[5]) { axes[2] = s->gd[2]; axes[3] = s->gd[5]; }
    else if (s->gd_has[3] && s->gd_has[4]) { axes[2] = s->gd[3]; axes[3] = s->gd[4]; }
    else { axes[2] = 0; axes[3] = 0; }

    // HID button n (bit n-1) -> standard button, or -1.
    static const int8_t android[16] = {
        /*1*/ 0, /*2*/ 1, /*3*/ -1, /*4*/ 2, /*5*/ 3, /*6*/ -1, /*7*/ 4, /*8*/ 5,
        /*9*/ 6, /*10*/ 7, /*11*/ 8, /*12*/ 9, /*13*/ 16, /*14*/ 10, /*15*/ 11, /*16*/ -1,
    };
    static const int8_t plain[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 16, -1, -1, -1 };
    const int8_t *map = m->android_buttons ? android : plain;
    uint32_t out = s->extra;
    for (int n = 0; n < 16; n++)
        if ((s->btn >> n & 1) && map[n] >= 0) out |= 1u << map[n];

    // Analog triggers count as pressed past half way.
    if (s->has_brake && s->brake > 0.5f) out |= 1u << 6;
    if (s->has_accel && s->accel > 0.5f) out |= 1u << 7;

    // Hat: N, NE, E, SE, S, SW, W, NW -> up 12, down 13, left 14, right 15.
    static const uint8_t hat[8] = { 1, 1 | 8, 8, 2 | 8, 2, 2 | 4, 4, 1 | 4 };
    if (s->hat >= 0 && s->hat < 8) {
        uint8_t h = hat[s->hat];
        if (h & 1) out |= 1u << 12;
        if (h & 2) out |= 1u << 13;
        if (h & 4) out |= 1u << 14;
        if (h & 8) out |= 1u << 15;
    }
    *buttons = out & ((1u << GPH_BUTTONS) - 1);
}
