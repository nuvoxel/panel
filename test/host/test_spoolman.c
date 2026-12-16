// The Spoolman relay's rules (main/spoolman_rules.c).
#include "spoolman_rules.h"
#include <stdio.h>
#include <string.h>

static int fails;
#define OK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(void)
{
    sm_addr_t a;
    OK(sm_parse_addr("http://192.168.1.5:7912", &a) && !strcmp(a.host, "192.168.1.5") && a.port == 7912 && !a.base[0]);
    OK(sm_parse_addr("http://spoolman.local/spoolman/", &a) && a.port == 80 && !strcmp(a.base, "/spoolman"));
    const char *bad[] = { NULL, "", "http://", "https://a", "ftp://a", "http://a:0", "http://a:99999", "http://a:", "http://u@h",
                          "http://u:p@h", "http://a/../x", "http://a/?x", "http://a#b", "http://a b", "http://[::1]", "http://a\r\nX: y" };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(*bad); i++) if (sm_parse_addr(bad[i], &a)) { printf("FAIL address %u accepted\n", i); fails++; }

    OK(sm_allowed("GET", "/info"));
    OK(sm_allowed("GET", "/spool"));
    OK(sm_allowed("GET", "/spool/12"));
    OK(sm_allowed("GET", "/spool?limit=5&offset=10&sort=id:asc") == false);   // ':' must be escaped
    OK(sm_allowed("GET", "/spool?limit=5&offset=10&sort=id%3Aasc"));
    OK(sm_allowed("GET", "/filament?vendor.name=Bambu%20Lab"));
    OK(sm_allowed("POST", "/spool") && sm_allowed("POST", "/filament") && sm_allowed("POST", "/vendor"));
    OK(sm_allowed("PATCH", "/spool/7"));
    OK(!sm_allowed("PATCH", "/filament/7") && !sm_allowed("PATCH", "/vendor/7") && !sm_allowed("PATCH", "/spool"));
    OK(!sm_allowed("DELETE", "/spool/7") && !sm_allowed("PUT", "/spool/7/use") && !sm_allowed("POST", "/spool/7"));
    OK(!sm_allowed("GET", "/setting") && !sm_allowed("GET", "/backup") && !sm_allowed("POST", "/backup"));
    OK(!sm_allowed("GET", "/spool/../setting") && !sm_allowed("GET", "/spool/") && !sm_allowed("GET", "/spools"));
    OK(!sm_allowed("GET", "/spool?a=b\r\nX: y") && !sm_allowed("GET", "/spool?a=b c") && !sm_allowed("GET", "/spool#x"));
    OK(!sm_allowed("get", "/info") && !sm_allowed(NULL, "/info") && !sm_allowed("GET", NULL));

    OK(sm_private_ip(0x0A000001) && sm_private_ip(0xAC100001) && sm_private_ip(0xAC1FFFFF) && sm_private_ip(0xC0A80105));
    OK(!sm_private_ip(0x7F000001) && !sm_private_ip(0x08080808) && !sm_private_ip(0xAC200001) && !sm_private_ip(0xA9FEA9FE) && !sm_private_ip(0));

    OK(sm_id_ok("3f2a-9") && !sm_id_ok("") && !sm_id_ok("a\"b") && !sm_id_ok("a/b"));
    if (!fails) printf("spoolman relay rules: ok\n");
    return fails != 0;
}
