#include "usb_kind.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

void usb_kind_pick(const uint8_t *cfg, size_t len, uint16_t vid, uint16_t pid, uint8_t dev_class, usb_pick_t *out)
{
    memset(out, 0, sizeof(*out));
    if (dev_class == 0x09) { out->kind = USB_HUB; out->cls = 9; return; }
    out->cls = dev_class;
    bool makera = vid == 0x303A && pid == 0x4002, first = true, open = false;
    uint8_t sub = 0, proto = 0;
    usb_pick_t c = {0}, best = {0};
    for (size_t at = 0; at + 2 <= len + 2; ) {
        bool end = at + 2 > len || cfg[at] < 2 || at + cfg[at] > len;
        const uint8_t *d = cfg + at;
        if (end || d[1] == 4) {                                    // an interface is over: is it one we drive?
            if (open) {
                usb_kind_t k = USB_UNKNOWN;
                if (makera && (c.cls == 0xFF || c.cls == 0x0A) && c.ep_in && c.ep_out) k = USB_MAKERA;
                else if (c.cls == 7 && sub == 1 && proto >= 1 && proto <= 3 && c.ep_out) k = USB_PRINTER;
                else if (c.cls == 3 && sub == 1 && proto == 1 && c.ep_in) k = USB_SCANNER;
                if (k && !best.kind) { best = c; best.kind = k; }
            }
            if (end) break;
            open = d[0] >= 9;
            if (open) {
                memset(&c, 0, sizeof(c));
                c.intf = d[2]; c.alt = d[3]; c.cls = d[5]; sub = d[6]; proto = d[7];
                if (first) { out->cls = c.cls; first = false; }
            }
        } else if (d[1] == 5 && d[0] >= 7 && open) {
            uint8_t type = d[3] & 3, want = c.cls == 3 ? 3 : 2;    // interrupt for a keyboard, bulk for the rest
            uint16_t mps = (uint16_t)((d[4] | d[5] << 8) & 0x7FF);
            if (type == want && mps) {
                if (d[2] & 0x80) { if (!c.ep_in) { c.ep_in = d[2]; c.mps_in = mps; } }
                else if (!c.ep_out) { c.ep_out = d[2]; c.mps_out = mps; }
            }
        }
        at += cfg[at];
    }
    if (best.kind) *out = best;
}

const char *usb_kind_key(usb_kind_t k)
{
    static const char *const n[] = {"unknown", "machine", "label_printer", "barcode_scanner", "hub"};
    return n[k];
}
const char *usb_class_name(uint8_t c)
{
    switch (c) {
    case 0x01: return "audio";       case 0x02: case 0x0A: return "serial";
    case 0x03: return "input";       case 0x06: return "camera";
    case 0x07: return "printer";     case 0x08: return "storage";
    case 0x09: return "hub";         case 0x0B: return "card reader";
    case 0x0E: return "video";       case 0xE0: return "wireless";
    default:   return "other";
    }
}

// ── label printers ───────────────────────────────────────────────────────────
bool up_id_field(const char *id, const char *key, const char *alt, char *out, size_t n)
{
    out[0] = 0;
    for (const char *p = id; p && *p; ) {
        while (*p == ' ' || *p == ';' || *p == '\r' || *p == '\n') p++;
        const char *e = strchr(p, ';'), *c = strchr(p, ':');
        if (!e) e = p + strlen(p);
        if (c && c < e) {
            size_t k = (size_t)(c - p);
            if ((k == strlen(key) && !strncmp(p, key, k)) || (alt && k == strlen(alt) && !strncmp(p, alt, k))) {
                snprintf(out, n, "%.*s", (int)(e - c - 1), c + 1);
                return out[0] != 0;
            }
        }
        p = e;
    }
    return false;
}
static bool has(const char *t, const char *w)
{
    size_t n = strlen(w);
    for (; *t; t++) {
        size_t i = 0;
        while (i < n && t[i] && toupper((unsigned char)t[i]) == w[i]) i++;
        if (i == n) return true;
    }
    return false;
}
up_lang_t up_language(const char *id, uint16_t vid)
{
    char cmd[96];
    up_id_field(id, "CMD", "COMMAND SET", cmd, sizeof(cmd));
    if (has(cmd, "ZPL")) return UP_ZPL;
    if (has(cmd, "TSPL")) return UP_TSPL;
    if (has(cmd, "ESC/POS") || has(cmd, "ESCPOS") || has(cmd, "EPSON") || !strcmp(cmd, "ESC")) return UP_ESCPOS;
    if (cmd[0]) return UP_NONE;                     // it says, and it is none of these (EPL, PCL, a photo printer)
    return vid == 0x0A5F ? UP_ZPL : vid == 0x1203 ? UP_TSPL : UP_NONE;   // Zebra, TSC
}
const char *up_lang_name(up_lang_t l)
{
    static const char *const n[] = {"", "ZPL", "TSPL", "ESC/POS"};
    return n[l];
}
size_t up_head(up_lang_t l, int row, int rows, int dpi, char *out, size_t n)
{
    if (l == UP_TSPL) {
        // Tenths of a mm. No GAP: the printer keeps the one it measured on its own labels.
        int w = (row * 8 * 254 + dpi / 2) / dpi, h = (rows * 254 + dpi / 2) / dpi;
        return (size_t)snprintf(out, n, "SIZE %d.%d mm,%d.%d mm\r\nCLS\r\nBITMAP 0,0,%d,%d,0,", w / 10, w % 10, h / 10, h % 10, row, rows);
    }
    if (l == UP_ESCPOS && n >= 10) {
        const uint8_t h[10] = {0x1B, '@', 0x1D, 'v', '0', 0, (uint8_t)row, (uint8_t)(row >> 8), (uint8_t)rows, (uint8_t)(rows >> 8)};
        memcpy(out, h, 10);
        return 10;
    }
    return 0;
}
size_t up_tail(up_lang_t l, char *out, size_t n)
{
    if (l == UP_TSPL) return (size_t)snprintf(out, n, "\r\nPRINT 1,1\r\n");
    if (l == UP_ESCPOS && n >= 2) { out[0] = 0x1D; out[1] = 0x0C; return 2; }     // to the next label
    return 0;
}

// ── barcode scanners ─────────────────────────────────────────────────────────
#define GAP_MS  60          // between two characters of a scanner; people are slower
#define DONE_MS 150
#define LEAST   4

static char key_char(uint8_t k, bool shift)
{
    if (k >= 0x04 && k <= 0x1D) return (char)((shift ? 'A' : 'a') + k - 0x04);
    static const char lo[] = "1234567890\r\0\0\t -=[]\\#;'`,./", up[] = "!@#$%^&*()\r\0\0\t _+{}|~:\"~<>?";
    if (k >= 0x1E && k <= 0x38) return shift ? up[k - 0x1E] : lo[k - 0x1E];
    static const char pad[] = "/*-+\r1234567890.";
    return k >= 0x54 && k <= 0x63 ? pad[k - 0x54] : 0;
}
static bool finish(scan_t *s, char *out)
{
    bool good = !s->slow && !s->over && s->n >= LEAST;
    if (good) { memcpy(out, s->code, (size_t)s->n); out[s->n] = 0; }
    s->n = 0; s->slow = s->over = false;
    return good;
}
bool scan_report(scan_t *s, const uint8_t *r, size_t len, int64_t now, char out[SCAN_MAX + 1])
{
    bool got = false;
    if (len < 8 || r[2] == 1) return false;                   // 1: more keys down than it can say
    for (int i = 2; i < 8; i++) {
        if (!r[i] || memchr(s->prev, r[i], 6)) continue;
        char c = key_char(r[i], r[0] & 0x22);
        if (!c) continue;
        if (s->n && now - s->last_ms > GAP_MS) s->slow = true;
        s->last_ms = now;
        if (c == '\r' || c == '\t') got = finish(s, out) || got;
        else if (s->n < SCAN_MAX) s->code[s->n++] = c;
        else s->over = true;
    }
    memcpy(s->prev, r + 2, 6);
    return got;
}
bool scan_idle(scan_t *s, int64_t now, char out[SCAN_MAX + 1]) { return s->n && now - s->last_ms > DONE_MS && finish(s, out); }
