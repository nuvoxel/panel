// Improv Wi-Fi over serial (improv-wifi.com/serial): how a browser installer gives a
// board its Wi-Fi over the USB cable. This is the packets only: no ESP-IDF, host tested.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { IMPROV_STATE = 1, IMPROV_ERROR = 2, IMPROV_RPC = 3, IMPROV_RESULT = 4 };
enum { IMPROV_READY = 2, IMPROV_JOINING = 3, IMPROV_JOINED = 4 };
enum { IMPROV_E_NONE = 0, IMPROV_E_INVALID = 1, IMPROV_E_UNKNOWN = 2, IMPROV_E_CONNECT = 3 };
enum { IMPROV_WIFI = 1, IMPROV_GET_STATE = 2, IMPROV_INFO = 3, IMPROV_SCAN = 4 };

#define IMPROV_MAX 268           // a newline, 9 of header, 255 of data, checksum, newline

typedef struct { uint8_t b[IMPROV_MAX]; size_t n; } improv_rx_t;
typedef struct { uint8_t cmd; const uint8_t *data; size_t len; } improv_cmd_t;

// Feed one received byte. True when it completes a command; `c` points into `rx` until
// the next call. Anything that isn't a whole, correct command is skipped.
bool improv_feed(improv_rx_t *rx, uint8_t byte, improv_cmd_t *c);

// The network and password of an IMPROV_WIFI command.
bool improv_wifi(const improv_cmd_t *c, char ssid[33], char pass[65]);

// Write a packet into `out`, starting on a new line so it is not taken for log text.
// Returns its length. improv_result gives 0 when the strings don't fit.
size_t improv_byte(uint8_t out[IMPROV_MAX], uint8_t type, uint8_t value);       // a state or an error
size_t improv_result(uint8_t out[IMPROV_MAX], uint8_t cmd, const char *const *strs, int n);
