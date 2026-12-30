// NuVoxel Panel — the gateway (see gateway.h).
#include "gateway.h"
#include "esp_attr.h"
#include "psram_task.h"
#include "fiq_report.h"
#include "zebra_hs.h"
#include "gw_bambu.h"
#include "gw_sdcp.h"
#include "gw_proto.h"
#include "bambu_slot.h"
#include "ruida_proto.h"
#include "prusa_status.h"
#include "flashforge_status.h"
#include "http_once.h"
#include "spoolman_rules.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "sdkconfig.h"
#include "machine_view.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_http_client.h"

static const char *TAG = "gateway";

// What the device is called in a message the owner reads: a Relay, or a Panel.
#if __has_include("relay.h")
#include "relay.h"              // RELAY_PRODUCT: "Relay", or "Panel" on the CYD
#define GW_PRODUCT RELAY_PRODUCT
#else
#define GW_PRODUCT "Panel"
#endif
#define BAMBU_NO_MEMORY "Not enough memory on this " GW_PRODUCT " for a Bambu printer"

#define ZB_POLL_US     5000000LL     // status every 5 s
#define ZB_INFO_US     300000000LL   // model, firmware, width and dpi every 5 min
#define RD_IDLE_US     30000000LL    // a laser with no job running: every 30 s (see rd_poll)
#define GW_REPORT_US   30000000LL    // unchanged status is re-sent every 30 s
#define BAMBU_RETRY_US 60000000LL    // a Bambu connection that could not start, tried again
#define ZB_SETTLE_MS   1500          // between labels: a stream that lands while the head
                                     // still fires runs against the last job's settings
#define ZB_MAX_LABEL   (1024 * 1024) // a 4 x 8 in label at 300 dpi is ~360 KB; streamed, not held
#define PL_BODY_MAX    4096          // a PrusaLink answer; a status is under 1 KB
#define PL_REFUSED_US  30000000LL    // after a refused password, before the next try
#define FF_PORT        8898          // a FlashForge's; nothing else is asked for
#define FF_ANSWER_MAX  6144          // its answer with the headers; one is about 2 KB
#define FF_TIMEOUT_MS  3000          // the whole exchange, connecting included
#define FF_AWAY_US     30000000LL    // after a refusal or no answer, before the next try

#define RD_SETTINGS 91

typedef struct {
    bool    used;
    char    id[40];
    char    proto[12];
    gw_proto_t kind;               // which poller: from proto alone (gw_proto.h)
    char    ip[16];
    int     port;
    char    serial[32];            // bambu, flashforge
    char    access[40];            // bambu: the access code; prusalink: the password; flashforge: the check code
    char    user[24];              // prusalink
    gw_bambu_t *bambu;
    gw_sdcp_t  *sdcp;
    // what the device said
    int     fails;                 // consecutive failed polls: offline after 2
    bool    have;
    char    model[24], firmware[24], name[40];
    int     dpi, width_dots;
    int64_t info_us, poll_us, sent_us;
    uint32_t last_sum;             // of the last status sent: an unchanged one waits
    bool    printing;              // a label of ours is going to it now
    uint64_t rd_work;              // ruida: the work-time counter at the last poll
    uint64_t rd_jobs;              // jobs finished, at the last poll
    bool    rd_have_work;
    uint64_t rd_bed_x, rd_bed_y, rd_laser_s, rd_last_job_ms;   // slow reads
    uint64_t rd_on_s, rd_travel_x, rd_travel_y;
    uint32_t rd_set[RD_SETTINGS];  // machine settings, in rd_settings' order
    bool     rd_set_have[RD_SETTINGS];
    bool    rd_busy;               // a job was running at the last poll
    int64_t rd_job_start_us;
    char    rd_job[40];            // the running job's name; empty: not a stored file
    int     rd_name_tries;         // left to ask for it
    long    pl_job;                // prusalink: the job its name was read for, -1 none
    char    pl_job_name[64];
    char    pl_serial[32];
    int     pl_http;               // the last HTTP status, 0 no answer
    bool    ff_away;               // flashforge: refused or not answering, and logged
} gw_machine_t;

typedef struct { char id[40]; char job[40]; char ip[16]; int port; } gw_job_t;   // ip: only for gateway_print_at

static EXT_RAM_BSS_ATTR gw_machine_t s_m[GW_MAX];   // 8 KB: in PSRAM
// Only the gateway task touches s_m. What nuvoxel.com sends is queued for it: the
// MQTT client holds its own lock while it delivers a message, and publishing needs
// that lock, so a handler that waited for this task could stop both for good.
typedef struct { char id[40]; bool slot; cJSON *o; } gw_cmd_t;
static QueueHandle_t     s_cmds;
static QueueHandle_t     s_jobs;

int gateway_count(void)
{
    int n = 0;
    for (int i = 0; i < GW_MAX; i++) n += s_m[i].used;
    return n;
}

static gw_machine_t *find(const char *id)
{
    for (int i = 0; i < GW_MAX; i++) if (s_m[i].used && !strcmp(s_m[i].id, id)) return &s_m[i];
    return NULL;
}

static void queue_cmd(const char *id, const cJSON *o, bool slot)
{
    if (!s_cmds || !id || !id[0] || strlen(id) >= sizeof(s_m[0].id)) return;
    gw_cmd_t c = { .slot = slot, .o = cJSON_Duplicate(o, true) };
    strlcpy(c.id, id, sizeof(c.id));
    if (c.o && xQueueSend(s_cmds, &c, 0) == pdTRUE) return;
    cJSON_Delete(c.o);
    ESP_LOGW(TAG, "%s: too many messages waiting, one dropped", id);
}

void gateway_config(const char *id, const cJSON *cfg) { queue_cmd(id, cfg, false); }
void gateway_slot(const char *id, const cJSON *cmd)   { queue_cmd(id, cmd, true); }

// Stop reporting for a machine: close what it holds open and free its slot.
static void forget(gw_machine_t *m)
{
    gw_bambu_stop(m->bambu);
    gw_sdcp_stop(m->sdcp);
    memset(m, 0, sizeof(*m));
}

// 10/8, 172.16/12 or 192.168/16. The protocols the panel speaks HTTP and
// WebSocket to are held to the owner's own network, as Spoolman is.
static bool private_addr(const char *ip)
{
    struct in_addr a;
    return inet_pton(AF_INET, ip, &a) == 1 && sm_private_ip(ntohl(a.s_addr));
}

static const char *str_or(const cJSON *v, const char *def)
{
    return cJSON_IsString(v) && v->valuestring[0] ? v->valuestring : def;
}

// A Bambu printer's connection did not start: out of memory, as nothing else stops it.
static void bambu_failed(const gw_machine_t *m)
{
    ESP_LOGE(TAG, "%s: %s (internal RAM %u free, %u largest)", m->id, BAMBU_NO_MEMORY,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

static void apply_config(const char *id, const cJSON *cfg)
{
    const cJSON *proto = cJSON_GetObjectItem(cfg, "protocol");
    const cJSON *ip = cJSON_GetObjectItem(cfg, "ip");
    const cJSON *port = cJSON_GetObjectItem(cfg, "port");
    gw_machine_t *m = find(id);
    bool remove = !cJSON_IsString(proto) || !cJSON_IsString(ip) || !ip->valuestring[0];
    if (remove) {
#if CONFIG_FILLA_PANEL_MACHINES_SCREEN
        mv_remove(id);
#endif
        if (m) { ESP_LOGI(TAG, "no longer reporting for %s (%s)", m->id, m->proto); forget(m); }
        return;
    }
    gw_proto_t kind = gw_proto_of(proto->valuestring);
    bool bambu = kind == GW_PROTO_BAMBU;
    bool ruida = kind == GW_PROTO_RUIDA;
    bool prusa = kind == GW_PROTO_PRUSALINK;
    bool sdcp = kind == GW_PROTO_SDCP;
    bool flash = kind == GW_PROTO_FLASHFORGE;
    if (kind == GW_PROTO_NONE) {
        ESP_LOGW(TAG, "%s: protocol %s is not supported yet", id, proto->valuestring);
        return;
    }
    if ((prusa || sdcp || flash) && !private_addr(ip->valuestring)) {
        ESP_LOGW(TAG, "%s: %s is not an address on a private network", id, ip->valuestring);
        return;
    }
    // A Prusa's password: PrusaLink's, from the printer's screen. Never logged.
    const char *user = prusa ? str_or(cJSON_GetObjectItem(cfg, "username"), "maker") : "";
    const char *key = prusa ? str_or(cJSON_GetObjectItem(cfg, "apiKey"), "") : "";
    if (prusa && (!key[0] || strlen(key) >= sizeof(s_m[0].access) || strlen(user) >= sizeof(s_m[0].user))) {
        ESP_LOGW(TAG, "%s: a Prusa printer needs its PrusaLink password", id);
        return;
    }
    const cJSON *serial = cJSON_GetObjectItem(cfg, "serialNumber"), *access = cJSON_GetObjectItem(cfg, "accessCode");
    if (bambu && (!cJSON_IsString(serial) || !cJSON_IsString(access) || !serial->valuestring[0] || !access->valuestring[0])) {
        ESP_LOGW(TAG, "%s: a Bambu printer needs its serial number and access code", id);
        return;
    }
    // A FlashForge's check code, from the printer's screen. Never logged.
    const char *ff_sn = flash ? str_or(serial, "") : "", *ff_code = flash ? str_or(cJSON_GetObjectItem(cfg, "checkCode"), "") : "";
    if (flash && (!ff_sn[0] || !ff_code[0] || strlen(ff_sn) >= sizeof(s_m[0].serial) || strlen(ff_code) >= sizeof(s_m[0].access))) {
        ESP_LOGW(TAG, "%s: a FlashForge printer needs its serial number and check code", id);
        return;
    }
    if (!m) for (int i = 0; i < GW_MAX && !m; i++) if (!s_m[i].used) m = &s_m[i];
    if (!m) { ESP_LOGW(TAG, "%s: already reporting for %d machines", id, GW_MAX); return; }
    int want_port = flash ? FF_PORT : cJSON_IsNumber(port) && port->valueint > 0 && port->valueint < 65536 && !ruida ? port->valueint
                  : ruida ? 50200 : prusa ? 80 : sdcp ? 3030 : 9100;
    bool same = m->used && !strcmp(m->ip, ip->valuestring) && !strcmp(m->proto, proto->valuestring) &&
                (!bambu || (!strcmp(m->serial, serial->valuestring) && !strcmp(m->access, access->valuestring))) &&
                (!prusa || (!strcmp(m->user, user) && !strcmp(m->access, key))) &&
                (!flash || (!strcmp(m->serial, ff_sn) && !strcmp(m->access, ff_code))) &&
                (!sdcp || m->port == want_port);
    if (!same) {
        forget(m);
        m->used = true;
        m->pl_job = -1;
        strlcpy(m->id, id, sizeof(m->id));
        strlcpy(m->proto, proto->valuestring, sizeof(m->proto));
        m->kind = kind;
        strlcpy(m->ip, ip->valuestring, sizeof(m->ip));
        ESP_LOGI(TAG, "reporting for %s: %s at %s", m->id, m->proto, m->ip);
        if (bambu) {
            snprintf(m->serial, sizeof(m->serial), "%s", serial->valuestring);
            snprintf(m->access, sizeof(m->access), "%s", access->valuestring);
            m->bambu = gw_bambu_start(m->id, m->ip, m->serial, m->access);
            // Still a Bambu printer: the gateway task says why, and tries again.
            if (!m->bambu) bambu_failed(m);
            m->poll_us = esp_timer_get_time();
        }
        if (prusa) {
            strlcpy(m->user, user, sizeof(m->user));
            strlcpy(m->access, key, sizeof(m->access));
        }
        if (flash) {
            strlcpy(m->serial, ff_sn, sizeof(m->serial));
            strlcpy(m->access, ff_code, sizeof(m->access));
        }
        if (sdcp) m->sdcp = gw_sdcp_start(m->id, m->ip, want_port);
    }
    m->port = want_port;
#if CONFIG_FILLA_PANEL_MACHINES_SCREEN
    mv_set(id, m->proto, str_or(cJSON_GetObjectItem(cfg, "name"), ""));
#endif
}

void gateway_print(const char *id, const char *job_id) { gateway_print_at(id, job_id, "", 0); }

void gateway_print_at(const char *id, const char *job_id, const char *ip, int port)
{
    if (!s_jobs || !id || !job_id) return;
    gw_job_t j = { .port = port > 0 && port < 65536 ? port : 9100 };
    if (ip[0] && private_addr(ip)) strlcpy(j.ip, ip, sizeof(j.ip));
    strlcpy(j.id, id, sizeof(j.id));
    strlcpy(j.job, job_id, sizeof(j.job));
    if (xQueueSend(s_jobs, &j, 0) != pdTRUE) {
        ESP_LOGW(TAG, "print queue full: job %s dropped", job_id);
        char b[160];
        snprintf(b, sizeof(b), "{\"jobId\":\"%s\",\"status\":\"failed\",\"errorMessage\":\"The panel's print queue is full\"}", job_id);
        fiq_report_publish("print/status", b, 1, false);
    }
}

static void apply_slot(const char *id, const cJSON *cmd)
{
    gw_machine_t *m = find(id);
    if (m && m->bambu) { gw_bambu_slot(m->bambu, cmd); return; }
    // Not a Bambu printer this panel bridges: say so, so nuvoxel.com shows the settings.
    const cJSON *rid = cJSON_GetObjectItem(cmd, "requestId");
    if (!cJSON_IsString(rid) || strlen(rid->valuestring) >= 40) return;
    char ch[64];
    snprintf(ch, sizeof(ch), "machine/%s/slot/result", id);
    bool no_memory = m && m->kind == GW_PROTO_BAMBU;
    char *js = no_memory ? bambu_slot_result(rid->valuestring, "failed", BAMBU_NO_MEMORY, 0)
                         : bambu_slot_result(rid->valuestring, "unsupported", "This panel does not bridge that printer", 0);
    if (js) fiq_report_publish(ch, js, 1, false);
    free(js);
}

static void run_cmds(void)
{
    gw_cmd_t c;
    while (xQueueReceive(s_cmds, &c, 0) == pdTRUE) {
        if (c.slot) apply_slot(c.id, c.o); else apply_config(c.id, c.o);
        cJSON_Delete(c.o);
    }
}

// ── Zebra: TCP to its raw port ───────────────────────────────────────────────
static int zb_connect(const char *ip, int port)
{
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port) };
    if (inet_pton(AF_INET, ip, &a.sin_addr) != 1) return -1;
    int s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) return -1;
    int fl = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, fl | O_NONBLOCK);
    int r = connect(s, (struct sockaddr *)&a, sizeof(a));
    if (r && errno == EINPROGRESS) {
        fd_set w; FD_ZERO(&w); FD_SET(s, &w);
        struct timeval tv = { .tv_sec = 3 };
        int err = 0; socklen_t el = sizeof(err);
        r = (select(s + 1, NULL, &w, NULL, &tv) == 1 && !getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &el) && !err) ? 0 : -1;
    }
    if (r) { close(s); return -1; }
    fcntl(s, F_SETFL, fl);
    struct timeval tv = { .tv_sec = 10 };
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    return s;
}

static bool send_all(int s, const void *p, size_t n)
{
    const uint8_t *b = p;
    while (n) {
        int k = send(s, b, n, 0);
        if (k <= 0) return false;
        b += k; n -= (size_t)k;
    }
    return true;
}

// Send q and read the reply until `etx` ETX bytes (or a line, for getvar), or 2 s.
static int zb_query(const gw_machine_t *m, const char *q, char *out, size_t max, int etx)
{
    int s = zb_connect(m->ip, m->port);
    if (s < 0) return -1;
    int got = 0;
    if (send_all(s, q, strlen(q))) {
        int64_t end = esp_timer_get_time() + 2000000;
        while (got < (int)max - 1 && esp_timer_get_time() < end) {
            fd_set r; FD_ZERO(&r); FD_SET(s, &r);
            struct timeval tv = { .tv_usec = 200000 };
            if (select(s + 1, &r, NULL, NULL, &tv) <= 0) continue;
            int k = recv(s, out + got, max - 1 - got, 0);
            if (k <= 0) break;
            got += k;
            out[got] = 0;
            if (etx) { int c = 0; for (int i = 0; i < got; i++) c += out[i] == 0x03; if (c >= etx) break; }
            else if (got >= 2 && out[got - 1] == '"') break;   // getvar: a quoted value
        }
    }
    out[got] = 0;
    close(s);
    return got;
}

static void zb_getvar(const gw_machine_t *m, const char *name, char *out, size_t n)
{
    char q[96], r[96];
    snprintf(q, sizeof(q), "! U1 getvar \"%s\"\r\n", name);
    out[0] = 0;
    if (zb_query(m, q, r, sizeof(r), 0) <= 0) return;
    char *a = strchr(r, '"'), *b = a ? strchr(a + 1, '"') : NULL;
    if (!a || !b) return;
    *b = 0;
    strlcpy(out, a + 1, n);
}

static void zb_info(gw_machine_t *m)
{
    char v[24];
    zb_getvar(m, "device.product_name", m->model, sizeof(m->model));
    zb_getvar(m, "appl.name", m->firmware, sizeof(m->firmware));
    zb_getvar(m, "device.friendly_name", m->name, sizeof(m->name));
    zb_getvar(m, "head.resolution.in_dpi", v, sizeof(v));
    if (atoi(v) > 0) m->dpi = atoi(v);
    zb_getvar(m, "ezpl.print_width", v, sizeof(v));
    if (atoi(v) > 0) m->width_dots = atoi(v);
    m->info_us = esp_timer_get_time();
}

static void report(gw_machine_t *m, const char *json)
{
    int64_t now = esp_timer_get_time();
    uint32_t sum = 2166136261u;   // FNV-1a: keeping the text itself cost over 5 KB
    for (const char *p = json; *p; p++) sum = (sum ^ (uint8_t)*p) * 16777619u;
    if (m->sent_us && sum == m->last_sum && now - m->sent_us < GW_REPORT_US) return;
    char ch[64];
    snprintf(ch, sizeof(ch), "machine/%s", m->id);
    if (fiq_report_publish(ch, json, 0, false)) {
        m->last_sum = sum;
        m->sent_us = now;
    }
}

// ── Ruida laser controller ─────────────────────────────────────────────────
// Memory reads only, over a TCP connection opened for each poll and closed at
// once: the controller serves one TCP client at a time. Reads are not free: on the
// RDC8445S, LightBurn's Send (over UDP) failed while it was polled every 5 s and
// worked once that stopped, and frequent reads got in the way of its keypad. Files
// are sent and keys pressed mostly between jobs, so an idle laser is read only every
// RD_IDLE_US. That makes a clash rare, not impossible.

// Addresses and bits as laser-cutterd (github.com/romkey/laser-cutterd) and
// meerk40t read them; all but the paused bit checked against the RDC8445S, a real job
// and LightBurn's machine info.
#define RD_STATUS   0x0400   // bits below
#define RD_ST_JOB     0x00000001u
#define RD_ST_PAUSED  0x00000002u   // meerk40t calls it "part end"
#define RD_ST_MOVING  0x01000000u
#define RD_WORKTIME 0x0402   // total processing time, s
#define RD_LAST_JOB 0x0408   // the last job's time, ms
#define RD_LASER_S  0x0411   // total laser-on time, s
#define RD_ON_TIME  0x0401   // total powered-on time, s
#define RD_TRAVEL_X 0x0423   // total travel, m
#define RD_TRAVEL_Y 0x0433
#define RD_JOB_LEN  0x0620   // job length / done, mm: progress (junk before the first job)
#define RD_JOB_DONE 0x0621
#define RD_BED_X    0x0026   // travel, um
#define RD_BED_Y    0x0036
#define RD_JOBS     0x0403   // jobs finished
#define RD_DOCS     0x0405   // jobs stored on the controller
#define RD_DOC      0x0605   // the current file's number in that list; 0: none
#define RD_POS_X    0x0421   // um
#define RD_POS_Y    0x0431
#define RD_POS_Z    0x0441
#define RD_NONE     0xF2390000ull   // the answer for an address it does not have
#define RD_CARD     0x057E
#define RD_FIRMWARE 0x057F

// Machine settings: the registers behind LightBurn's Machine Settings window, all checked
// against its saved settings on the RDC8445S. They go up as the controller gives them,
// keyed by address as in LightBurn's file ("26": 710000); nuvoxel.com names them.
// Read only: the gateway never writes one.
static const uint16_t rd_settings[RD_SETTINGS] = {
    0x0004, 0x0005, 0x000B, 0x000C, 0x000E, 0x0010, 0x0011, 0x0012, 0x0013, 0x0017,
    0x0018, 0x0019, 0x001A, 0x001B, 0x001C, 0x001D, 0x0020, 0x0021, 0x0023, 0x0024,
    0x0025, 0x0026, 0x0027, 0x0028, 0x0029, 0x002A, 0x002B, 0x0030, 0x0031, 0x0033,
    0x0034, 0x0035, 0x0036, 0x0037, 0x0038, 0x0039, 0x003A, 0x003B, 0x0040, 0x0041,
    0x0043, 0x0044, 0x0045, 0x0046, 0x0047, 0x0048, 0x0049, 0x004A, 0x0050, 0x0051,
    0x0053, 0x0054, 0x0055, 0x0056, 0x0057, 0x0058, 0x0059, 0x005A, 0x0200, 0x0201,
    0x0202, 0x0203, 0x0209, 0x020A, 0x020E, 0x0215, 0x0216, 0x021A, 0x021B, 0x021C,
    0x021F, 0x0221, 0x0224, 0x0225, 0x0226, 0x022D, 0x0231, 0x0232, 0x0233, 0x0234,
    0x0235, 0x0237, 0x0238, 0x023D, 0x0240, 0x0241, 0x0242, 0x0243, 0x030F, 0x0351,
    0x0352,
};

static bool rd_read(int s, uint16_t addr, uint64_t *v, char *str, size_t cap)
{
    uint8_t req[4];
    ruida_read_req(addr, req);
    if (!send_all(s, req, sizeof(req))) return false;
    uint8_t buf[64]; size_t n = 0;
    int64_t end = esp_timer_get_time() + 800000;
    while (n < sizeof(buf) && esp_timer_get_time() < end) {
        int k = recv(s, buf + n, sizeof(buf) - n, 0);
        if (k <= 0) { if (errno == EAGAIN || errno == EWOULDBLOCK) continue; return false; }
        for (int i = 0; i < k; i++) buf[n + i] = ruida_unswizzle(buf[n + i]);
        n += (size_t)k;
        if (str ? ruida_find_str(buf, n, addr, str, cap) : ruida_find_value(buf, n, addr, v)) return true;
    }
    return false;
}

// The running job's name, when it is one of the files stored on the controller. The
// answer can go missing while the head moves; the caller asks again at the next poll.
static bool rd_job_name(int s, uint64_t docs, char *out, size_t cap)
{
    uint64_t n;
    out[0] = 0;
    if (!rd_read(s, RD_DOC, &n, NULL, 0)) return false;
    uint8_t req[4];
    if (n == 0 || n > docs || !ruida_name_req((int)n, req)) return true;   // sent straight from LightBurn
    if (!send_all(s, req, sizeof(req))) return false;
    uint8_t buf[96]; size_t len = 0;
    int64_t end = esp_timer_get_time() + 600000;
    while (len < sizeof(buf) && esp_timer_get_time() < end) {
        int k = recv(s, buf + len, sizeof(buf) - len, 0);
        if (k <= 0) { if (errno == EAGAIN || errno == EWOULDBLOCK) continue; return false; }
        for (int i = 0; i < k; i++) buf[len + i] = ruida_unswizzle(buf[len + i]);
        len += (size_t)k;
        if (ruida_find_name(buf, len, (int)n, out, cap)) return true;
        out[0] = 0;   // part of a name is no name
    }
    return false;
}

static void rd_poll(gw_machine_t *m)
{
    int64_t now = esp_timer_get_time();
    m->poll_us = now;
    int s = zb_connect(m->ip, m->port);
    uint64_t st = 0, work = 0, jobs = 0, docs = 0, x = 0, y = 0, z = 0, len = 0, done = 0;
    bool ok = false, have_prog = false;
    if (s >= 0) {
        struct timeval tv = { .tv_usec = 200000 };
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        if (!m->have || now - m->info_us >= ZB_INFO_US) {
            uint64_t card = 0;
            if (rd_read(s, RD_FIRMWARE, NULL, m->firmware, sizeof(m->firmware))) m->info_us = now;
            if (rd_read(s, RD_CARD, &card, NULL, 0)) snprintf(m->model, sizeof(m->model), "Ruida card %08llx", (unsigned long long)card);
            rd_read(s, RD_BED_X, &m->rd_bed_x, NULL, 0);
            rd_read(s, RD_BED_Y, &m->rd_bed_y, NULL, 0);
            rd_read(s, RD_LASER_S, &m->rd_laser_s, NULL, 0);
            rd_read(s, RD_ON_TIME, &m->rd_on_s, NULL, 0);
            rd_read(s, RD_TRAVEL_X, &m->rd_travel_x, NULL, 0);
            rd_read(s, RD_TRAVEL_Y, &m->rd_travel_y, NULL, 0);
            rd_read(s, RD_LAST_JOB, &m->rd_last_job_ms, NULL, 0);
            for (int i = 0; i < RD_SETTINGS; i++) {
                uint64_t v;
                if (!rd_read(s, rd_settings[i], &v, NULL, 0)) break;   // the link is gone: next time
                if (v == RD_NONE) continue;
                m->rd_set[i] = (uint32_t)v; m->rd_set_have[i] = true;
            }
        }
        ok = rd_read(s, RD_STATUS, &st, NULL, 0) && rd_read(s, RD_WORKTIME, &work, NULL, 0) &&
             rd_read(s, RD_JOBS, &jobs, NULL, 0) && rd_read(s, RD_DOCS, &docs, NULL, 0) &&
             rd_read(s, RD_POS_X, &x, NULL, 0) && rd_read(s, RD_POS_Y, &y, NULL, 0) && rd_read(s, RD_POS_Z, &z, NULL, 0);
        if (ok && (st & RD_ST_JOB)) {
            have_prog = rd_read(s, RD_JOB_LEN, &len, NULL, 0) && rd_read(s, RD_JOB_DONE, &done, NULL, 0);
            if (!m->rd_busy) { m->rd_job[0] = 0; m->rd_name_tries = 5; }
            if (m->rd_name_tries > 0) {
                if (rd_job_name(s, docs, m->rd_job, sizeof(m->rd_job))) m->rd_name_tries = 0;
                else m->rd_name_tries--;
            }
        }
        // A job ended since the last poll, seen running or not: its time, from the controller.
        if (ok && m->rd_have_work && jobs != m->rd_jobs) rd_read(s, RD_LAST_JOB, &m->rd_last_job_ms, NULL, 0);
        close(s);
    }
    if (!ok) {
        if (++m->fails < 2) return;
        report(m, "{\"state\":\"offline\",\"message\":\"The panel cannot reach the controller\"}");
        return;
    }
    m->fails = 0;
    m->have = true;
    // State from the status bits; the processing-time counter moving is the
    // fallback, should a firmware not set the job bit. It also moves when a job ends,
    // and then the job count does too: that one is over, not running.
    bool counted = m->rd_have_work && work != m->rd_work && jobs == m->rd_jobs;
    m->rd_work = work; m->rd_jobs = jobs; m->rd_have_work = true;
    bool job = (st & RD_ST_JOB) || counted, paused = job && (st & RD_ST_PAUSED);
    if (job && !m->rd_busy) m->rd_job_start_us = now;
    m->rd_busy = job;
    const char *state = !job ? "idle" : paused ? "pause" : "run";
    const char *msg = !job ? ((st & RD_ST_MOVING) ? "Moving" : "Idle") : paused ? "Paused" : "Running a job";
    char prog[112] = "", pct[32] = "", name[56] = "";
    if (job && have_prog && len > 0 && len < (1ull << 31) && done <= len)
        snprintf(pct, sizeof(pct), "\"progress\":%.1f", 100.0 * (double)done / (double)len);
    if (job && m->rd_job[0]) snprintf(name, sizeof(name), "\"name\":\"%s\"", m->rd_job);
    if (pct[0] || name[0]) snprintf(prog, sizeof(prog), "\"job\":{%s%s%s},", name, pct[0] && name[0] ? "," : "", pct);
    if (!job) m->sent_us = 0;   // polled this seldom, every idle status goes up
    static EXT_RAM_BSS_ATTR char set[1400], js[2200];   // only this task's: off its stack
    int sn = 0; set[0] = 0;
    for (int i = 0; i < RD_SETTINGS; i++) {
        if (!m->rd_set_have[i]) continue;
        int k = snprintf(set + sn, sizeof(set) - sn, "%s\"%x\":%lu", sn ? "," : "", rd_settings[i], (unsigned long)m->rd_set[i]);
        if (k >= (int)sizeof(set) - sn) { set[sn] = 0; break; }   // never half a setting
        sn += k;
    }
    snprintf(js, sizeof(js),
             "{\"state\":\"%s\",\"message\":\"%s\",%s\"model\":\"%s\",\"firmware\":\"%s\","
             "\"position\":{\"x\":%.3f,\"y\":%.3f,\"z\":%.3f},\"moving\":%s,"
             "\"bed\":{\"x\":%.0f,\"y\":%.0f},\"jobElapsedS\":%lld,\"lastJobS\":%.1f,"
             "\"processingHours\":%.1f,\"laserHours\":%.1f,\"onHours\":%.1f,"
             "\"travelM\":{\"x\":%llu,\"y\":%llu},\"statusWord\":%llu,"
             "\"jobsCompleted\":%llu,\"storedJobs\":%llu,\"settings\":{%s}}",
             state, msg, prog, m->model, m->firmware,
             ruida_signed(x) / 1000.0, ruida_signed(y) / 1000.0, ruida_signed(z) / 1000.0,
             (st & RD_ST_MOVING) ? "true" : "false",
             m->rd_bed_x / 1000.0, m->rd_bed_y / 1000.0,
             job ? (long long)((now - m->rd_job_start_us) / 1000000) : 0LL,
             m->rd_last_job_ms / 1000.0, work / 3600.0, m->rd_laser_s / 3600.0, m->rd_on_s / 3600.0,
             (unsigned long long)m->rd_travel_x, (unsigned long long)m->rd_travel_y,
             (unsigned long long)st, (unsigned long long)jobs, (unsigned long long)docs, set);
    report(m, js);
}

// ── Prusa: PrusaLink over HTTP ──────────────────────────────────────────────
// Reads only (prusa_status.h): the status every poll, the job's name once a job,
// the printer's name and firmware now and then. The password goes as HTTP Digest,
// which the printers ask for, and as X-Api-Key, which PrusaLink on a Raspberry Pi
// and older printer firmware take instead.
typedef struct { char *out; size_t cap, len; } pl_body_t;

static esp_err_t pl_on(esp_http_client_event_t *e)
{
    pl_body_t *b = e->user_data;
    // A header starts an answer: the 401 that asks for the password comes first,
    // and its body must not stay in front of the real one.
    if (e->event_id == HTTP_EVENT_ON_HEADER) b->len = 0;
    else if (e->event_id == HTTP_EVENT_ON_DATA && e->data_len > 0) {
        size_t n = (size_t)e->data_len;
        if (n > b->cap - 1 - b->len) n = b->cap - 1 - b->len;
        memcpy(b->out + b->len, e->data, n);
        b->len += n;
    }
    return ESP_OK;
}

// GET a path from the printer into out (NUL-ended). The HTTP status, 0 for no answer.
static int pl_get(const gw_machine_t *m, const char *path, char *out, size_t cap)
{
    char url[96];
    snprintf(url, sizeof(url), "http://%s:%d%s", m->ip, m->port, path);
    pl_body_t b = { .out = out, .cap = cap };
    esp_http_client_config_t cfg = {
        .url = url,
        .username = m->user,
        .password = m->access,                 // used once the printer asks for Digest
        .max_authorization_retries = 2,
        .disable_auto_redirect = true,     // nowhere but the printer
        .timeout_ms = 4000,
        .event_handler = pl_on,
        .user_data = &b,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) { out[0] = 0; return 0; }
    esp_http_client_set_header(c, "X-Api-Key", m->access);
    esp_http_client_set_header(c, "Accept", "application/json");
    // An answer the client gives up on (a 401 it cannot sign in to) is still an answer.
    esp_err_t err = esp_http_client_perform(c);
    int st = esp_http_client_get_status_code(c);
    if (st < 100 || (err != ESP_OK && st == 200)) st = 0;
    esp_http_client_cleanup(c);
    out[b.len] = 0;
    return st;
}

static void pl_poll(gw_machine_t *m)
{
    int64_t now = esp_timer_get_time();
    m->poll_us = now;
    // The answer, and behind it room for what goes up.
    char *body = malloc(2 * PL_BODY_MAX);
    if (!body) return;
    char *up = body + PL_BODY_MAX;
    int st = pl_get(m, "/api/v1/status", body, PL_BODY_MAX);
    size_t len = strlen(body);
    char js[160];
    if (st != 200 || prusa_job_id(body, len) == -1) {
        // No job, or no status at all: either way the last job's name is done with.
        m->pl_job = -1;
        m->pl_job_name[0] = 0;
    }
    if (st != 200) {
        if (st != m->pl_http) ESP_LOGW(TAG, "%s: PrusaLink at %s answered HTTP %d", m->id, m->ip, st);
        m->pl_http = st;
        if (st == 0 && ++m->fails < 2) { free(body); return; }
        const char *msg = st == 401 || st == 403 ? "The printer refused the PrusaLink password"
                        : st == 404 ? "The printer's firmware is too old for PrusaLink status"
                        : st ? "PrusaLink answered with an error" : "The panel cannot reach the printer";
        snprintf(js, sizeof(js), "{\"state\":\"offline\",\"message\":\"%s\",\"http\":%d}", msg, st);
        report(m, js);
        // A wrong password is not tried every 5 s: the next poll is 30 s away.
        if (st == 401 || st == 403) m->poll_us = now + PL_REFUSED_US - ZB_POLL_US;
        free(body);
        return;
    }
    m->pl_http = st;
    m->fails = 0;
    long job = prusa_job_id(body, len);
    char *more = NULL;
    if ((job != -1 && job != m->pl_job) || !m->have || now - m->info_us >= ZB_INFO_US) more = malloc(PL_BODY_MAX);
    if (more && job != -1 && job != m->pl_job) {
        // A new job: its name, asked for once.
        m->pl_job = job;
        m->pl_job_name[0] = 0;
        if (pl_get(m, "/api/v1/job", more, PL_BODY_MAX) == 200)
            prusa_job_name(more, strlen(more), m->pl_job_name, sizeof(m->pl_job_name));
    }
    if (more && (!m->have || now - m->info_us >= ZB_INFO_US)) {
        if (pl_get(m, "/api/version", more, PL_BODY_MAX) == 200)
            prusa_version(more, strlen(more), m->name, sizeof(m->name), m->firmware, sizeof(m->firmware));
        // The serial number is on /api/v1/info; older firmware has no such path, and simply has none.
        if (pl_get(m, "/api/v1/info", more, PL_BODY_MAX) == 200)
            prusa_info_serial(more, strlen(more), m->pl_serial, sizeof(m->pl_serial));
        m->info_us = now;
        m->have = true;
    }
    free(more);
    if (prusa_status_json(body, len, m->pl_job_name, m->name, m->firmware, m->pl_serial, up, PL_BODY_MAX)) report(m, up);
    else report(m, "{\"state\":\"offline\",\"message\":\"PrusaLink sent a status the panel cannot read\"}");
    free(body);
}

// ── FlashForge: POST /detail over HTTP ──────────────────────────────────────
// One request, and the only one made: /detail, which reads (flashforge_status.h).
// Not run against a real printer yet.
static void ff_poll(gw_machine_t *m)
{
    int64_t now = esp_timer_get_time();
    m->poll_us = now;
    char *buf = malloc(FF_ANSWER_MAX);     // the answer, and then in its place what goes up
    if (!buf) return;
    char req[512], *body = NULL;           // both strings, every character escaped
    size_t len = 0;
    int st = ff_request(m->serial, m->access, req, sizeof(req))
           ? http_once_post(m->ip, m->port, "/detail", req, FF_TIMEOUT_MS, buf, FF_ANSWER_MAX, &body, &len) : HTTP_ONCE_BAD;
    // One missed answer may be a printer that is busy: say offline after two.
    if (st == HTTP_ONCE_NO_ANSWER && ++m->fails < 2) { free(buf); return; }
    if (st != HTTP_ONCE_NO_ANSWER) m->fails = 0;
    ff_answer_t a = st == 200 ? ff_status_json(body, len, m->access, buf, FF_ANSWER_MAX) : FF_UNREADABLE;
    if (a == FF_STATUS) {
        m->ff_away = false;
        report(m, buf);
    } else {
        if (!m->ff_away) ESP_LOGW(TAG, "%s: FlashForge at %s: %s (%d)", m->id, m->ip,
                                  a == FF_REFUSED ? "refused" : st == HTTP_ONCE_NO_ANSWER ? "no answer" : "not a status", st);
        m->ff_away = true;
        m->poll_us = now + FF_AWAY_US - ZB_POLL_US;
        m->sent_us = 0;                    // polled as seldom as it is re-sent: send each
        report(m, a == FF_REFUSED ? buf
                : st == HTTP_ONCE_NO_ANSWER ? "{\"state\":\"offline\",\"message\":\"The panel cannot reach the printer\"}"
                : "{\"state\":\"offline\",\"message\":\"The printer sent a status the panel cannot read\"}");
    }
    free(buf);
}

static void zb_poll(gw_machine_t *m)
{
    int64_t now = esp_timer_get_time();
    m->poll_us = now;
    char r[256];
    zebra_hs_t hs;
    bool ok = zb_query(m, "~HS\r\n", r, sizeof(r), 3) > 0 && zebra_hs_parse(r, &hs);
    if (!ok) {
        if (++m->fails >= 2) report(m, "{\"state\":\"offline\",\"message\":\"No answer on the printer's raw port\"}");
        return;
    }
    if (m->fails || !m->info_us || now - m->info_us > ZB_INFO_US) zb_info(m);
    m->fails = 0;
    const char *state = "idle", *msg = "";
    if (hs.paper_out)                        { state = "error"; msg = "Out of labels"; }
    else if (hs.head_open)                   { state = "error"; msg = "Print head open"; }
    else if (hs.ribbon_out)                  { state = "error"; msg = "Out of ribbon"; }
    else if (hs.temp_under || hs.temp_over)  { state = "error"; msg = hs.temp_over ? "Print head too hot" : "Print head too cold"; }
    else if (hs.paused)                      { state = "paused"; msg = "Paused"; }
    else if (m->printing || hs.formats > 0 || hs.labels_remaining > 0) state = "printing";
    char js[512];
    snprintf(js, sizeof(js),
             "{\"state\":\"%s\"%s%s%s,\"model\":\"%s\",\"firmware\":\"%s\",\"name\":\"%s\",\"paperOut\":%s,"
             "\"headOpen\":%s,\"ribbonOut\":%s,\"paused\":%s,\"bufferFull\":%s,\"tempUnder\":%s,\"tempOver\":%s,"
             "\"labelsRemaining\":%d,\"labelLengthDots\":%d,\"widthDots\":%d,\"dpi\":%d}",
             state, msg[0] ? ",\"message\":\"" : "", msg, msg[0] ? "\"" : "", m->model, m->firmware, m->name,
             hs.paper_out ? "true" : "false", hs.head_open ? "true" : "false", hs.ribbon_out ? "true" : "false",
             hs.paused ? "true" : "false", hs.buffer_full ? "true" : "false", hs.temp_under ? "true" : "false",
             hs.temp_over ? "true" : "false", hs.labels_remaining, hs.label_length, m->width_dots, m->dpi);
    report(m, js);
}

// ── Printing ─────────────────────────────────────────────────────────────────
static void print_status(const char *job, const char *status, const char *err)
{
    char b[256];
    if (err) snprintf(b, sizeof(b), "{\"jobId\":\"%s\",\"status\":\"%s\",\"errorMessage\":\"%s\"}", job, status, err);
    else snprintf(b, sizeof(b), "{\"jobId\":\"%s\",\"status\":\"%s\"}", job, status);
    fiq_report_publish("print/status", b, 1, false);
}

// A label goes from nuvoxel.com to the printer as it arrives, a piece at a time
// (fiq_report_http_stream): nothing the size of the label is held. A Relay has no
// PSRAM, and its internal RAM is what TLS needs while the fetch is open.
typedef struct {
    const gw_machine_t *m;
    int    s;              // the printer's socket; -1 until the label starts
    const char *why;       // what went wrong, NULL while all is well
    // ZPL
    char   head[3]; int headn;   // the first three bytes past any whitespace: ^XA
    char   tail[3];              // the last three that were not whitespace: ^XZ
    // the bitmap
    int    width;
    size_t total, sent;          // bytes of the graphic, and how many went
} zb_stream_t;

static bool zb_ws(uint8_t c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

static bool zb_open(zb_stream_t *z, const void *head, size_t n)
{
    if ((z->s = zb_connect(z->m->ip, z->m->port)) < 0) { z->why = "The printer did not answer"; return false; }
    if (!send_all(z->s, head, n)) { z->why = "The connection to the printer broke"; return false; }
    return true;
}

// A ZPL label from nuvoxel.com, sent as it is. Anything that does not start ^XA is
// not ZPL: stop, and the caller asks for the bitmap.
static bool zb_zpl_piece(void *ctx, const fiq_http_head_t *h, const uint8_t *p, size_t n)
{
    zb_stream_t *z = ctx;
    if (h->status != 200) return false;
    if (z->s < 0) {
        while (n && !z->headn && zb_ws(*p)) { p++; n--; }
        while (n && z->headn < 3) { z->head[z->headn++] = (char)*p++; n--; }
        if (z->headn < 3) return true;                     // more to come
        if (memcmp(z->head, "^XA", 3)) return false;
        if (!zb_open(z, z->head, 3)) return false;
        memcpy(z->tail, "^XA", 3);
    }
    for (size_t i = 0; i < n; i++)
        if (!zb_ws(p[i])) { z->tail[0] = z->tail[1]; z->tail[1] = z->tail[2]; z->tail[2] = (char)p[i]; }
    if (n && !send_all(z->s, p, n)) { z->why = "The connection to the printer broke"; return false; }
    return true;
}

// The render (1-bit rows, MSB first, 1 = black) as one ZPL ^GFA graphic. Its size
// comes from the answer's headers, ahead of the rows, as ^GFA wants it first.
static bool zb_raw_piece(void *ctx, const fiq_http_head_t *h, const uint8_t *p, size_t n)
{
    zb_stream_t *z = ctx;
    if (h->status != 200) return false;
    if (z->s < 0) {
        int row = h->bytes_per_row > 0 ? h->bytes_per_row : (z->width + 7) / 8;
        long long total = h->label_height > 0 ? (long long)h->label_height * row : h->length;
        if (total <= 0 || total < row) { z->why = "The label rendered empty"; return false; }
        if (total > ZB_MAX_LABEL) { z->why = "The label is too large for the printer"; return false; }
        int rows = (int)(total / row);
        z->total = (size_t)rows * row;
        char head[128];
        snprintf(head, sizeof(head), "^XA^PW%d^LL%d^LH0,0^FO0,0^GFA,%u,%u,%d,", z->width, rows,
                 (unsigned)z->total, (unsigned)z->total, row);
        if (!zb_open(z, head, strlen(head))) return false;
    }
    static const char hex[] = "0123456789ABCDEF";
    static EXT_RAM_BSS_ATTR char chunk[1024];   // only the gateway task prints
    size_t k = 0;
    for (size_t i = 0; i < n && z->sent < z->total; i++, z->sent++) {
        chunk[k++] = hex[p[i] >> 4];
        chunk[k++] = hex[p[i] & 15];
        if (k == sizeof(chunk)) {
            if (!send_all(z->s, chunk, k)) { z->why = "The connection to the printer broke"; return false; }
            k = 0;
        }
    }
    if (k && !send_all(z->s, chunk, k)) { z->why = "The connection to the printer broke"; return false; }
    return true;
}

// A label cut short is cancelled on the printer (~JA, which it acts on at once), so
// half of it is not printed with the next one. Best effort: the link may be gone.
static void zb_finish(zb_stream_t *z, bool good, const char *trailer)
{
    if (z->s < 0) return;
    if (good && trailer && !send_all(z->s, trailer, strlen(trailer))) { z->why = "The connection to the printer broke"; good = false; }
    if (!good) {
        send_all(z->s, "\r\n~JA\r\n", 7);
        if (!z->why) z->why = "The label did not arrive whole";
    }
    close(z->s);
    z->s = -1;
}

static void do_print(const gw_job_t *j)
{
    gw_machine_t *mp = find(j->id), m;
    if (mp) { mp->printing = true; m = *mp; }
    if (!mp && j->ip[0]) {
        memset(&m, 0, sizeof(m));
        strlcpy(m.id, j->id, sizeof(m.id));
        strlcpy(m.ip, j->ip, sizeof(m.ip));
        m.port = j->port;
        m.kind = GW_PROTO_ZEBRA;
    } else if (!mp) { print_status(j->job, "failed", "The panel does not report for that printer"); return; }
    if (m.kind != GW_PROTO_ZEBRA) {
        if (mp) mp->printing = false;
        print_status(j->job, "failed", "That machine is not a label printer");
        return;
    }
    ESP_LOGI(TAG, "printing job %s on %s (%s)", j->job, m.name[0] ? m.name : m.ip, m.ip);
    print_status(j->job, "printing", NULL);

    if (!m.width_dots || !m.dpi) zb_info(&m);
    int width = m.width_dots > 0 ? m.width_dots : 832, dpi = m.dpi > 0 ? m.dpi : 203;
    // Native ZPL first: the printer sets the text in its own font and draws the QR
    // code itself. A server that has no ZPL (it answers with the bitmap), or no
    // answer at all, gets the bitmap path: the render wrapped as one ^GFA graphic.
    char path[160];
    snprintf(path, sizeof(path), "/api/v1/label/render?jobId=%s&width=%d&dpi=%d&format=zpl", j->job, width, dpi);
    zb_stream_t z = { .m = &m, .s = -1, .width = width };
    bool whole = false;
    int st = fiq_report_http_stream(path, zb_zpl_piece, &z, &whole);
    bool started = z.s >= 0 || z.why;
    if (z.s >= 0) zb_finish(&z, whole && !z.why && !memcmp(z.tail, "^XZ", 3), NULL);
    if (!started) {
        ESP_LOGI(TAG, "job %s: no ZPL (HTTP %d); sending the bitmap", j->job, st);
        snprintf(path, sizeof(path), "/api/v1/label/render?jobId=%s&width=%d&dpi=%d&format=raw", j->job, width, dpi);
        z = (zb_stream_t){ .m = &m, .s = -1, .width = width };
        st = fiq_report_http_stream(path, zb_raw_piece, &z, &whole);
        if (z.s >= 0) zb_finish(&z, whole && !z.why && z.sent == z.total, "^FS^XZ\r\n");
        else if (!z.why) z.why = st == 200 ? "The label rendered empty" : st ? "The label could not be rendered" : "nuvoxel.com did not answer";
    }
    const char *why = z.why;
    if (why) ESP_LOGW(TAG, "job %s failed: %s (HTTP %d)", j->job, why, st);
    print_status(j->job, why ? "failed" : "done", why);
    vTaskDelay(pdMS_TO_TICKS(ZB_SETTLE_MS));
    if ((mp = find(j->id))) mp->printing = false;
}

static void task(void *arg)
{
    (void)arg;
    for (;;) {
        gw_job_t j;
        bool job = xQueueReceive(s_jobs, &j, pdMS_TO_TICKS(500)) == pdTRUE;
        run_cmds();             // first: a job may be for a printer just added
        if (job) do_print(&j);
        int64_t now = esp_timer_get_time();
        static int64_t heap_log_us;
        if (now - heap_log_us >= 300000000LL) {
            heap_log_us = now;
            ESP_LOGI(TAG, "heap: internal %u free, %u largest, %u lowest; dma %u",
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
        }
        if (!fiq_report_registered()) continue;
        for (int i = 0; i < GW_MAX; i++) {
            gw_machine_t *mi = &s_m[i];
            if (!mi->used) continue;
            // The protocol decides the poller; a missing connection is not a reason
            // to try another.
            if (mi->kind == GW_PROTO_BAMBU) {
                if (!mi->bambu && now - mi->poll_us >= BAMBU_RETRY_US) {
                    mi->poll_us = now;
                    mi->bambu = gw_bambu_start(mi->id, mi->ip, mi->serial, mi->access);
                    if (!mi->bambu) bambu_failed(mi);
                }
                if (mi->bambu) gw_bambu_tick(mi->bambu);
                else report(mi, "{\"message\":\"" BAMBU_NO_MEMORY "\"}");   // no gcodeState: offline
                continue;
            }
            if (mi->kind == GW_PROTO_SDCP) { gw_sdcp_tick(mi->sdcp); continue; }
            if (mi->kind != GW_PROTO_RUIDA && mi->kind != GW_PROTO_PRUSALINK &&
                mi->kind != GW_PROTO_FLASHFORGE && mi->kind != GW_PROTO_ZEBRA) continue;
            bool quiet = mi->kind == GW_PROTO_RUIDA && mi->have && !mi->rd_busy;
            bool due = now - mi->poll_us >= (quiet ? RD_IDLE_US : ZB_POLL_US);
            gw_machine_t m = *mi;
            if (!due) continue;
            if (m.kind == GW_PROTO_RUIDA) rd_poll(&m);
            else if (m.kind == GW_PROTO_PRUSALINK) pl_poll(&m);
            else if (m.kind == GW_PROTO_FLASHFORGE) ff_poll(&m);
            else zb_poll(&m);
            // Keep what the poll learned unless the config changed meanwhile.
            if (s_m[i].used && !strcmp(s_m[i].id, m.id) && !strcmp(s_m[i].ip, m.ip)) {
                bool printing = s_m[i].printing;
                s_m[i] = m;
                s_m[i].printing = printing;
            }
        }
    }
}

void gateway_start(void)
{
    s_cmds = xQueueCreate(32, sizeof(gw_cmd_t));
    s_jobs = xQueueCreate(8, sizeof(gw_job_t));
    // A Prusa's Digest challenge has no "qop", which the HTTP client warns of at every poll.
    esp_log_level_set("HTTP_AUTH", ESP_LOG_ERROR);
    // Stack in PSRAM: this task never writes flash (which needs an internal stack).
    psram_task(task, "gateway", 16384, NULL, 3, NULL);
}
