// Host checks of sdcp_proto.c: the WebSocket framing, and SDCP messages shaped as
// the V3.0.0 spec gives them for resin printers and as the first Centauri Carbon
// sends them (github.com/cbd-tech/SDCP-Smart-Device-Control-Protocol-V3.0.0,
// github.com/WalkerFrederick/sdcp-centauri-carbon). None was captured from a printer
// here: the Saturn 4 Ultra's own are to be added once one has been.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sdcp_proto.h"

static const char *ID = "ffffffff00000001";

int main(void)
{
    // ── WebSocket ──
    const uint8_t mask[4] = {0x37, 0xfa, 0x21, 0x3d};
    uint8_t f[600];
    // RFC 6455 5.7: a masked "Hello".
    const uint8_t hello[] = {0x81, 0x85, 0x37, 0xfa, 0x21, 0x3d, 0x7f, 0x9f, 0x4d, 0x51, 0x58};
    assert(ws_frame(f, sizeof f, WS_TEXT, "Hello", 5, mask) == sizeof hello && !memcmp(f, hello, sizeof hello));
    ws_head_t h;
    assert(ws_frame_head(f, sizeof hello, &h) == 6 && h.fin && h.opcode == WS_TEXT && h.masked && h.len == 5);
    assert(ws_frame_head(f, 1, &h) == 0 && ws_frame_head(f, 5, &h) == 0);   // not all there yet
    // An unmasked one, as a server sends: "Hello" again.
    const uint8_t srv[] = {0x81, 0x05, 'H', 'e', 'l', 'l', 'o'};
    assert(ws_frame_head(srv, sizeof srv, &h) == 2 && !h.masked && h.len == 5);
    // 126 bytes and more take a 16-bit length; 64-bit lengths are read, never written.
    char big[300];
    memset(big, 'x', sizeof big);
    size_t n = ws_frame(f, sizeof f, WS_TEXT, big, sizeof big, mask);
    assert(n == 4 + 4 + sizeof big && f[1] == (0x80 | 126) && f[2] == 0x01 && f[3] == 0x2c);
    assert(ws_frame_head(f, n, &h) == 8 && h.len == 300);
    assert((f[8] ^ mask[0]) == 'x' && (f[n - 1] ^ mask[299 & 3]) == 'x');
    const uint8_t huge[] = {0x82, 127, 0, 0, 0, 0, 0, 1, 0, 0};
    assert(ws_frame_head(huge, sizeof huge, &h) == 10 && h.len == 65536 && h.opcode == 2);
    assert(ws_frame_head(huge, 9, &h) == 0);
    assert(ws_frame(f, 8, WS_TEXT, "Hello", 5, mask) == 0);                 // does not fit
    assert(ws_frame(f, sizeof f, WS_TEXT, big, 70000, mask) == 0);
    const uint8_t pong[] = {0x8A, 0x00};
    assert(ws_frame_head(pong, 2, &h) == 2 && h.opcode == WS_PONG && h.len == 0);

    char req[256];
    int rn = ws_upgrade_req(req, sizeof req, "192.168.1.60", 3030, "/websocket", "AAAAAAAAAAAAAAAAAAAAAA==");
    assert(rn > 0 && !strncmp(req, "GET /websocket HTTP/1.1\r\nHost: 192.168.1.60:3030\r\n", 50));
    assert(strstr(req, "Sec-WebSocket-Key: AAAAAAAAAAAAAAAAAAAAAA==\r\n") && !strcmp(req + rn - 4, "\r\n\r\n"));
    assert(ws_upgrade_req(req, 40, "192.168.1.60", 3030, "/websocket", "AAAAAAAAAAAAAAAAAAAAAA==") == 0);
    assert(ws_upgrade_ok("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n\r\n"));
    assert(!ws_upgrade_ok("HTTP/1.1 404 Not Found\r\n\r\n") && !ws_upgrade_ok(""));

    // ── SDCP ──
    char *status = NULL, *attrs = NULL, mb[40] = "";
    // A resin printer's status push, as the spec shows it.
    const char *resin =
        "{\"Status\":{\"CurrentStatus\":[1],\"PreviousStatus\":0,\"PrintScreen\":1433,\"ReleaseFilm\":122,"
        "\"TempOfUVLED\":41.5,\"TimeLapseStatus\":0,\"TempOfBox\":28.0,\"TempTargetBox\":30,"
        "\"PrintInfo\":{\"Status\":3,\"CurrentLayer\":120,\"TotalLayer\":800,\"CurrentTicks\":1200000,"
        "\"TotalTicks\":8000000,\"ErrorNumber\":0,\"Filename\":\"dragon \\\"v2\\\".goo\",\"TaskId\":\"abc\"}},"
        "\"MainboardID\":\"ffffffff00000001\",\"TimeStamp\":1687069655,\"Topic\":\"sdcp/status/ffffffff00000001\"}";
    assert(sdcp_take(resin, strlen(resin), &status, &attrs, mb, sizeof mb) == SDCP_HAS_STATUS);
    assert(!strcmp(mb, ID) && status && !attrs);
    assert(strstr(status, "\"CurrentLayer\":120") && strstr(status, "\"TempOfUVLED\":41.5") && strstr(status, "dragon \\\"v2\\\".goo"));
    assert(!strstr(status, "Topic"));                                       // the status object alone

    // Its attributes: only what names the printer is kept.
    const char *at =
        "{\"Attributes\":{\"Name\":\"Saturn in the shed\",\"MachineName\":\"ELEGOO Saturn 4 Ultra\",\"BrandName\":\"ELEGOO\","
        "\"ProtocolVersion\":\"V3.0.0\",\"FirmwareVersion\":\"V1.2.6\",\"Resolution\":\"11520x5120\",\"XYZsize\":\"218.88x122.88x220\","
        "\"MainboardIP\":\"192.168.1.60\",\"MainboardID\":\"ffffffff00000001\",\"NumberOfVideoStreamConnected\":0,\"ReleaseFilmMax\":60000,"
        "\"DevicesStatus\":{\"TempSensorStatusOfUVLED\":1,\"LCDStatus\":1}},"
        "\"MainboardID\":\"ffffffff00000001\",\"TimeStamp\":1687069655,\"Topic\":\"sdcp/attributes/ffffffff00000001\"}";
    assert(sdcp_take(at, strlen(at), &status, &attrs, mb, sizeof mb) == SDCP_HAS_ATTRS);
    assert(attrs && strstr(attrs, "\"MachineName\":\"ELEGOO Saturn 4 Ultra\"") && strstr(attrs, "\"FirmwareVersion\":\"V1.2.6\""));
    assert(!strstr(attrs, "DevicesStatus") && !strstr(attrs, "MainboardIP"));
    assert(strstr(attrs, "\"ReleaseFilmMax\":60000"));                      // the film's rated life, a number
    assert(strstr(status, "\"CurrentLayer\":120"));                         // the status is still there

    char *up = sdcp_relay_json(status, attrs);
    assert(up && !strncmp(up, "{\"sdcp\":{", 9) && strstr(up, ",\"attrs\":{\"Name\":") && up[strlen(up) - 1] == '}');
    free(up);
    up = sdcp_relay_json(status, NULL);
    assert(up && !strstr(up, "attrs"));
    free(up);
    assert(!sdcp_relay_json(NULL, NULL));

    // What is not a status: the heartbeat's answer, a reply that only acknowledges
    // (it still names the printer), rubbish, a cut-off message.
    char mb2[40] = "";
    char *s2 = NULL, *a2 = NULL;
    assert(sdcp_take("pong", 4, &s2, &a2, mb2, sizeof mb2) == 0 && !mb2[0]);
    const char *ack = "{\"Id\":\"x\",\"Data\":{\"Cmd\":0,\"Data\":{\"Ack\":0},\"RequestID\":\"r\",\"MainboardID\":\"ffffffff00000001\","
                      "\"TimeStamp\":1687069655},\"Topic\":\"sdcp/response/ffffffff00000001\"}";
    assert(sdcp_take(ack, strlen(ack), &s2, &a2, mb2, sizeof mb2) == 0 && !strcmp(mb2, ID) && !s2 && !a2);
    assert(sdcp_take(resin, strlen(resin) - 9, &s2, &a2, mb2, sizeof mb2) == 0 && !s2);
    assert(sdcp_take("[1,2]", 5, &s2, &a2, mb2, sizeof mb2) == 0);
    // An id that could not go into a topic is not taken.
    char mb3[40] = "";
    const char *badid = "{\"Status\":{\"CurrentStatus\":[0]},\"MainboardID\":\"a/b\\\"c\"}";
    assert(sdcp_take(badid, strlen(badid), &s2, &a2, mb3, sizeof mb3) == SDCP_HAS_STATUS && !mb3[0]);
    free(s2); s2 = NULL;

    // The answer to M99999, V3: the attributes loose in Data.
    const char *found = "{\"Id\":\"brand-id-as-the-printer-sends-it\",\"Data\":{\"Name\":\"Saturn\",\"MachineName\":\"ELEGOO Saturn 4 Ultra\","
                        "\"BrandName\":\"ELEGOO\",\"MainboardIP\":\"192.168.1.60\",\"MainboardID\":\"ffffffff00000001\","
                        "\"ProtocolVersion\":\"V3.0.0\",\"FirmwareVersion\":\"V1.2.6\"}}";
    mb2[0] = 0;
    assert(sdcp_take(found, strlen(found), &s2, &a2, mb2, sizeof mb2) == SDCP_HAS_ATTRS && !strcmp(mb2, ID));
    assert(a2 && strstr(a2, "\"ProtocolVersion\":\"V3.0.0\""));
    free(a2); a2 = NULL;
    // The older answer: attributes and status both, inside Data.
    const char *old = "{\"Id\":\"brand-id-as-the-printer-sends-it\",\"Data\":{\"Attributes\":{\"Name\":\"S3U\",\"MachineName\":\"ELEGOO Saturn 3 Ultra\","
                      "\"MainboardID\":\"ABCD1234ABCD1234\"},\"Status\":{\"CurrentStatus\":0,\"PrintInfo\":{\"Status\":0,\"CurrentLayer\":0}}}}";
    mb2[0] = 0;
    assert(sdcp_take(old, strlen(old), &s2, &a2, mb2, sizeof mb2) == (SDCP_HAS_STATUS | SDCP_HAS_ATTRS));
    assert(!strcmp(mb2, "ABCD1234ABCD1234") && strstr(s2, "\"CurrentStatus\":0"));
    free(s2); free(a2); s2 = a2 = NULL;

    // A Centauri Carbon's status: FDM fields in the same envelope, passed as they are.
    const char *fdm =
        "{\"Status\":{\"CurrentStatus\":[1],\"TimeLapseStatus\":0,\"PlatFormType\":0,\"TempOfHotbed\":60.0,\"TempOfNozzle\":219.6,"
        "\"TempOfBox\":38.2,\"TempTargetHotbed\":60,\"TempTargetNozzle\":220,\"TempTargetBox\":0,\"CurrenCoord\":\"112.5,98.1,4.2\","
        "\"CurrentFanSpeed\":{\"ModelFan\":100,\"AuxiliaryFan\":0,\"BoxFan\":40},\"LightStatus\":{\"SecondLight\":1,\"RgbLight\":[0,0,0]},"
        "\"ZOffset\":0.0,\"PrintSpeed\":100,\"PrintInfo\":{\"Status\":13,\"CurrentLayer\":21,\"TotalLayer\":250,\"CurrentTicks\":1320,"
        "\"TotalTicks\":9000,\"Filename\":\"cube.gcode\",\"ErrorNumber\":0,\"TaskId\":\"t1\",\"PrintSpeedPct\":100,\"Progress\":14}},"
        "\"MainboardID\":\"0c1a000000000001\",\"TimeStamp\":1752000000,\"Topic\":\"sdcp/status/0c1a000000000001\"}";
    assert(sdcp_take(fdm, strlen(fdm), &s2, &a2, mb2, sizeof mb2) == SDCP_HAS_STATUS);
    assert(strstr(s2, "\"TempOfNozzle\":219.6") && strstr(s2, "\"Progress\":14") && strstr(s2, "\"BoxFan\":40"));
    free(s2); s2 = NULL;

    // A status too long to send whole keeps what every printer has.
    char *longmsg = malloc(4096);
    int k = snprintf(longmsg, 4096, "{\"Status\":{\"CurrentStatus\":[1],\"PrintInfo\":{\"Status\":3,\"CurrentLayer\":7},\"Pad\":\"");
    memset(longmsg + k, 'p', 3000);
    strcpy(longmsg + k + 3000, "\"}}");
    assert(sdcp_take(longmsg, strlen(longmsg), &s2, &a2, mb2, sizeof mb2) == SDCP_HAS_STATUS);
    assert(strlen(s2) < 100 && strstr(s2, "\"CurrentLayer\":7") && !strstr(s2, "Pad"));
    free(s2); free(longmsg);

    // The two requests.
    char r[320];
    int len = sdcp_request(r, sizeof r, SDCP_CMD_STATUS, ID, "a1b2a1b2a1b2a1b2a1b2a1b2a1b2a1b2", 1687069655);
    assert(len > 0 && (size_t)len == strlen(r));
    assert(!strcmp(r, "{\"Id\":\"a1b2a1b2-a1b2-a1b2-a1b2-a1b2a1b2a1b2\",\"Data\":{\"Cmd\":0,\"Data\":{},"
                      "\"RequestID\":\"a1b2a1b2a1b2a1b2a1b2a1b2a1b2a1b2\",\"MainboardID\":\"ffffffff00000001\","
                      "\"TimeStamp\":1687069655,\"From\":0},\"Topic\":\"sdcp/request/ffffffff00000001\"}"));
    assert(sdcp_request(r, sizeof r, SDCP_CMD_ATTRS, ID, "a1b2a1b2a1b2a1b2a1b2a1b2a1b2a1b2", 1) > 0 && strstr(r, "\"Cmd\":1,"));
    assert(sdcp_request(r, sizeof r, 0, "", "a1b2a1b2a1b2a1b2a1b2a1b2a1b2a1b2", 1) == 0);          // no printer id yet
    assert(sdcp_request(r, sizeof r, 0, "a\"b/c", "a1b2a1b2a1b2a1b2a1b2a1b2a1b2a1b2", 1) == 0);
    assert(sdcp_request(r, sizeof r, 0, ID, "short", 1) == 0);
    assert(sdcp_request(r, 100, 0, ID, "a1b2a1b2a1b2a1b2a1b2a1b2a1b2a1b2", 1) == 0);               // does not fit

    free(status); free(attrs);
    puts("sdcp all ok");
    return 0;
}
