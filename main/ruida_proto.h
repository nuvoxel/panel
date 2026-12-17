// NuVoxel Panel — the bits of the Ruida controller protocol the gateway uses: memory
// reads (DA 00 <addr>) and a stored job's name (E8 01 <n>), swizzled with the controller's magic. Pure: test/host.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RUIDA_MAGIC 0x88   // RDC6445 / RDC8445S

uint8_t ruida_swizzle(uint8_t b);
uint8_t ruida_unswizzle(uint8_t b);
// The swizzled 4-byte request to read one memory address.
void ruida_read_req(uint16_t addr, uint8_t out[4]);
// In an unswizzled reply, find DA 01 <addr> and take its 5-byte value (7 bits a byte).
// For a string reply (the firmware at 057F) use ruida_find_str.
bool ruida_find_value(const uint8_t *buf, size_t n, uint16_t addr, uint64_t *out);
bool ruida_find_str(const uint8_t *buf, size_t n, uint16_t addr, char *out, size_t cap);
// The swizzled request for the name of stored job n, from 1 (E8 01 <n>). It only asks:
// E8 00 beside it deletes jobs, so nothing else is ever built from E8. False: no such n.
bool ruida_name_req(int n, uint8_t out[4]);
// The name in its reply (E8 01 <n>, a NUL-ended string), fit to go inside JSON quotes.
bool ruida_find_name(const uint8_t *buf, size_t len, int n, char *out, size_t cap);
// A 35-bit two's-complement value as signed.
int64_t ruida_signed(uint64_t v);
