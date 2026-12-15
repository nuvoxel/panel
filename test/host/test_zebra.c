// Host checks of zebra_hs.c with replies two ZD620s gave (fw V84.20.23Z).
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "zebra_hs.h"

int main(void)
{
    zebra_hs_t h;
    const char *cut = "\x02" "030,0,0,1276,000,0,0,0,000,0,0,0\x03\r\n\x02" "000,0,0,0,0,3,6,0,00000000,1,001\x03\r\n\x02" "0000,0\x03\r\n";
    assert(zebra_hs_parse(cut, &h));
    assert(!h.paper_out && !h.paused && h.label_length == 1276 && h.formats == 0 && !h.head_open && !h.ribbon_out);
    assert(h.print_mode == 3 && h.labels_remaining == 0 && !h.temp_over && !h.temp_under);
    const char *peel = "\x02" "030,0,0,0210,000,0,0,0,000,0,0,0\x03\x02" "000,0,0,0,0,2,2,0,00000000,1,000\x03\x02" "0000,0\x03";
    assert(zebra_hs_parse(peel, &h) && h.label_length == 210 && h.print_mode == 2);
    // Out of paper, paused, head open, 5 labels to go.
    const char *bad = "\x02" "030,1,1,1276,002,0,0,0,000,0,0,0\x03\x02" "000,0,1,0,0,3,6,0,00000005,1,001\x03\x02" "0000,0\x03";
    assert(zebra_hs_parse(bad, &h) && h.paper_out && h.paused && h.formats == 2 && h.head_open && h.labels_remaining == 5);
    assert(!zebra_hs_parse("\x02" "030,0\x03", &h) && !zebra_hs_parse("", &h));
    // ZPL from nuvoxel.com, or the raw bitmap an older server sends instead.
    const char *zpl = "^XA\n^CI28\n^PW305\n^LL200\n^FO0,0^GB304,56,56^FS\n^XZ\n";
    assert(zebra_is_zpl(zpl, strlen(zpl)) && zebra_is_zpl("  ^XA^XZ\r\n", 10));
    const unsigned char raw[8] = {0xFF, 0xFF, 0xFF, 0x00, 0x5E, 0x58, 0x5A, 0x00};
    assert(!zebra_is_zpl(raw, sizeof(raw)) && !zebra_is_zpl("^XA", 3) && !zebra_is_zpl("", 0));
    assert(!zebra_is_zpl("^XA^FDcut off", 13));
    puts("zebra all ok");
    return 0;
}
