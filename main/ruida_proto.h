// NuVoxel Panel — the bits of the Ruida controller protocol the gateway uses: memory
// reads only (DA 00 <addr>), swizzled with the controller's magic. Pure: test/host.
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
// A 35-bit two's-complement value as signed.
int64_t ruida_signed(uint64_t v);
