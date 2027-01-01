// See tag_test.h.
#include "tag_test.h"
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void hex(char *out, const uint8_t *d, int n) { out[0] = 0; for (int i = 0; i < n; i++) snprintf(out + i * 2, 3, "%02X", d[i]); }
typedef struct { cJSON *differs; int blocks, same, cleared, changed; } sum_t;

static void differs(sum_t *s, const char *what, int at, const uint8_t *want, const uint8_t *is, int n)
{
    char t[33];
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToArray(s->differs, o);
    cJSON_AddNumberToObject(o, what, at);
    hex(t, want, n);
    cJSON_AddStringToObject(o, "expected", t);
    hex(t, is, n);
    cJSON_AddStringToObject(o, "found", t);
}
static void block(sum_t *s, int at, const uint8_t *is, int n)
{
    uint8_t want[16], any = 0;
    for (int i = 0; i < n / 4; i++) sp_pattern(at * (n / 4) + i, want + i * 4);
    s->blocks++;
    if (!memcmp(want, is, (size_t)n)) { s->same++; return; }
    for (int i = 0; i < n; i++) any |= is[i];
    if (any) s->changed++; else s->cleared++;
    differs(s, "block", at, want, is, n);
}
static void settings(sum_t *s, int at, const uint8_t *want, const uint8_t *is, int n) { if (memcmp(want, is, (size_t)n)) differs(s, "settings", at, want, is, n); }

void tag_test_compare(const sp_tag_t *t, const uint8_t *d, int n, cJSON *out)
{
    sum_t s = {.differs = cJSON_CreateArray()};
    cJSON *closed = NULL, *part = NULL;
    const char *chip = t->type == SP_TAG_MIFARE_CLASSIC ? "MIFARE Classic" : t->type == SP_TAG_ISO15693 ? "ISO 15693" : "NTAG";
    bool whole = true;
    if (t->type == SP_TAG_MIFARE_CLASSIC && n == SP_DUMP_CLASSIC) {
        static const uint8_t ACCESS[3] = {0xFF, 0x07, 0x80};            // as it leaves the factory
        uint16_t opened = (uint16_t)(d[832] | d[833] << 8);
        closed = cJSON_CreateArray();
        part = cJSON_CreateArray();
        for (int i = 0; i < 16; i++) {
            if (!(opened >> i & 1)) { cJSON_AddItemToArray(closed, cJSON_CreateNumber(i)); continue; }
            if (!(t->ok >> i & 1)) { cJSON_AddItemToArray(part, cJSON_CreateNumber(i)); continue; }
            for (int k = i ? 0 : 1; k < 3; k++) block(&s, i * 4 + k, d + (i * 3 + k) * 16, 16);
            settings(&s, i * 4 + 3, ACCESS, d + 768 + i * 4, 3);
        }
        whole = !cJSON_GetArraySize(part);
    } else if (t->type == SP_TAG_ISO15693) {
        int units = n / 4, end = units == 80 ? 79 : units;
        if (units && d[0] == 0xE1 && d[2] && d[2] * 2 < end) end = d[2] * 2;
        for (int u = 1; u < end; u++) block(&s, u, d + u * 4, 4);
        whole = units >= 4;
    } else if (t->type == SP_TAG_NTAG && n >= 20) {
        static const uint8_t none[4];
        int units = n / 4, size = d[12] == 0xE1 ? d[14] : 0, end = 4 + size * 2;
        char say[12] = "NTAG";
        if (size == 0x12 || size == 0x3E || size == 0x6D) { snprintf(say, sizeof(say), "NTAG%d", size == 0x12 ? 213 : size == 0x3E ? 215 : 216); }
        else end = units;
        int lock = size == 0x12 ? 40 : size == 0x3E ? 130 : size == 0x6D ? 226 : 0;
        for (int u = 4; u < end && u < units; u++) block(&s, u, d + u * 4, 4);
        settings(&s, 2, none, d + 10, 2);                               // its lock bits, and those further on
        if (lock && lock < units) settings(&s, lock, none, d + lock * 4, 3);
        if (lock && lock + 1 < units) { uint8_t open = 0xFF; settings(&s, lock + 1, &open, d + lock * 4 + 7, 1); }     // from which page on it wants a password
        whole = units > lock + 1;
        cJSON_AddStringToObject(out, "chip", say);
        chip = NULL;
    } else whole = false;
    if (chip) cJSON_AddStringToObject(out, "chip", chip);
    cJSON_AddBoolToObject(out, "readWhole", whole);
    cJSON_AddNumberToObject(out, "blocks", s.blocks);
    cJSON_AddNumberToObject(out, "same", s.same);
    cJSON_AddNumberToObject(out, "cleared", s.cleared);
    cJSON_AddNumberToObject(out, "changed", s.changed);
    if (closed) cJSON_AddItemToObject(out, "closedSectors", closed);
    if (part) cJSON_AddItemToObject(out, "notRead", part);
    cJSON_AddItemToObject(out, "differs", s.differs);
    char *h = malloc((size_t)n * 2 + 1);
    if (h) { hex(h, d, n); cJSON_AddStringToObject(out, "data", h); }
    free(h);
}
