// FillaPanel — the remote gamepad protocol, version 1, panel side (Spinnvill's
// docs/remote-gamepad.md, "Wire protocol, version 1"). Pure C: no sockets, no clock,
// no crypto of its own. The caller (gamepad_link.c on the panel, test/host/ on a
// computer) supplies a send function, an HMAC-SHA256 and the time, and calls
// rgp_tick() at least every 5 ms and rgp_rx() with each datagram from Spinnvill.
//
//   panel                                   Spinnvill
//   hello (every 500 ms until welcome) -->
//                                      <--  welcome {session, periodMs, staleMs}
//   state seq 1, 2, ... every <=20 ms,  -->
//         at once on a change (>=10 ms apart)
//                                      <--  ack {armed} (<=5/s, at once on arming)
//   no ack for 1 s, or a rehello: hello again (a new session)
//   bye (stop sending, or the pad was released on purpose)
//
// Datagram = 64 lowercase hex HMAC-SHA256(key, body) + body (one JSON object with
// exactly the contract's fields). Replies are checked the same way; anything else
// is ignored.
//
// Fail-safe: a state always carries the pad as it is NOW (rgp_tick's argument). The
// caller passes connected=false, centered axes and no buttons the moment the pad is
// lost, and rgp_tick sends that at once.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RGP_MAX_DATAGRAM 1024
#define RGP_RSSI_NONE    1           // "null" for a dBm field

typedef struct {
    bool     connected;              // a pad is paired AND connected now
    char     name[65];               // up to 64 characters
    int      battery;                // 0-100, or -1 for null
    float    axes[4];                // standard: lx, ly, rx, ry, -1..1, y down
    uint32_t buttons;                // standard buttons 0-16 as bits
    int      rssi;                   // pad's Bluetooth dBm, or RGP_RSSI_NONE
} rgp_pad_t;

typedef void (*rgp_send_fn)(void *ctx, const uint8_t *buf, size_t n);
typedef void (*rgp_hmac_fn)(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t n, uint8_t out[32]);

typedef enum { RGP_OFF = 0, RGP_HELLO, RGP_SESSION } rgp_phase_t;

typedef struct {
    rgp_send_fn send;
    rgp_hmac_fn hmac;
    void       *ctx;

    rgp_phase_t phase;
    uint8_t     key[16];
    char        panel[64];
    char        boot[17];
    char        session[17];
    uint32_t    seq;                 // last seq sent in this session
    uint32_t    period_ms;           // from welcome, 10..20
    uint64_t    last_t;              // t of the last state/bye (never decreases)
    uint64_t    hello_ms, state_ms, ack_ms;
    bool        hello_sent, sent_any;
    rgp_pad_t   sent;                // the pad as last sent
    bool        armed;               // the last ack's "armed"
    uint32_t    n_tx, n_rx, n_rx_bad, n_sessions;
} rgp_t;

void rgp_init(rgp_t *r, rgp_send_fn send, rgp_hmac_fn hmac, void *ctx);

// Start (or restart) talking to Spinnvill: panel ID (the hostname, 1-63 of a-z 0-9 -),
// the 16-byte pairing key, a fresh 16-hex-character boot nonce. Ends any session
// first (bye). The first hello goes out at the next rgp_tick().
void rgp_start(rgp_t *r, const char *panel, const uint8_t key[16], const char *boot, uint64_t now_ms);

// Stop: a bye if a session is open, then nothing more is sent.
void rgp_stop(rgp_t *r, uint64_t now_ms);

// Send what is due now. wifi_rssi: the panel's Wi-Fi dBm or RGP_RSSI_NONE.
void rgp_tick(rgp_t *r, const rgp_pad_t *pad, int wifi_rssi, uint64_t now_ms);

// A datagram from Spinnvill (the caller has already checked it came from the
// configured address and port).
void rgp_rx(rgp_t *r, const uint8_t *dg, size_t n, uint64_t now_ms);

// A session is open and Spinnvill acknowledged within the last second.
bool rgp_linked(const rgp_t *r, uint64_t now_ms);
// Spinnvill's Jog card has this pad armed (as of the last ack), while linked.
bool rgp_armed(const rgp_t *r, uint64_t now_ms);

// Helpers, exposed for the host tests.
bool rgp_hex_key(const char *hex, uint8_t key[16]);          // 32 hex characters
size_t rgp_seal(const rgp_t *r, const char *body, size_t body_len, uint8_t *out, size_t cap);
