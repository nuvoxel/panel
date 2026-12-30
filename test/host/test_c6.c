// When the C6 gets new firmware, and that the one the Panel carries is what it says it is.
#include "c6_update.h"
#include "c6/c6_image.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
int main(int c, char **v)
{
    assert(c == 2);
    assert(c6_is_older("2.12.9", 2, 13, 1) && c6_is_older("2.13.0", 2, 13, 1) && c6_is_older("1.99.99", 2, 13, 1));
    assert(!c6_is_older("2.13.1", 2, 13, 1) && !c6_is_older("2.14.0", 2, 13, 1) && !c6_is_older("3.0.0", 2, 13, 1));
    assert(c6_is_older("", 2, 13, 1) && c6_is_older("0.0.0", 2, 13, 1));
    FILE *f = fopen(v[1], "rb"); assert(f);
    static unsigned char z[2 << 20]; size_t n = fread(z, 1, sizeof(z), f); fclose(f);
    uLongf size = C6_IMAGE_SIZE + 1; unsigned char *img = malloc(size);
    assert(uncompress(img, &size, z, n) == Z_OK && size == C6_IMAGE_SIZE);
    char ver[32]; snprintf(ver, sizeof(ver), "%d.%d.%d", C6_IMAGE_MAJOR, C6_IMAGE_MINOR, C6_IMAGE_PATCH);
    assert(img[0] == 0xE9 && img[12] == 13 && !img[13]);                              // an app for the ESP32-C6
    assert(!strcmp((char *)img + 32 + 16, ver) && !strcmp((char *)img + 32 + 48, "network_adapter"));
    free(img); puts("c6 firmware: ok");
}
