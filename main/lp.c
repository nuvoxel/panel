// NuVoxel Panel — a Bluetooth LE label printer (see lp.h).
//
// The Phomemo protocol, as NuVoxel Scan speaks it (nuvoxel-scan scan/src/printer.cpp):
// service 0xFF00, write 0xFF02 (write without response), notify 0xFF03.
//   1B 4E 0D <speed>, 1B 4E 04 <density>, 1F 11 <media>, then per block of up to
//   240 lines: 1D 76 30 00 <bytes/line LE16> <lines LE16> <rows; 0x0A sent as 0x14>,
//   then 1F F0 05 00, 1F F0 03 00. Notifications: ... 0F 0C print done, 06 88/89
//   paper out/in, 05 99/98 cover open/closed; 1A 04 <pct> battery (after 1F 11 08).
//
// Threading: GAP/GATT state changes happen on the NimBLE host task (lp_tick and the
// callbacks); the print worker only writes to the connection it is given, and NimBLE
// serializes those calls itself.
#include "sdkconfig.h"
#include "lp.h"
#include "fiq_report.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "nvs.h"

static const char *TAG = "lp";

#if CONFIG_BT_NIMBLE_ENABLED
#include "host/ble_hs.h"

#define LP_DOTS          384              // 48 mm at 203 dpi, as Scan
#define LP_DPI           203
#define LP_BPR           (LP_DOTS / 8)
#define LP_MAX_BITMAP    (LP_BPR * 2400)  // 300 mm of label
#define LP_SEARCH_MS     10000
#define LP_RETRY_US      (20LL * 1000000) // reconnect a paired printer this often
#define LP_CONNECT_MS    5000
#define LP_CHUNK         100              // bytes per write; Scan sends 20 with 20 ms gaps
#define LP_CHUNK_GAP_MS  20
#define UUID_SVC         0xFF00
#define UUID_WRITE       0xFF02
#define UUID_NOTIFY      0xFF03

typedef enum { S_IDLE, S_SEARCH, S_CONNECTING, S_DISCOVER, S_READY } lp_st_t;

static struct {
    bool       synced;
    uint8_t    own;
    bool       paired;
    ble_addr_t addr;
    char       name[32];
    lp_st_t    st;
    uint16_t   conn;
    uint16_t   svc_start, svc_end, wr, nt, nt_end;
    uint16_t   mtu;
    int64_t    last_try;
    // search
    bool       found;
    ble_addr_t cand;
    char       cand_name[32];
    int8_t     cand_rssi;
    // printer state
    int        battery;
    bool       paper, cover, done;
    volatile bool printing;
    char       detail[96];
} p = { .conn = BLE_HS_CONN_HANDLE_NONE, .battery = -1, .paper = true, .cover = true };

static volatile bool s_want_search, s_want_forget, s_want_connect;
static int64_t s_search_since;   // when a wanted search first had to wait for the radio
static QueueHandle_t s_jobs;

static const struct ble_gap_conn_params k_conn = {
    .scan_itvl = 0x0010, .scan_window = 0x0010,
    .itvl_min = 12, .itvl_max = 24,           // 15-30 ms
    .latency = 0, .supervision_timeout = 200, // 2 s
    .min_ce_len = 0, .max_ce_len = 0,
};

static void detail(const char *d) { snprintf(p.detail, sizeof(p.detail), "%s", d); }

static void fmt_addr(const ble_addr_t *a, char *o, size_t n)
{
    snprintf(o, n, "%02x:%02x:%02x:%02x:%02x:%02x", a->val[5], a->val[4], a->val[3], a->val[2], a->val[1], a->val[0]);
}

// ── NVS "fp_lp" ──────────────────────────────────────────────────────────────
static void nvs_load(void)
{
    nvs_handle_t h;
    if (nvs_open("fp_lp", NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof(p.addr);
    if (nvs_get_blob(h, "addr", &p.addr, &n) == ESP_OK && n == sizeof(p.addr)) {
        p.paired = true;
        n = sizeof(p.name);
        if (nvs_get_str(h, "name", p.name, &n) != ESP_OK) p.name[0] = 0;
    }
    nvs_close(h);
}

static void nvs_save(bool set)
{
    nvs_handle_t h;
    if (nvs_open("fp_lp", NVS_READWRITE, &h) != ESP_OK) return;
    if (set) { nvs_set_blob(h, "addr", &p.addr, sizeof(p.addr)); nvs_set_str(h, "name", p.name); }
    else { nvs_erase_key(h, "addr"); nvs_erase_key(h, "name"); }
    nvs_commit(h);
    nvs_close(h);
}

// ── writes (any task) ───────────────────────────────────────────────────────
static bool wr(const uint8_t *d, size_t n)
{
    uint16_t c = p.conn, h = p.wr;
    if (c == BLE_HS_CONN_HANDLE_NONE || !h || p.st != S_READY) return false;
    for (int tries = 0; tries < 200; tries++) {
        int rc = ble_gattc_write_no_rsp_flat(c, h, d, n);
        if (rc == 0) return true;
        if (rc != BLE_HS_ENOMEM && rc != BLE_HS_EBUSY) { ESP_LOGW(TAG, "write: rc=%d", rc); return false; }
        vTaskDelay(pdMS_TO_TICKS(10));          // out of buffers: let the link drain
    }
    return false;
}

static bool wr_chunked(const uint8_t *d, size_t n)
{
    size_t chunk = LP_CHUNK;
    if (p.mtu > 3 && p.mtu - 3 < chunk) chunk = p.mtu - 3;
    for (size_t off = 0; off < n; off += chunk) {
        size_t k = n - off < chunk ? n - off : chunk;
        if (!wr(d + off, k)) return false;
        vTaskDelay(pdMS_TO_TICKS(LP_CHUNK_GAP_MS));
    }
    return true;
}

// ── GATT ─────────────────────────────────────────────────────────────────────
static void on_notify(const uint8_t *d, size_t n)
{
    if (n >= 3 && d[0] == 0x1A && d[1] == 0x04) { p.battery = d[2]; return; }
    if (n < 2) return;
    uint8_t a = d[n - 2], b = d[n - 1];
    if (a == 0x0F && b == 0x0C) p.done = true;
    else if (a == 0x06 && b == 0x88) p.paper = false;
    else if (a == 0x06 && b == 0x89) p.paper = true;
    else if (a == 0x05 && b == 0x99) p.cover = false;
    else if (a == 0x05 && b == 0x98) p.cover = true;
}

static void ready(void)
{
    p.st = S_READY;
    ESP_LOGI(TAG, "%s ready (MTU %u)", p.name, p.mtu);
    detail("Connected");
    fiq_report_caps_changed();
}

static int on_cccd(uint16_t c, const struct ble_gatt_error *err, struct ble_gatt_attr *a, void *arg)
{
    (void)a; (void)arg;
    if (c != p.conn) return 0;
    if (err->status) ESP_LOGW(TAG, "notifications not enabled (status %d)", err->status);
    ready();
    return 0;
}

static int on_dsc(uint16_t c, const struct ble_gatt_error *err, uint16_t chr, const struct ble_gatt_dsc *d, void *arg)
{
    (void)chr; (void)arg;
    if (c != p.conn) return 0;
    static uint16_t cccd;
    if (err->status == 0 && d) {
        if (ble_uuid_u16(&d->uuid.u) == BLE_GATT_DSC_CLT_CFG_UUID16) cccd = d->handle;
        return 0;
    }
    uint16_t h = cccd;
    cccd = 0;
    static const uint8_t on[2] = {1, 0};
    if (!h || ble_gattc_write_flat(c, h, on, sizeof(on), on_cccd, NULL)) ready();
    return 0;
}

static int on_chr(uint16_t c, const struct ble_gatt_error *err, const struct ble_gatt_chr *ch, void *arg)
{
    (void)arg;
    if (c != p.conn) return 0;
    if (err->status == 0 && ch) {
        uint16_t u = ble_uuid_u16(&ch->uuid.u);
        if (p.nt && !p.nt_end) p.nt_end = ch->def_handle - 1;   // the chr after the notify one
        if (u == UUID_WRITE) p.wr = ch->val_handle;
        if (u == UUID_NOTIFY) p.nt = ch->val_handle;
        return 0;
    }
    if (!p.wr) {
        ESP_LOGW(TAG, "%s has no 0xFF02 characteristic: not a printer we know", p.name);
        detail("This printer does not speak the Phomemo protocol");
        ble_gap_terminate(c, BLE_ERR_REM_USER_CONN_TERM);
        return 0;
    }
    if (!p.nt) { ready(); return 0; }
    if (!p.nt_end) p.nt_end = p.svc_end;
    if (ble_gattc_disc_all_dscs(c, p.nt, p.nt_end, on_dsc, NULL)) ready();
    return 0;
}

static int on_svc(uint16_t c, const struct ble_gatt_error *err, const struct ble_gatt_svc *s, void *arg)
{
    (void)arg;
    if (c != p.conn) return 0;
    if (err->status == 0 && s) { p.svc_start = s->start_handle; p.svc_end = s->end_handle; return 0; }
    if (!p.svc_start) {
        ESP_LOGW(TAG, "%s has no 0xFF00 service", p.name);
        detail("This printer does not speak the Phomemo protocol");
        ble_gap_terminate(c, BLE_ERR_REM_USER_CONN_TERM);
        return 0;
    }
    ble_gattc_disc_all_chrs(c, p.svc_start, p.svc_end, on_chr, NULL);
    return 0;
}

static int on_mtu(uint16_t c, const struct ble_gatt_error *err, uint16_t mtu, void *arg)
{
    (void)arg;
    if (c != p.conn) return 0;
    if (err->status == 0) p.mtu = mtu;
    static const ble_uuid16_t svc = BLE_UUID16_INIT(UUID_SVC);
    if (ble_gattc_disc_svc_by_uuid(c, &svc.u, on_svc, NULL)) ble_gap_terminate(c, BLE_ERR_REM_USER_CONN_TERM);
    return 0;
}

// ── GAP ──────────────────────────────────────────────────────────────────────
static int gap_cb(struct ble_gap_event *e, void *arg);

static bool is_printer_adv(const struct ble_gap_disc_desc *d, char *name, size_t n)
{
    struct ble_hs_adv_fields f;
    if (ble_hs_adv_parse_fields(&f, d->data, d->length_data) != 0) return false;
    bool svc = false;
    for (int i = 0; i < f.num_uuids16; i++) if (ble_uuid_u16(&f.uuids16[i].u) == UUID_SVC) svc = true;
    name[0] = 0;
    if (f.name && f.name_len) {
        size_t k = f.name_len < n - 1 ? f.name_len : n - 1;
        memcpy(name, f.name, k);
        name[k] = 0;
    }
    static const char *const pre[] = {"Mr.in", "M110", "M120", "M220", "M221", "Phomemo", "Q244", "Q199"};
    for (size_t i = 0; i < sizeof(pre) / sizeof(pre[0]); i++)
        if (!strncmp(name, pre[i], strlen(pre[i]))) return true;
    return svc;
}

static void connect_to(void)
{
    p.last_try = esp_timer_get_time();
    int rc = ble_gap_connect(p.own, &p.addr, LP_CONNECT_MS, &k_conn, gap_cb, NULL);
    if (rc == 0) { p.st = S_CONNECTING; detail("Connecting"); }
    else if (rc == BLE_HS_EBUSY) p.last_try = 0;         // the radio frees up shortly: next tick
    else ESP_LOGW(TAG, "connect: rc=%d", rc);
}

static void reset_conn(void)
{
    p.conn = BLE_HS_CONN_HANDLE_NONE;
    p.svc_start = p.svc_end = p.wr = p.nt = p.nt_end = 0;
    p.mtu = 23;
    if (p.st != S_SEARCH) p.st = S_IDLE;
}

static int gap_cb(struct ble_gap_event *e, void *arg)
{
    (void)arg;
    switch (e->type) {
    case BLE_GAP_EVENT_DISC: {
        char name[32];
        if (!is_printer_adv(&e->disc, name, sizeof(name))) return 0;
        if (p.found && e->disc.rssi <= p.cand_rssi) return 0;
        p.found = true;
        p.cand = e->disc.addr;
        p.cand_rssi = e->disc.rssi;
        snprintf(p.cand_name, sizeof(p.cand_name), "%s", name[0] ? name : "Label printer");
        return 0;
    }
    case BLE_GAP_EVENT_DISC_COMPLETE:
        if (p.st != S_SEARCH) return 0;
        p.st = S_IDLE;
        if (!p.found) { detail("No label printer found: turn it on and try again"); return 0; }
        char a[18];
        fmt_addr(&p.cand, a, sizeof(a));
        ESP_LOGI(TAG, "paired with \"%s\" %s (%d dBm)", p.cand_name, a, p.cand_rssi);
        p.addr = p.cand;
        snprintf(p.name, sizeof(p.name), "%s", p.cand_name);
        p.paired = true;
        nvs_save(true);
        p.last_try = 0;                         // connect at the next tick
        fiq_report_caps_changed();
        return 0;
#if defined(BLE_GAP_EVENT_LINK_ESTAB) && MYNEWT_VAL(BLE_ENABLE_CONN_REATTEMPT)
    case BLE_GAP_EVENT_LINK_ESTAB:
#else
    case BLE_GAP_EVENT_CONNECT:
#endif
        if (e->connect.status != 0) { reset_conn(); detail("Not answering: is it on?"); return 0; }
        p.conn = e->connect.conn_handle;
        p.st = S_DISCOVER;
        detail("Connected, reading its services");
        if (ble_gattc_exchange_mtu(p.conn, on_mtu, NULL)) on_mtu(p.conn, &(struct ble_gatt_error){ .status = 1 }, 23, NULL);
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "disconnected (reason 0x%x)", e->disconnect.reason);
        reset_conn();
        detail("Not connected");
        fiq_report_caps_changed();
        return 0;
    case BLE_GAP_EVENT_NOTIFY_RX:
        if (e->notify_rx.conn_handle == p.conn && e->notify_rx.attr_handle == p.nt) {
            uint8_t d[32];
            uint16_t n = OS_MBUF_PKTLEN(e->notify_rx.om);
            if (n > sizeof(d)) n = sizeof(d);
            os_mbuf_copydata(e->notify_rx.om, 0, n, d);
            on_notify(d, n);
        }
        return 0;
    default:
        return 0;
    }
}

// ── the host task's side ─────────────────────────────────────────────────────
bool lp_wants_bt(void) { return p.paired || s_want_search; }

bool lp_needs_radio(void)
{
    if (!p.synced) return false;
    if (p.st == S_SEARCH || p.st == S_CONNECTING) return true;
    if (s_want_search) return true;
    if (p.paired && p.st == S_IDLE && (s_want_connect || esp_timer_get_time() - p.last_try > LP_RETRY_US)) return true;
    return false;
}

void lp_on_sync(uint8_t own) { p.own = own; p.synced = true; detail(p.paired ? "Not connected" : "None paired"); }

void lp_on_reset(void)
{
    p.synced = false;
    reset_conn();
    p.st = S_IDLE;
}

void lp_tick(bool radio_free)
{
    if (!p.synced) return;
    if (s_want_forget) {
        s_want_forget = false;
        if (p.st == S_SEARCH) ble_gap_disc_cancel();
        if (p.st == S_CONNECTING) ble_gap_conn_cancel();
        if (p.conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(p.conn, BLE_ERR_REM_USER_CONN_TERM);
        reset_conn();
        p.st = S_IDLE;
        p.paired = false; p.name[0] = 0; p.battery = -1;
        nvs_save(false);
        detail("None paired");
        fiq_report_caps_changed();
        ESP_LOGI(TAG, "forgot the label printer");
    }
    // A cancelled gamepad scan or connect ends a moment after the cancel: until it
    // has, GAP refuses another procedure (BLE_HS_EBUSY), so wait for it.
    if (!radio_free || ble_gap_disc_active() || ble_gap_conn_active()) {
        if (s_want_search && !s_search_since) s_search_since = esp_timer_get_time();
        if (s_search_since && esp_timer_get_time() - s_search_since > 15LL * 1000000) {
            s_want_search = false; s_search_since = 0;
            detail("Bluetooth stayed busy: try again");
        }
        return;
    }
    if (s_want_search && p.st == S_IDLE) {
        if (p.conn != BLE_HS_CONN_HANDLE_NONE) return;
        p.found = false;
        struct ble_gap_disc_params dp = { .itvl = 0x50, .window = 0x30, .passive = 0, .filter_duplicates = 1 };
        int rc = ble_gap_disc(p.own, LP_SEARCH_MS, &dp, gap_cb, NULL);
        if (rc == 0) { s_want_search = false; s_search_since = 0; p.st = S_SEARCH; detail("Looking for a label printer"); }
        else if (rc != BLE_HS_EBUSY) { s_want_search = false; s_search_since = 0; ESP_LOGW(TAG, "search: rc=%d", rc); detail("Bluetooth refused the search: try again"); }
        return;
    }
    if (p.paired && p.st == S_IDLE && p.conn == BLE_HS_CONN_HANDLE_NONE &&
        (s_want_connect || esp_timer_get_time() - p.last_try > LP_RETRY_US)) {
        s_want_connect = false;
        connect_to();
    }
}

// ── printing (its own task) ─────────────────────────────────────────────────
static void lp_wake_bt(void);

static bool wait_ready(int ms)
{
    for (int i = 0; i < ms / 100 && p.st != S_READY; i++) {
        if (i == 0) { s_want_connect = true; lp_wake_bt(); }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return p.st == S_READY;
}

static const char *print_raster(const uint8_t *bmp, int bpr, int lines)
{
    if (!wait_ready(12000)) return p.paired ? "The label printer is not connected" : "No label printer is paired";
    if (!p.paper) return "The label printer is out of labels";
    if (!p.cover) return "The label printer's cover is open";
    p.printing = true;
    p.done = false;
    const char *why = NULL;
    static const uint8_t speed[] = {0x1B, 0x4E, 0x0D, 0x03}, density[] = {0x1B, 0x4E, 0x04, 0x0A}, media[] = {0x1F, 0x11, 0x0A};
    if (!wr(speed, 4) || !wr(density, 4) || !wr(media, 3)) why = "The label printer stopped answering";
    vTaskDelay(pdMS_TO_TICKS(50));
    uint8_t *blk = why ? NULL : malloc(bpr * 240);
    if (!why && !blk) why = "The panel is out of memory";
    for (int y = 0; !why && y < lines; y += 240) {
        int k = lines - y < 240 ? lines - y : 240;
        uint8_t hdr[8] = {0x1D, 0x76, 0x30, 0x00, bpr & 0xFF, bpr >> 8, k & 0xFF, k >> 8};
        memcpy(blk, bmp + (size_t)y * bpr, (size_t)k * bpr);
        for (int i = 0; i < k * bpr; i++) if (blk[i] == 0x0A) blk[i] = 0x14;   // as Scan: not a line feed
        if (!wr(hdr, 8) || !wr_chunked(blk, (size_t)k * bpr)) why = "The label printer stopped answering";
    }
    free(blk);
    static const uint8_t end1[] = {0x1F, 0xF0, 0x05, 0x00}, end2[] = {0x1F, 0xF0, 0x03, 0x00};
    if (!why) { wr(end1, 4); wr(end2, 4); }
    for (int i = 0; !why && i < 100 && !p.done; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (!why && !p.done) ESP_LOGI(TAG, "no print-done notification; assuming it printed (as Scan)");
    p.printing = false;
    return why;
}

static void print_status(const char *job, const char *status, const char *err)
{
    char b[256];
    if (err) snprintf(b, sizeof(b), "{\"jobId\":\"%s\",\"status\":\"%s\",\"errorMessage\":\"%s\"}", job, status, err);
    else snprintf(b, sizeof(b), "{\"jobId\":\"%s\",\"status\":\"%s\"}", job, status);
    fiq_report_publish("print/status", b, 1, false);
}

typedef struct { char job[40]; } lp_job_t;   // job[0] == 0: the test pattern

static void do_job(const lp_job_t *j)
{
    if (!j->job[0]) {
        int lines = 240;
        uint8_t *bmp = calloc(1, LP_BPR * lines);
        if (!bmp) return;
        for (int y = 0; y < lines; y++)
            for (int x = 0; x < LP_DOTS; x++) {
                bool on = x < 6 || x >= LP_DOTS - 6 || y < 6 || y >= lines - 6 ||   // a frame
                          ((x / 24 + y / 24) % 2 == 0 && x > 48 && x < LP_DOTS - 48 && y > 48 && y < lines - 48);
                if (on) bmp[y * LP_BPR + x / 8] |= 0x80 >> (x % 8);
            }
        const char *why = print_raster(bmp, LP_BPR, lines);
        free(bmp);
        ESP_LOGI(TAG, "test label: %s", why ? why : "printed");
        detail(why ? why : "Test label printed");
        return;
    }
    ESP_LOGI(TAG, "printing job %s", j->job);
    print_status(j->job, "printing", NULL);
    char path[160];
    snprintf(path, sizeof(path), "/api/v1/label/render?jobId=%s&width=%d&dpi=%d&format=raw", j->job, LP_DOTS, LP_DPI);
    uint8_t *bmp = heap_caps_malloc(LP_MAX_BITMAP, MALLOC_CAP_SPIRAM);
    size_t len = 0;
    const char *why = NULL;
    int st = bmp ? fiq_report_http_get(path, bmp, LP_MAX_BITMAP, &len) : 0;
    if (!bmp) why = "The panel is out of memory";
    else if (st != 200) why = st ? "The label could not be rendered" : "nuvoxel.com did not answer";
    else if (len >= LP_MAX_BITMAP) why = "The label is too long for the panel";
    else if (len < LP_BPR) why = "The label rendered empty";
    else why = print_raster(bmp, LP_BPR, (int)(len / LP_BPR));
    free(bmp);
    if (why) ESP_LOGW(TAG, "job %s failed: %s (HTTP %d, %u bytes)", j->job, why, st, (unsigned)len);
    print_status(j->job, why ? "failed" : "done", why);
}

static void print_task(void *arg)
{
    (void)arg;
    lp_job_t j;
    for (;;) if (xQueueReceive(s_jobs, &j, portMAX_DELAY) == pdTRUE) do_job(&j);
}

// ── the rest of the panel ────────────────────────────────────────────────────
void gp_ble_wake(void);   // gp_ble.c: start Bluetooth if it has not, and tick now
static void lp_wake_bt(void) { gp_ble_wake(); }

void lp_start(void)
{
    nvs_load();
    detail(p.paired ? "Starting Bluetooth" : "None paired");
    s_jobs = xQueueCreate(6, sizeof(lp_job_t));
    // Stack in PSRAM: printing never writes flash (pairing saves on the NimBLE task).
    xTaskCreateWithCaps(print_task, "lp_print", 4096, NULL, 4, NULL, MALLOC_CAP_SPIRAM);
    if (p.paired) lp_wake_bt();
}

void lp_info(lp_info_t *o)
{
    memset(o, 0, sizeof(*o));
    o->supported = p.synced;
    o->paired = p.paired;
    o->connected = p.st == S_READY;
    o->searching = p.st == S_SEARCH || s_want_search;
    o->printing = p.printing;
    snprintf(o->name, sizeof(o->name), "%s", p.name);
    if (p.paired) fmt_addr(&p.addr, o->addr, sizeof(o->addr));
    o->battery = p.battery;
    o->paper = p.paper;
    o->cover = p.cover;
    snprintf(o->detail, sizeof(o->detail), "%s", p.detail);
}

bool lp_pair(char *m, size_t n)
{
    if (p.st == S_SEARCH || s_want_search) { snprintf(m, n, "Already looking for a label printer."); return false; }
    if (p.printing) { snprintf(m, n, "Printing: try again when the label is out."); return false; }
    if (p.paired) s_want_forget = true;          // one printer: a new search replaces it
    s_want_search = true;
    lp_wake_bt();
    snprintf(m, n, "Looking for 10 s: turn the printer on, close to the panel.");
    return true;
}

bool lp_forget(char *m, size_t n)
{
    if (!p.paired) { snprintf(m, n, "No label printer is paired."); return false; }
    s_want_forget = true;
    if (!p.synced) { p.paired = false; p.name[0] = 0; nvs_save(false); s_want_forget = false; }
    lp_wake_bt();
    snprintf(m, n, "Label printer forgotten.");
    return true;
}

void lp_print_job(const char *job_id)
{
    lp_job_t j = {0};
    if (!s_jobs || !job_id || !job_id[0] || strlen(job_id) >= sizeof(j.job)) return;
    snprintf(j.job, sizeof(j.job), "%s", job_id);
    if (xQueueSend(s_jobs, &j, 0) != pdTRUE) print_status(job_id, "failed", "The panel's print queue is full");
}

bool lp_test(char *m, size_t n)
{
    if (!p.paired) { snprintf(m, n, "Pair a label printer first."); return false; }
    lp_job_t j = {0};
    if (!s_jobs || xQueueSend(s_jobs, &j, 0) != pdTRUE) { snprintf(m, n, "The print queue is full."); return false; }
    snprintf(m, n, "Printing a test label.");
    return true;
}

#else  // built without Bluetooth

void lp_start(void) {}
void lp_info(lp_info_t *o) { memset(o, 0, sizeof(*o)); o->battery = -1; snprintf(o->detail, sizeof(o->detail), "This firmware was built without Bluetooth"); }
bool lp_pair(char *m, size_t n) { snprintf(m, n, "This firmware was built without Bluetooth."); return false; }
bool lp_forget(char *m, size_t n) { snprintf(m, n, "No label printer is paired."); return false; }
void lp_print_job(const char *job_id)
{
    char b[160];
    snprintf(b, sizeof(b), "{\"jobId\":\"%s\",\"status\":\"failed\",\"errorMessage\":\"No label printer\"}", job_id);
    fiq_report_publish("print/status", b, 1, false);
}
bool lp_test(char *m, size_t n) { snprintf(m, n, "This firmware was built without Bluetooth."); return false; }
bool lp_wants_bt(void) { return false; }
bool lp_needs_radio(void) { return false; }
void lp_on_sync(uint8_t own) { (void)own; }
void lp_on_reset(void) {}
void lp_tick(bool radio_free) { (void)radio_free; }

#endif
