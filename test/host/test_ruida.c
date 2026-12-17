// Host checks of ruida_proto.c against bytes captured from the RDC8445S.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "ruida_proto.h"

int main(void)
{
    for (int b = 0; b < 256; b++) assert(ruida_unswizzle(ruida_swizzle((uint8_t)b)) == b);
    uint8_t req[4];
    ruida_read_req(0x0400, req);
    for (int i = 0; i < 4; i++) req[i] = ruida_unswizzle(req[i]);
    assert(req[0] == 0xDA && req[1] == 0x00 && req[2] == 0x04 && req[3] == 0x00);

    // 0221 = 100000: CC (ack), DA 01 02 21, five 7-bit bytes.
    const uint8_t r1[] = {0xCC, 0xDA, 0x01, 0x02, 0x21, 0x00, 0x00, 0x06, 0x0D, 0x20};
    uint64_t v = 0;
    assert(ruida_find_value(r1, sizeof r1, 0x0221, &v) && v == 100000);
    assert(!ruida_find_value(r1, sizeof r1, 0x0231, &v));
    assert(!ruida_find_value(r1, sizeof r1 - 1, 0x0221, &v));   // cut short
    // Card ID 057E = 0x90109010.
    const uint8_t r2[] = {0xCC, 0xDA, 0x01, 0x05, 0x7E, 0x09, 0x00, 0x42, 0x20, 0x10};
    assert(ruida_find_value(r2, sizeof r2, 0x057E, &v) && v == 0x90109010ull);
    // Firmware 057F, a NUL-ended string.
    const uint8_t r3[] = {0xCC, 0xDA, 0x01, 0x05, 0x7F, 'R','D','L','C','-','V','5','0','.','0','1','.','0','7', 0};
    char fw[32];
    assert(ruida_find_str(r3, sizeof r3, 0x057F, fw, sizeof fw) && !strcmp(fw, "RDLC-V50.01.07"));
    assert(!ruida_find_str(r3, sizeof r3 - 1, 0x057F, fw, sizeof fw));
    // Stored job 1's name: the request, and a reply laid out as the RDC8445S sends it.
    assert(ruida_name_req(1, req));
    for (int i = 0; i < 4; i++) req[i] = ruida_unswizzle(req[i]);
    assert(req[0] == 0xE8 && req[1] == 0x01 && req[2] == 0x00 && req[3] == 0x01);
    assert(ruida_name_req(200, req) && ruida_unswizzle(req[2]) == 1 && ruida_unswizzle(req[3]) == 72);
    assert(!ruida_name_req(0, req) && !ruida_name_req(-1, req) && !ruida_name_req(0x4000, req));
    const uint8_t r4[] = {0xCC, 0xE8, 0x01, 0x00, 0x01, 'S','A','M','P','L','E','_','J','O','B', 0};
    char nm[40];
    assert(ruida_find_name(r4, sizeof r4, 1, nm, sizeof nm) && !strcmp(nm, "SAMPLE_JOB"));
    assert(!ruida_find_name(r4, sizeof r4, 2, nm, sizeof nm));
    assert(!ruida_find_name(r4, sizeof r4 - 1, 1, nm, sizeof nm));   // cut short
    const uint8_t r5[] = {0xE8, 0x01, 0x00, 0x01, 'a', '"', '\\', 'b', 0};
    assert(ruida_find_name(r5, sizeof r5, 1, nm, sizeof nm) && !strcmp(nm, "a__b"));
    assert(ruida_signed(5) == 5 && ruida_signed((1ull << 35) - 1) == -1);
    puts("ruida all ok");
    return 0;
}
