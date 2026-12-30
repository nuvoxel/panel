// NuVoxel Shelf: the CAN protocol between the controller and the bay boards.
// Plain C, shared by both firmwares and the host tests. See firmware/README.md.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define SP_BITRATE        250000
#define SP_VERSION        1          // a card with another protocol version is flashed, not talked to
#define SP_BAY_FW         25          // the bay firmware's version: raise it with every change to the bay code

// ── Identifiers ──────────────────────────────────────────────────────────────
// 11-bit: kind (6 bits) then node (5 bits). Node 0 is every card; 1-12 are the bays
// of chain A, 13-24 those of chain B, counted from the breakout.
#define SP_CHAIN_MAX      12
#define SP_NODES          24
#define SP_ID(kind, node) ((uint32_t)(((kind) << 5) | (node)))
#define SP_KIND(id)       (((id) >> 5) & 0x3F)
#define SP_NODE(id)       ((id) & 0x1F)

enum {
    SP_K_CMD      = 0x01,   // controller -> card: data[0] is an SP_CMD_*
    SP_K_MSG_DOWN = 0x02,   // controller -> card: a message in pieces (sp_msg_*)
    SP_K_ACK      = 0x08,   // card -> controller: {cmd, result, arg}
    SP_K_STATE    = 0x09,   // card -> controller: sp_state_t, every second and when it changes
    SP_K_MSG_UP   = 0x10,   // card -> controller: a message in pieces
};

// A card without a number says hello with a 29-bit identifier that ends in its own id,
// because two cards sending different data under one identifier would break the bus.
#define SP_HELLO_BASE     0x10000000u
#define SP_HELLO_ID(uid)  (SP_HELLO_BASE | ((uid) & 0x00FFFFFFu))
typedef struct { uint32_t uid; uint8_t proto, fw, flags, reset; } sp_hello_t;
#define SP_HELLO_F_NEXT   0x01       // something is plugged into its BUS OUT
void sp_hello_pack(const sp_hello_t *h, uint8_t d[8]);
void sp_hello_unpack(const uint8_t d[8], sp_hello_t *h);

// What kind of board it is, in its answer to SP_CMD_ASSIGN: bit 0 says something is plugged
// in after it, the rest is its type. A new board gets the next number, never one used before,
// and a line in the table of shelf_core.c with the firmware the Panel carries for it.
enum { SP_TYPE_BAY = 0 };
#define SP_ASSIGN_ARG(type, next) ((uint8_t)((type) << 1 | ((next) ? 1 : 0)))
#define SP_ASSIGN_NEXT(arg)       ((arg) & 1)
#define SP_ASSIGN_TYPE(arg)       ((uint8_t)((arg) >> 1))

// ── Commands ─────────────────────────────────────────────────────────────────
enum {
    SP_CMD_ENUM_BEGIN = 0x01,  // all: forget your number, let go of DIO OUT
    SP_CMD_ASSIGN     = 0x02,  // all, {node}: the card with no number whose DIO IN is low takes it
    SP_CMD_PASS       = 0x03,  // one, {on}: pull DIO OUT low, so the next card is the one asked
    SP_CMD_ENUM_END   = 0x04,  // all: let go of DIO OUT; the last card switches its end resistor in
    SP_CMD_RESCAN     = 0x05,  // forget the tags and read them again
    SP_CMD_CALIBRATE  = 0x06,  // one, {slot, what}: keep the distance now as SP_CAL_*
    SP_CMD_COLOR      = 0x07,  // one, {slot}: measure the color; answered with SP_MSG_COLOR
    SP_CMD_NO_KEYS    = 0x08,  // one, {uid[4]}: no keys for that tag: read what the default key opens
    SP_CMD_CLONE      = 0x09,  // one, {force}: copy your firmware to the next card. The answer takes seconds
    SP_CMD_REBOOT     = 0x0A,
    SP_CMD_RESEND     = 0x0B,  // one: send every tag you hold again
    SP_CMD_DEFAULTS   = 0x0D,  // {empty, full as u16 mm}: for slots nobody taught, from those somebody did
    SP_CMD_BLINK      = 0x0E,  // one, {slots as bits, seconds}: blink their white lights and the status light, 0 seconds to stop
    SP_CMD_READ       = 0x0C,  // one, {the first 7 bytes of an id, or it and zeros}: read that tag again
};
enum { SP_CAL_EMPTY = 0, SP_CAL_FULL = 1, SP_CAL_CLEAR = 2 };
enum { SP_OK = 0, SP_E_ARG = 1, SP_E_SENSOR = 2, SP_E_NO_NEXT = 3, SP_E_SWD = 4, SP_E_NOT_BLANK = 5, SP_E_VERIFY = 6, SP_E_FLASH = 7 };

// ── State ────────────────────────────────────────────────────────────────────
typedef struct {
    uint8_t  flags;        // SP_S_*
    uint8_t  sensors;      // SP_N_*
    uint16_t mm[2];        // distance per slot, 0xFFFF: nothing in range
    uint8_t  tags;         // how many tags answer now
    uint8_t  fw;           // SP_BAY_FW it was built with
} sp_state_t;
#define SP_S_OCC(s)       (1u << (s))      // slot 0 left, 1 right: a spool is there
#define SP_S_NFC          0x04             // the reader works
#define SP_S_LOOP         0x08             // a loop board is plugged in
#define SP_S_LAST         0x10             // nothing after it: its end resistor is in
#define SP_N_TOF(s)       (1u << (s))      // sensor answers
#define SP_N_COLOR(s)     (4u << (s))
#define SP_N_CAL(s)       (16u << (s))     // distance limits were taught
#define SP_MM_NONE        0xFFFF
void sp_state_pack(const sp_state_t *s, uint8_t d[8]);
void sp_state_unpack(const uint8_t d[8], sp_state_t *s);

// ── Messages: anything longer than 8 bytes ───────────────────────────────────
// First frame: 0x80|type, length (2), CRC-16 (2), 3 bytes. Then: count (1-127, again
// from 0), 7 bytes. One sender's frames arrive in order; a gap or a bad CRC drops it.
enum {
    SP_MSG_TAG       = 0x01,   // up: sp_tag_t header, then the tag's data
    SP_MSG_TAG_GONE  = 0x02,   // up: {uid_len, uid[8]}
    SP_MSG_NEED_KEYS = 0x03,   // up: {uid[4], set}: which set of keys, from 0
    SP_MSG_KEYS      = 0x04,   // down: {uid[4], more, keyA[16][6]}
    SP_MSG_COLOR     = 0x05,   // up: {slot, 0, r, g, b, ir as u32}: lit minus unlit
    SP_MSG_LOG       = 0x06,   // up: text
    SP_MSG_CAL       = 0x08,   // up: what its slots were taught; with SP_CMD_RESEND and when it changes
    SP_MSG_TAG_SEEN  = 0x07,   // up: sp_tag_t header, as soon as a tag is there. SP_MSG_TAG follows
                               // once it was read, which takes long, and a locked one never is
};
#define SP_CAL_LEN        8                // SP_MSG_CAL: {empty, full as u16 mm} per slot, 0: not taught
#define SP_KEYS_LEN       (4 + 1 + 96)
#define SP_COLOR_LEN      (2 + 16)

// Tag types as the Scan reports them (POST /api/v1/scan "tagType").
enum { SP_TAG_UNKNOWN = 0, SP_TAG_MIFARE_CLASSIC = 1, SP_TAG_NTAG = 2, SP_TAG_ISO15693 = 3 };
#define SP_TAG_DATA_MAX   924              // 231 pages of an NTAG216; a MIFARE Classic 1K is 768
typedef struct {
    uint8_t  type, uid_len, uid[8], sak, units;   // units: sectors, pages or blocks read
    uint16_t ok;                                   // MIFARE Classic: which sectors were read
} sp_tag_t;
#define SP_TAG_HDR        14
#define SP_MSG_MAX        (SP_TAG_HDR + SP_TAG_DATA_MAX)
void sp_tag_pack(const sp_tag_t *t, uint8_t d[SP_TAG_HDR]);
bool sp_tag_unpack(const uint8_t *d, size_t n, sp_tag_t *t);

uint16_t sp_crc16(const uint8_t *p, size_t n);

typedef struct { uint8_t type; const uint8_t *p; uint16_t len, off; uint8_t seq; bool first; } sp_tx_t;
void sp_tx_begin(sp_tx_t *t, uint8_t type, const uint8_t *p, uint16_t len);
// The next frame's data; its length, or 0 when the message is all sent.
int  sp_tx_next(sp_tx_t *t, uint8_t d[8]);

typedef struct { uint8_t *buf; uint16_t cap, len, got, crc; uint8_t type, seq; bool open; } sp_rx_t;
// True when a whole, correct message is in buf: r->type, r->len.
bool sp_rx_frame(sp_rx_t *r, const uint8_t *d, int n);

#ifdef __cplusplus
}
#endif
