// A spool as nuvoxel.com describes it, and what it says of a tag's link to one. Reads JSON that came over
// the network, so nothing in it is taken on trust. No ESP-IDF: test/shelf runs it on a computer.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
struct cJSON;

// What a tag says about its filament. 0 or "": it does not say.
typedef struct {
    uint16_t nozzle_min, nozzle_max, bed;    // degrees C
    uint16_t dry, dry_hours;
    uint16_t grams, meters;                  // of filament, when new
    uint16_t diameter;                       // hundredths of a mm
    char     brand[24];
    char     color[24];                      // its name
    char     code[10], made[14];             // the maker's color code; the day it was made, "May 17, 2024"
} spool_info_t;

// Whether a tag is on one of the owner's spools. TU_NONE: nuvoxel.com did not say, so nothing is offered.
typedef enum { TU_NONE = 0, TU_FREE, TU_LINKED, TU_CHANGING } tag_use_t;    // CHANGING: another ID each time it is read
typedef enum { WHY_NONE = 0, WHY_HERE, WHY_TAG, WHY_COLOR } item_why_t;     // why a choice is near the top

typedef struct {
    char    id[40], name[48], brand[24], material[20], color[24], where[40];
    bool    has_color;
    uint8_t r, g, b;
    int8_t  percent;                         // left, -1: not known
    uint8_t why, tags;                       // item_why_t; how many tags it has
    uint16_t core, net, full;                // its spool's core in tenths of a mm, grams of filament when new, and how far across that is. 0: not known
    bool     presumed;                       // percent is a guess, such as typed in: a distance comes before it
    bool     measured;                       // percent is an AMS's reading or a scale's, of a spool the sensor can see: a distance clearly under it comes before it (left_used)
} spool_item_t;

// One page of the owner's spools, and what they can be narrowed to. A website from before the pages
// (paged false) sends at most 24 spools and nothing else.
typedef struct {
    char     key[40], name[24];              // key: what to ask for, never shown
    bool     has_color;
    uint8_t  r, g, b;
    uint16_t count;
} item_filter_t;
#define ITEM_PAGE   24
#define BRANDS_MAX  48
#define COLORS_MAX  16
typedef struct {
    bool          paged;
    uint16_t      total, from;               // with these filters; the first one here, from 0
    char          brand[40], color[40];      // the filters' keys, "" all
    int           n, brands, colors;
    spool_item_t  item[ITEM_PAGE];
    item_filter_t by_brand[BRANDS_MAX], by_color[COLORS_MAX];
} item_page_t;

// What nuvoxel.com says a tag of one's own can be written for, or what to write (POST /api/v1/shelf/tags/contents).
#define CONTENTS_MAX  320                    // SP_WRITE_MAX
#define CHOICES_MAX   4
typedef struct {
    enum { TC_NOTHING = 0, TC_CHOOSE, TC_WRITE, TC_ASK } what;
    char    chip[12];                        // "iso15693" or "ntag": only for a tag of that kind
    int     n;
    struct { char key[16], name[24], note[56]; } choice[CHOICES_MAX];
    char    holds[64];                       // what is on it now and would be replaced, "" nothing
    char    say[200];                        // for the screen
    uint8_t first, last;
    int     len;
    uint8_t data[CONTENTS_MAX];
} tag_contents_t;

typedef struct { uint8_t len, b[8]; } tag_uid_t;
#define TAG_UIDS_MAX 48                      // in one message

void      text_copy(char *out, size_t size, const char *in);      // never ends in the middle of a letter; NULL is ""
bool      text_fits(const char *a, const char *b);                // one has the other's words in it, or says nothing
bool      item_id_ok(const char *id);
void      clear_color(const char *name, uint8_t *r, uint8_t *g, uint8_t *b);   // filament with no color says 0, 0, 0: drawn pale, not black
tag_use_t tag_use(const struct cJSON *o);                         // "tagUse"
const char *tag_use_word(int use);                                // in the local API; NULL for TU_NONE
bool      item_read(const struct cJSON *o, spool_item_t *out);    // false: not a spool
int       items_read(const struct cJSON *o, spool_item_t *out, int max);   // {"items": [...]}; -1: not a list
bool      page_read(const struct cJSON *o, item_page_t *out);   // but not the filters it was asked for; false: no list
int       uids_read(const struct cJSON *o, tag_uid_t *out, int max);       // {"v": 1, "uids": [...]}, without what is no ID
bool      contents_read(const struct cJSON *o, tag_contents_t *out);    // false: not an answer
// What a tag says of its filament (info, material) once it is known to be on this spool: only what is about it stays.
void      item_info(const spool_item_t *i, const char *material, spool_info_t *info);
