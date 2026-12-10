// FillaPanel Makera Z1 adapter — UDP :3333 discovery, the way a Z1 does it.
//
// A Z1 broadcasts "<name>,<ip>,<port>,<busy>[,<extra>...]" about once a second on
// UDP 3333 (bitcue hub.py; z1-monitor protocol.py). Makera apps list machines from
// those. The bridge (a) listens, to learn the Z1's name/address (TCP link) and
// extra fields, and (b) announces itself as "<name><suffix>" at its own wired IP,
// so apps list it next to — or, with the Z1's Wi-Fi off, instead of — the Z1.
#pragma once
void z1_discovery_start(void);
