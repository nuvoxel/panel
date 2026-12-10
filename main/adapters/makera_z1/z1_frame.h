// FillaPanel Makera Z1 adapter — the Makera "framed" protocol envelope (Z1 TCP :2222 and Z1 USB).
//
//   0x86 0x68 | len (u16 BE) | type (u8) | payload (len-3) | crc16 (u16 BE) | 0x55 0xAA
//
// len = 1 + payload + 2. CRC-16/XMODEM (poly 0x1021, init 0) over len, type and
// payload. Constants as in MakeraZ1Firmware src/libs/PublicData.h and
// SerialConsole::PacketMessage(). Written from that description; no code copied.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define Z1F_HEADER          0x8668
#define Z1F_FOOTER          0x55AA

// Frame types (MakeraZ1Firmware src/libs/PublicData.h, Kernel.h).
#define Z1F_CTRL_SINGLE     0xA1   // one realtime byte: '?' status, '!' hold, '~' resume, 0x18 abort
#define Z1F_CTRL_MULTI      0xA2   // a text command: "play /sd/gcodes/x.nc", "suspend", "M490.2", ...
#define Z1F_FILE_START      0xB0   // "upload <path>" / "download <path>"
#define Z1F_FILE_MD5        0xB1
#define Z1F_FILE_VIEW       0xB2   // upload: client answers u32 block count + u16 block size
#define Z1F_FILE_DATA       0xB3   // u32 seq + data (upload: client->Z1; download: Z1->client)
#define Z1F_FILE_END        0xB4
#define Z1F_FILE_CAN        0xB5
#define Z1F_FILE_RETRY      0xB6
#define Z1F_FIRM_VER        0x71
#define Z1F_STATUS_RES      0x81   // "<Run|MPos:..|WPos:..|F:..|S:..|T:..|P:..>"
#define Z1F_DIAG_RES        0x82
#define Z1F_LOAD_INFO       0x83
#define Z1F_LOAD_FINISH     0x84
#define Z1F_LOAD_ERROR      0x85
#define Z1F_NORMAL_INFO     0x90   // console text, possibly split across frames

static inline bool z1f_is_file_type(uint8_t t) { return t >= Z1F_FILE_START && t <= Z1F_FILE_RETRY; }

// Largest payload we accept: an 8192-byte upload block + its 4-byte sequence,
// with slack. (Wi-Fi apps use 8192-byte blocks; USB apps 128.)
#define Z1F_MAX_PAYLOAD     (8192 + 64)
#define Z1F_OVERHEAD        9

uint16_t z1f_crc16(const uint8_t *p, size_t n);

// Build one frame into `out` (needs payload_len + 9 bytes). Returns its length,
// or 0 if it does not fit.
size_t z1f_build(uint8_t type, const uint8_t *payload, size_t payload_len,
                 uint8_t *out, size_t out_cap);

// Incremental parser for ONE direction of the byte stream. It never alters or
// holds back the stream: the bridge forwards bytes first and feeds a copy here.
typedef void (*z1f_frame_cb)(void *ctx, uint8_t type, const uint8_t *payload, size_t len);

typedef struct {
    uint8_t     *buf;          // Z1F_MAX_PAYLOAD + Z1F_OVERHEAD bytes (heap/PSRAM)
    size_t       have;         // bytes of the current partial frame
    size_t       need;         // total bytes of the current frame once len is known (0 = unknown)
    bool         check_crc;
    uint32_t     frames, bad, stray;
    z1f_frame_cb cb;
    void        *ctx;
} z1f_parser_t;

bool z1f_parser_init(z1f_parser_t *p, bool check_crc, z1f_frame_cb cb, void *ctx);
void z1f_parser_reset(z1f_parser_t *p);
void z1f_parser_feed(z1f_parser_t *p, const uint8_t *data, size_t n);

// True when everything fed so far ended exactly on a frame boundary — the only
// moment another whole frame may be written into the same direction.
static inline bool z1f_parser_idle(const z1f_parser_t *p) { return p->have == 0; }
