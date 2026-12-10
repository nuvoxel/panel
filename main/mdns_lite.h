// FillaPanel — a minimal mDNS responder: answers "<hostname>.local" A queries on
// every interface, and announces itself when an address arrives or the name changes.
//
// Why not espressif/mdns: the build is offline and that component is not in the
// local cache; IDF's lwIP does not compile lwIP's own mdns app. This covers the one
// thing the panel needs (ping / curl / browsers reaching fillapanel-z1p-000123.local).
// No service records: apps find the bridge through Makera's UDP :3333 announcement.
#pragma once

void mdns_lite_start(void);
void mdns_lite_set_hostname(const char *host);   // re-announces
void mdns_lite_announce(void);                    // after an interface gets an address
