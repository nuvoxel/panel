// The F103's CAN controller, at SP_BITRATE on PA11/PA12.
#pragma once
#include <stdint.h>
struct CanFrame { uint32_t id; bool ext; uint8_t len; uint8_t d[8]; bool picked; };   // picked: the wire from the board before was low when it came
void can_begin();
bool can_read(CanFrame *f);
// Waits up to 30 ms for room. False when nobody on the bus answers.
bool can_send(uint32_t id, bool ext, const uint8_t *d, uint8_t len);
bool can_up();       // somebody has acknowledged a frame lately
