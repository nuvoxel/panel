#include "usb_kind.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define CFG 9, 2, 0, 0, 1, 1, 0, 0x80, 50
#define INTF(n, alt, eps, c, s, p) 9, 4, n, alt, eps, c, s, p, 0
#define EP(a, t, mps) 7, 5, a, t, (mps) & 255, (mps) >> 8, 10
static usb_pick_t pick(const uint8_t *d, size_t n, uint16_t v, uint16_t p) { usb_pick_t o; usb_kind_pick(d, n, v, p, 0, &o); return o; }
#define PICK(v, p, ...) ({ const uint8_t d_[] = {CFG, __VA_ARGS__}; pick(d_, sizeof(d_), v, p); })
static bool type(scan_t *s, const char *keys, int gap, int64_t *t, char *out)
{
    bool got = false;
    for (; *keys; keys++) {
        uint8_t r[8] = {0}, up[8] = {0};
        char c = *keys;
        if (c >= 'A' && c <= 'Z') { r[0] = 2; r[2] = (uint8_t)(c - 'A' + 4); }
        else if (c >= 'a' && c <= 'z') r[2] = (uint8_t)(c - 'a' + 4);
        else r[2] = c == '0' ? 0x27 : c == '\n' ? 0x28 : c == '-' ? 0x2D : (uint8_t)(c - '1' + 0x1E);
        *t += gap;
        got |= scan_report(s, r, 8, *t, out);
        scan_report(s, up, 8, *t, out);
    }
    return got;
}
int main(void)
{
    usb_pick_t p = PICK(0x0A5F, 0x0120, INTF(0, 0, 2, 7, 1, 2), EP(0x81, 2, 512), EP(0x02, 2, 512));
    assert(p.kind == USB_PRINTER && p.ep_out == 2 && p.ep_in == 0x81 && p.mps_out == 512);
    p = PICK(0x05E0, 0x1200, INTF(0, 0, 1, 3, 1, 1), EP(0x81, 3, 8));
    assert(p.kind == USB_SCANNER && p.ep_in == 0x81 && p.mps_in == 8);
    p = PICK(0x303A, 0x4002, INTF(0, 0, 2, 0xFF, 0, 0), EP(0x81, 2, 64), EP(0x01, 2, 64));
    assert(p.kind == USB_MAKERA);
    // The same shape from anybody else is left alone: that was the old mistake.
    p = PICK(0x0403, 0x6001, INTF(0, 0, 2, 0xFF, 0xFF, 0xFF), EP(0x81, 2, 64), EP(0x02, 2, 64));
    assert(p.kind == USB_UNKNOWN && p.cls == 0xFF);
    p = PICK(0x0781, 0x5567, INTF(0, 0, 2, 8, 6, 0x50), EP(0x81, 2, 512), EP(0x02, 2, 512));
    assert(p.kind == USB_UNKNOWN && !strcmp(usb_class_name(p.cls), "storage"));
    p = PICK(1, 2, INTF(0, 0, 1, 3, 1, 2), EP(0x81, 3, 8));                 // a mouse
    assert(p.kind == USB_UNKNOWN);
    p = PICK(1, 2, INTF(0, 0, 1, 3, 1, 2), EP(0x81, 3, 8), INTF(1, 0, 2, 7, 1, 2), EP(0x82, 2, 64), EP(0x03, 2, 64));
    assert(p.kind == USB_PRINTER && p.intf == 1 && p.ep_out == 3);
    p = PICK(1, 2, INTF(0, 0, 2, 7, 1, 4), EP(0x82, 2, 64), EP(0x03, 2, 64)); // IPP over USB is another language
    assert(p.kind == USB_UNKNOWN);
    const uint8_t bad[] = {CFG, 9, 4, 0, 0, 1, 7, 1, 2, 0, 7, 5, 2}; assert(pick(bad, sizeof(bad), 1, 2).kind == USB_UNKNOWN);
    const uint8_t zero[] = {CFG, 0, 0, 0}; assert(pick(zero, sizeof(zero), 1, 2).kind == USB_UNKNOWN);
    assert(pick(bad, 0, 1, 2).kind == USB_UNKNOWN);
    usb_kind_pick(bad, sizeof(bad), 1, 2, 9, &p); assert(p.kind == USB_HUB);

    const char *z = "MFG:Zebra Technologies ;CMD:ZPL;MDL:ZTC ZD620-203dpi ZPL;CLS:PRINTER;";
    char t[96];
    assert(up_language(z, 0) == UP_ZPL && up_id_field(z, "MDL", "MODEL", t, sizeof(t)) && !strcmp(t, "ZTC ZD620-203dpi ZPL"));
    assert(up_language("MANUFACTURER:X;COMMAND SET:TSPL,EPL2;MODEL:Y;", 0) == UP_TSPL);
    assert(up_language("MFG:EPSON;CMD:ESC/POS;MDL:TM-L90;", 0) == UP_ESCPOS);
    assert(up_language("MFG:HP;CMD:PJL,PCL;MDL:LaserJet;", 0) == UP_NONE && up_language("CMD:EPL;", 0x0A5F) == UP_NONE);
    assert(up_language("", 0x0A5F) == UP_ZPL && up_language("", 0x1234) == UP_NONE && !up_id_field("junk", "MDL", NULL, t, sizeof(t)));
    char h[96];
    size_t n = up_head(UP_TSPL, 48, 203, 203, h, sizeof(h)); assert(n == strlen(h) && !strcmp(h, "SIZE 48.0 mm,25.4 mm\r\nCLS\r\nBITMAP 0,0,48,203,0,"));
    assert(up_head(UP_ESCPOS, 48, 300, 203, h, sizeof(h)) == 10 && !memcmp(h, "\x1b@\x1dv0\0\x30\0\x2c\x01", 10));

    scan_t s = {0}; int64_t ms = 1000; char out[SCAN_MAX + 1] = "";
    assert(type(&s, "6938936716785\n", 5, &ms, out) && !strcmp(out, "6938936716785"));
    ms += 5000; assert(type(&s, "A00-W1\n", 8, &ms, out) && !strcmp(out, "A00-W1"));
    ms += 5000; assert(type(&s, "1122\n", 5, &ms, out) && !strcmp(out, "1122"));          // the same key twice
    ms += 5000; assert(!type(&s, "hello\n", 140, &ms, out));                               // a person
    ms += 5000; assert(!type(&s, "123\n", 5, &ms, out));                                   // too short to be a code
    ms += 5000; assert(!type(&s, "012345678905", 5, &ms, out) && !scan_idle(&s, ms + 50, out));
    assert(scan_idle(&s, ms + 200, out) && !strcmp(out, "012345678905") && !scan_idle(&s, ms + 900, out));
    char big[300]; memset(big, '7', 298); big[298] = '\n'; big[299] = 0; ms += 5000;
    assert(!type(&s, big, 1, &ms, out)); ms += 5000; assert(type(&s, "4321\n", 5, &ms, out));   // too long, then well again
    puts("usb devices: ok");
}
