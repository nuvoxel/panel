// NuVoxel Panel — the bits of Elegoo's SDCP the gateway uses (gw_sdcp.c), and the
// WebSocket framing under it. Pure: test/host checks it.
//
// SDCP (Smart Device Control Protocol, by ChiTu Systems, V3.0.0:
// github.com/cbd-tech/SDCP-Smart-Device-Control-Protocol-V3.0.0) is what Elegoo's
// resin printers of the Saturn 4 and Mars 5 generation speak, and the first Centauri
// Carbon with FDM fields in the same envelope. No password; JSON text over one
// WebSocket, ws://<printer>:3030/websocket:
//
//   printer -> {"Status":{"CurrentStatus":[1],"PrintInfo":{"CurrentLayer":12,..},..},
//               "MainboardID":"..","Topic":"sdcp/status/<MainboardID>"}       on change
//   printer -> {"Attributes":{"Name":..,"FirmwareVersion":..,"ReleaseFilmMax":..},"Topic":"sdcp/attributes/.."}
//   panel   -> {"Id":..,"Data":{"Cmd":0,"Data":{},"RequestID":..,"MainboardID":..,
//               "TimeStamp":..,"From":0},"Topic":"sdcp/request/<MainboardID>"}
//   panel   -> ping            printer -> pong      (text, to keep the socket open)
//
// The panel asks for two things, the status (Cmd 0) and the attributes (Cmd 1), and
// never sends another command. A UDP "M99999" to port 3000 is answered with the
// printer's MainboardID, which every request must name.
//
// The status goes up as the printer sent it: nuvoxel.com reads it (the "sdcp"
// plugin), so a printer whose numbers mean something else needs no new firmware.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ── WebSocket (RFC 6455), a client's side ───────────────────────────────────
#define WS_TEXT  0x1
#define WS_CLOSE 0x8
#define WS_PING  0x9
#define WS_PONG  0xA

typedef struct {
    bool     fin;
    uint8_t  opcode;
    bool     masked;
    uint8_t  mask[4];
    uint64_t len;        // the payload's length
} ws_head_t;

// The frame header at buf. Its length (2 to 14), or 0 when more bytes are needed.
int ws_frame_head(const uint8_t *buf, size_t n, ws_head_t *h);
// A whole masked frame for a client to send. Its length, or 0 when it does not fit.
size_t ws_frame(uint8_t *out, size_t cap, uint8_t opcode, const void *payload, size_t len, const uint8_t mask[4]);
// The upgrade request. key is 24 characters of base64. Its length, 0 when it does not fit.
int ws_upgrade_req(char *out, size_t cap, const char *host, int port, const char *path, const char *key);
// Whether the answer's status line accepts the upgrade.
bool ws_upgrade_ok(const char *resp);

// ── SDCP ───────────────────────────────────────────────────────────────────
#define SDCP_CMD_STATUS 0
#define SDCP_CMD_ATTRS  1
#define SDCP_HAS_STATUS 1
#define SDCP_HAS_ATTRS  2
#define SDCP_STATUS_MAX 2048   // a status larger than this is cut to what every printer has

// Take what one message holds: a push on sdcp/status or sdcp/attributes, a reply, or
// the answer to M99999. A status replaces *status and the attributes *attrs (both
// malloc'd compact JSON objects; free() them), and the printer's MainboardID is
// copied when the message names one. Returns SDCP_HAS_* bits, 0 for anything else
// ("pong", a reply with only an Ack).
int sdcp_take(const char *msg, size_t len, char **status, char **attrs, char *mainboard, size_t mcap);
// A request for the status or the attributes. req_id is 32 hex digits. Its length,
// or 0 when it does not fit or the MainboardID is not one.
int sdcp_request(char *out, size_t cap, int cmd, const char *mainboard, const char *req_id, long timestamp);
// The relay JSON (free() it): {"sdcp":<status>,"attrs":<attributes>}, either left
// out when NULL. NULL when both are.
char *sdcp_relay_json(const char *status, const char *attrs);
