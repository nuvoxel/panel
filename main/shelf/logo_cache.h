// Which brands' logos are kept, and when nuvoxel.com is asked for one. Bounded: a new brand takes the
// place of the one shown longest ago. Pure: test/shelf.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define LOGO_KEPT   12
#define LOGO_FRESH  86400        // seconds a logo is used before asking again, showing the old one meanwhile
#define LOGO_NONE   3600         // and how long "it has none" holds
#define LOGO_RETRY  60           // after no answer

typedef enum { LOGO_GOT, LOGO_HAS_NONE, LOGO_NO_ANSWER } logo_answer_t;
typedef struct {
    char     brand[24];          // "": free
    bool     asked;              // an answer is on its way
    uint32_t stamp;              // of the logo in px, 0 none; no two are alike
    uint32_t next, used;         // seconds since the start: when to ask again; last shown
    uint8_t *px;                 // whoever keeps the cache allocates it; it stays with its place
} logo_t;
typedef struct { logo_t e[LOGO_KEPT]; uint32_t stamps; } logo_cache_t;

static inline logo_t *logo_find(logo_cache_t *c, const char *brand)
{
    for (int i = 0; brand[0] && i < LOGO_KEPT; i++) if (!strcasecmp(c->e[i].brand, brand)) return &c->e[i];
    return NULL;
}

// A card shows this brand. Its place in the cache; NULL when there is none (every place waits for an answer).
static inline logo_t *logo_use(logo_cache_t *c, const char *brand, uint32_t now)
{
    if (!brand[0] || strlen(brand) >= sizeof(c->e[0].brand)) return NULL;
    logo_t *l = logo_find(c, brand);
    for (int i = 0; !l && i < LOGO_KEPT; i++) if (!c->e[i].brand[0]) l = &c->e[i];
    if (!l) {
        for (int i = 0; i < LOGO_KEPT; i++) if (!c->e[i].asked && (!l || c->e[i].used < l->used)) l = &c->e[i];
        if (!l) return NULL;
    }
    if (strcasecmp(l->brand, brand)) {
        uint8_t *px = l->px;
        *l = (logo_t){.px = px, .next = now};
        strcpy(l->brand, brand);
    }
    l->used = now;
    return l;
}

static inline bool logo_due(const logo_t *l, uint32_t now) { return !l->asked && now >= l->next; }

// The answer for a brand that was asked for. The pixels go into its px when it is LOGO_GOT.
static inline void logo_answered(logo_cache_t *c, logo_t *l, logo_answer_t a, uint32_t now)
{
    l->asked = false;
    l->next = now + (a == LOGO_GOT ? LOGO_FRESH : a == LOGO_HAS_NONE ? LOGO_NONE : LOGO_RETRY);
    if (a == LOGO_GOT) l->stamp = ++c->stamps;
    if (a == LOGO_HAS_NONE) l->stamp = 0;                    // no answer: an old one is still good
}

// What an HTTP answer means. Only the exact number of bytes is a logo.
static inline logo_answer_t logo_answer(int status, size_t got, size_t want)
{
    return status == 200 && got == want ? LOGO_GOT : status == 404 ? LOGO_HAS_NONE : LOGO_NO_ANSWER;
}

// The address to ask. out holds LOGO_PATH.
#define LOGO_PATH 128
static inline void logo_path(const char *brand, int w, int h, char out[LOGO_PATH])
{
    int n = snprintf(out, LOGO_PATH, "/api/v1/brands/logo?w=%d&h=%d&name=", w, h);
    for (const unsigned char *p = (const unsigned char *)brand; *p && n + 4 < LOGO_PATH; p++) {
        bool plain = (*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || *p == '-' || *p == '.' || *p == '_';
        n += snprintf(out + n, (size_t)(LOGO_PATH - n), plain ? "%c" : "%%%02X", *p);
    }
}
