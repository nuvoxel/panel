// FillaPanel — the gamepad's Bluetooth LE transport: a NimBLE central on the P4 whose
// controller is the ws43's ESP32-C6, reached through esp_hosted's VHCI over the same
// SDIO link as the panel's Wi-Fi. See gamepad.h, and docs/FILLA-PANEL.md §15.
//
// Bring-up follows the Media Keypad's BLE spike (nuvoxel/MMKeypad firmware-idf/main/
// ble_spike.c, itself after esp_hosted's examples/host_nimble_bleprph_host_only_vhci),
// with one difference that matters on a factory ws43: esp_hosted slaves before 2.5.2
// start their Bluetooth controller at boot and have no FeatureControl RPC, so for
// those esp_hosted_bt_controller_init()/enable() are skipped (they would time out),
// and NimBLE talks HCI to the already-running controller.
//
// The pad: one HID-over-GATT game controller, bonded (Just Works, LE Secure
// Connections when the pad offers it), keys kept by NimBLE in NVS; its name and
// address in NVS "fp_gp". Reconnection is a direct connect to the bonded address.
// Link parameters: 7.5-15 ms interval, no slave latency, 500 ms supervision timeout
// (a pad that silently goes away is noticed within half a second); a pad's request
// for a longer timeout is answered with 500 ms.
//
// Threading: every NimBLE call is made on the NimBLE host task (GAP/GATT callbacks,
// and a 200 ms tick posted to its event queue), so the state here has one writer.
#include "sdkconfig.h"
#include "psram_task.h"
#include "gamepad.h"

#if CONFIG_BT_NIMBLE_ENABLED

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#if CONFIG_ESP_HOSTED_ENABLE_BT_NIMBLE
#include "esp_hosted.h"
#endif
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "store/config/ble_store_config.h"
#include "gp_hid.h"
#include "panel_wifi.h"
#include "c6_update.h"
#include "lp.h"

static const char *TAG = "gp_ble";

void ble_store_config_init(void);       // NimBLE's NVS key store; not in a public header
// esp_hosted's own "is the SDIO link to the C6 up" (transport_drv.h, not exported):
// esp_hosted_connect_to_slave() returns ESP_OK even when the link never came up,
// and NimBLE's VHCI init aborts the panel (ESP_ERROR_CHECK) if it is down.
uint8_t is_transport_tx_ready(void);

#define UUID_HID        0x1812
#define UUID_BAS        0x180F
#define UUID_REPORT_MAP 0x2A4B
#define UUID_REPORT     0x2A4D
#define UUID_BATTERY    0x2A19
#define UUID_REPORT_REF 0x2908
#define UUID_CCCD       0x2902
#define APPEARANCE_GAMEPAD  0x03C4
#define APPEARANCE_JOYSTICK 0x03C3

#define MAX_REPORTS     8
#define MAP_MAX         1024
#define SUPERVISION_10MS 50          // 500 ms
#define BATTERY_EVERY_US (30LL * 1000000)

static const struct ble_gap_conn_params k_conn = {
    .scan_itvl = 0x0010, .scan_window = 0x0010,
    .itvl_min = 6, .itvl_max = 12,           // 7.5-15 ms
    .latency = 0, .supervision_timeout = SUPERVISION_10MS,
    .min_ce_len = 0, .max_ce_len = 0,
};

typedef struct {
    uint16_t def, val, end;                  // characteristic handles; end of its descriptors
    uint8_t  props;
    uint16_t ref, cccd;                      // descriptor handles (0 = none)
    uint8_t  id, type;                       // Report Reference: ID, 1 input / 2 output / 3 feature
} report_t;

typedef enum {
    ST_IDLE = 0, ST_SVCS, ST_CHRS_HID, ST_CHRS_BAS, ST_MAP, ST_DSCS, ST_REFS, ST_SUBS, ST_READY,
} setup_t;

static struct {
    bool        started, synced;
    uint8_t     own_addr_type;
    // the bonded pad (NVS)
    bool        bonded;
    ble_addr_t  addr;
    char        name[65];
    // now
    bool        scanning, connecting;
    uint16_t    conn;                        // BLE_HS_CONN_HANDLE_NONE when not connected
    bool        pairing_conn;                // this connection is a new pad being paired
    ble_addr_t  cand_addr;
    char        cand_name[65];
    setup_t     st;
    uint16_t    hid_start, hid_end, bas_start, bas_end;
    uint16_t    map_handle, bat_handle;
    report_t    rep[MAX_REPORTS];
    int         nrep, cur;
    uint8_t     map[MAP_MAX];
    size_t      map_len;
    gph_map_t   hid;
    gph_state_t hs;
    int64_t     bat_us;
} b = { .conn = BLE_HS_CONN_HANDLE_NONE };

static TaskHandle_t        s_task;
static volatile bool       s_want_pairing, s_want_forget;
static struct ble_npl_event s_tick_ev;

static int gap_cb(struct ble_gap_event *e, void *arg);

static void fmt_addr(const ble_addr_t *a, char *o, size_t n)
{
    snprintf(o, n, "%02x:%02x:%02x:%02x:%02x:%02x", a->val[5], a->val[4], a->val[3], a->val[2], a->val[1], a->val[0]);
}

// ── NVS: the pad's identity (the keys are NimBLE's, in its own namespace) ──────
static void nvs_load(void)
{
    nvs_handle_t h;
    if (nvs_open("fp_gp", NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof(b.addr);
    if (nvs_get_blob(h, "addr", &b.addr, &n) == ESP_OK && n == sizeof(b.addr)) {
        b.bonded = true;
        n = sizeof(b.name);
        if (nvs_get_str(h, "name", b.name, &n) != ESP_OK) b.name[0] = 0;
    }
    nvs_close(h);
}

static void nvs_save(bool set)
{
    nvs_handle_t h;
    if (nvs_open("fp_gp", NVS_READWRITE, &h) != ESP_OK) return;
    if (set) { nvs_set_blob(h, "addr", &b.addr, sizeof(b.addr)); nvs_set_str(h, "name", b.name); }
    else { nvs_erase_key(h, "addr"); nvs_erase_key(h, "name"); }
    nvs_commit(h);
    nvs_close(h);
}

static void publish_identity(void)
{
    char a[18];
    fmt_addr(&b.addr, a, sizeof(a));
    gamepad_tp_paired(b.bonded ? b.name : NULL, b.bonded ? a : NULL);
}

// ── HID setup, one GATT step after another ──────────────────────────────────
static void setup_fail(const char *what, int rc)
{
    ESP_LOGW(TAG, "pad setup failed at %s (rc=%d); disconnecting", what, rc);
    if (b.conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(b.conn, BLE_ERR_REM_USER_CONN_TERM);
}

static void setup_next(void);

static int on_svc(uint16_t c, const struct ble_gatt_error *err, const struct ble_gatt_svc *svc, void *arg)
{
    (void)c; (void)arg;
    if (err->status == 0 && svc) {
        uint16_t u = ble_uuid_u16(&svc->uuid.u);
        if (u == UUID_HID && !b.hid_start) { b.hid_start = svc->start_handle; b.hid_end = svc->end_handle; }
        if (u == UUID_BAS) { b.bas_start = svc->start_handle; b.bas_end = svc->end_handle; }
        return 0;
    }
    if (err->status != BLE_HS_EDONE) { setup_fail("services", err->status); return 0; }
    if (!b.hid_start) { setup_fail("no HID service", 0); return 0; }
    b.st = ST_CHRS_HID;
    setup_next();
    return 0;
}

static int on_chr(uint16_t c, const struct ble_gatt_error *err, const struct ble_gatt_chr *chr, void *arg)
{
    (void)c; (void)arg;
    if (err->status == 0 && chr) {
        uint16_t u = ble_uuid_u16(&chr->uuid.u);
        // The previous characteristic's descriptors end just before this one.
        if (b.st == ST_CHRS_HID && b.nrep && !b.rep[b.nrep - 1].end) b.rep[b.nrep - 1].end = chr->def_handle - 1;
        if (b.st == ST_CHRS_HID && u == UUID_REPORT_MAP) b.map_handle = chr->val_handle;
        else if (b.st == ST_CHRS_HID && u == UUID_REPORT && b.nrep < MAX_REPORTS) {
            report_t *r = &b.rep[b.nrep++];
            memset(r, 0, sizeof(*r));
            r->def = chr->def_handle; r->val = chr->val_handle; r->props = chr->properties;
        } else if (b.st == ST_CHRS_BAS && u == UUID_BATTERY) b.bat_handle = chr->val_handle;
        return 0;
    }
    if (err->status != BLE_HS_EDONE) { setup_fail("characteristics", err->status); return 0; }
    if (b.st == ST_CHRS_HID) {
        if (b.nrep && !b.rep[b.nrep - 1].end) b.rep[b.nrep - 1].end = b.hid_end;
        b.st = b.bas_start ? ST_CHRS_BAS : ST_MAP;
    } else b.st = ST_MAP;
    setup_next();
    return 0;
}

static int on_map(uint16_t c, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    (void)c; (void)arg;
    if (err->status == 0 && attr) {
        uint16_t n = OS_MBUF_PKTLEN(attr->om);
        if (b.map_len + n > MAP_MAX) n = (uint16_t)(MAP_MAX - b.map_len);
        os_mbuf_copydata(attr->om, 0, n, b.map + b.map_len);
        b.map_len += n;
        return 0;
    }
    if (err->status != BLE_HS_EDONE) { setup_fail("report map", err->status); return 0; }
    if (!gph_parse(b.map, b.map_len, &b.hid)) { setup_fail("report map has no inputs", 0); return 0; }
    ESP_LOGI(TAG, "report map: %u bytes, %d input fields, %d report characteristics", (unsigned)b.map_len, b.hid.n, b.nrep);
    gph_state_init(&b.hs);
    b.st = ST_DSCS; b.cur = 0;
    setup_next();
    return 0;
}

static int on_dsc(uint16_t c, const struct ble_gatt_error *err, uint16_t chr_val, const struct ble_gatt_dsc *dsc, void *arg)
{
    (void)c; (void)chr_val; (void)arg;
    report_t *r = &b.rep[b.cur];
    if (err->status == 0 && dsc) {
        uint16_t u = ble_uuid_u16(&dsc->uuid.u);
        if (u == UUID_REPORT_REF) r->ref = dsc->handle;
        if (u == UUID_CCCD) r->cccd = dsc->handle;
        return 0;
    }
    if (err->status != BLE_HS_EDONE) { setup_fail("descriptors", err->status); return 0; }
    b.cur++;
    setup_next();
    return 0;
}

static int on_ref(uint16_t c, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    (void)c; (void)arg;
    report_t *r = &b.rep[b.cur];
    if (err->status == 0 && attr && OS_MBUF_PKTLEN(attr->om) >= 2) {
        uint8_t v[2];
        os_mbuf_copydata(attr->om, 0, 2, v);
        r->id = v[0]; r->type = v[1];
    } else if (err->status != 0) { setup_fail("report reference", err->status); return 0; }
    b.cur++;
    setup_next();
    return 0;
}

static int on_sub(uint16_t c, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    (void)c; (void)attr; (void)arg;
    if (err->status != 0) { setup_fail("subscribe", err->status); return 0; }
    b.cur++;
    setup_next();
    return 0;
}

static int on_battery(uint16_t c, const struct ble_gatt_error *err, struct ble_gatt_attr *attr, void *arg)
{
    (void)c; (void)arg;
    if (err->status == 0 && attr && OS_MBUF_PKTLEN(attr->om) >= 1) {
        uint8_t v;
        os_mbuf_copydata(attr->om, 0, 1, &v);
        gamepad_tp_battery(v);
    }
    return 0;
}

static void ready(void)
{
    b.st = ST_READY;
    if (b.pairing_conn) {
        // A new pad replaces the old one: forget the old bond, keep this one.
        struct ble_gap_conn_desc d;
        if (ble_gap_conn_find(b.conn, &d) == 0) {
            if (b.bonded && ble_addr_cmp(&b.addr, &d.peer_id_addr)) ble_store_util_delete_peer(&b.addr);
            b.addr = d.peer_id_addr;
        }
        snprintf(b.name, sizeof(b.name), "%s", b.cand_name[0] ? b.cand_name : "Bluetooth gamepad");
        b.bonded = true;
        nvs_save(true);
        b.pairing_conn = false;
        s_want_pairing = false;
        gamepad_tp_pairing_done();
        char a[18];
        fmt_addr(&b.addr, a, sizeof(a));
        ESP_LOGI(TAG, "paired \"%s\" (%s)", b.name, a);
    }
    publish_identity();
    if (b.bat_handle) { ble_gattc_read(b.conn, b.bat_handle, on_battery, NULL); b.bat_us = esp_timer_get_time(); }
    gamepad_tp_connected(true);
    gamepad_tp_detail("Gamepad connected");
    ESP_LOGI(TAG, "\"%s\" ready", b.name);
}

static void setup_next(void)
{
    int rc = 0;
    switch (b.st) {
    case ST_SVCS:
        rc = ble_gattc_disc_all_svcs(b.conn, on_svc, NULL);
        break;
    case ST_CHRS_HID:
        rc = ble_gattc_disc_all_chrs(b.conn, b.hid_start, b.hid_end, on_chr, NULL);
        break;
    case ST_CHRS_BAS:
        rc = ble_gattc_disc_all_chrs(b.conn, b.bas_start, b.bas_end, on_chr, NULL);
        break;
    case ST_MAP:
        if (!b.map_handle) { setup_fail("no report map", 0); return; }
        b.map_len = 0;
        rc = ble_gattc_read_long(b.conn, b.map_handle, 0, on_map, NULL);
        break;
    case ST_DSCS:                       // descriptors of every notifying report
        while (b.cur < b.nrep && !(b.rep[b.cur].props & BLE_GATT_CHR_PROP_NOTIFY)) b.cur++;
        if (b.cur >= b.nrep) { b.st = ST_REFS; b.cur = 0; setup_next(); return; }
        if (b.rep[b.cur].end <= b.rep[b.cur].val) { b.cur++; setup_next(); return; }
        rc = ble_gattc_disc_all_dscs(b.conn, b.rep[b.cur].val + 1, b.rep[b.cur].end, on_dsc, NULL);
        break;
    case ST_REFS:                       // which report each one is
        while (b.cur < b.nrep && !b.rep[b.cur].ref) {
            if (b.rep[b.cur].props & BLE_GATT_CHR_PROP_NOTIFY) b.rep[b.cur].type = 1;   // no reference: an input, ID 0
            b.cur++;
        }
        if (b.cur >= b.nrep) { b.st = ST_SUBS; b.cur = 0; setup_next(); return; }
        rc = ble_gattc_read(b.conn, b.rep[b.cur].ref, on_ref, NULL);
        break;
    case ST_SUBS: {                     // notifications on every input report
        while (b.cur < b.nrep && !(b.rep[b.cur].type == 1 && b.rep[b.cur].cccd)) b.cur++;
        if (b.cur >= b.nrep) { ready(); return; }
        static const uint8_t on[2] = {1, 0};
        rc = ble_gattc_write_flat(b.conn, b.rep[b.cur].cccd, on, sizeof(on), on_sub, NULL);
        break;
    }
    default:
        return;
    }
    if (rc) setup_fail("gatt", rc);
}

static void on_notify(uint16_t handle, struct os_mbuf *om)
{
    if (b.st != ST_READY) return;
    uint8_t d[64];
    uint16_t n = OS_MBUF_PKTLEN(om);
    if (n > sizeof(d)) n = sizeof(d);
    os_mbuf_copydata(om, 0, n, d);
    if (handle == b.bat_handle && n >= 1) { gamepad_tp_battery(d[0]); return; }
    for (int i = 0; i < b.nrep; i++) {
        if (b.rep[i].val != handle || b.rep[i].type != 1) continue;
        if (gph_apply(&b.hid, &b.hs, b.rep[i].id, d, n)) {
            float axes[4];
            uint32_t buttons;
            gph_standard(&b.hid, &b.hs, axes, &buttons);
            gamepad_tp_report(axes, buttons);
        }
        return;
    }
}

// ── GAP ──────────────────────────────────────────────────────────────────────
static bool is_gamepad_adv(const struct ble_gap_disc_desc *d, char *name, size_t n)
{
    struct ble_hs_adv_fields f;
    if (ble_hs_adv_parse_fields(&f, d->data, d->length_data) != 0) return false;
    bool hid = false;
    for (int i = 0; i < f.num_uuids16; i++) if (ble_uuid_u16(&f.uuids16[i].u) == UUID_HID) hid = true;
    bool pad = f.appearance_is_present && (f.appearance == APPEARANCE_GAMEPAD || f.appearance == APPEARANCE_JOYSTICK);
    if (f.name && f.name_len) {
        size_t k = f.name_len < n - 1 ? f.name_len : n - 1;
        memcpy(name, f.name, k);
        name[k] = 0;
    }
    return pad || (hid && f.appearance_is_present == 0);
}

static void connect_to(const ble_addr_t *a, int32_t ms)
{
    int rc = ble_gap_connect(b.own_addr_type, a, ms, &k_conn, gap_cb, NULL);
    if (rc == 0) b.connecting = true;
    else ESP_LOGW(TAG, "connect: rc=%d", rc);
}

static void reset_conn(void)
{
    b.conn = BLE_HS_CONN_HANDLE_NONE;
    b.st = ST_IDLE;
    b.hid_start = b.hid_end = b.bas_start = b.bas_end = 0;
    b.map_handle = b.bat_handle = 0;
    b.nrep = b.cur = 0;
    b.pairing_conn = false;
}

static int gap_cb(struct ble_gap_event *e, void *arg)
{
    (void)arg;
    switch (e->type) {
    case BLE_GAP_EVENT_DISC: {
        if (!s_want_pairing || b.connecting || b.conn != BLE_HS_CONN_HANDLE_NONE) return 0;
        char name[65] = "";
        if (!is_gamepad_adv(&e->disc, name, sizeof(name))) return 0;
        if (e->disc.event_type != BLE_HCI_ADV_RPT_EVTYPE_ADV_IND && e->disc.event_type != BLE_HCI_ADV_RPT_EVTYPE_DIR_IND) return 0;
        char a[18];
        fmt_addr(&e->disc.addr, a, sizeof(a));
        ESP_LOGI(TAG, "found \"%s\" %s (%d dBm): connecting to pair", name, a, e->disc.rssi);
        ble_gap_disc_cancel();
        b.scanning = false;
        b.cand_addr = e->disc.addr;
        snprintf(b.cand_name, sizeof(b.cand_name), "%s", name);
        b.pairing_conn = true;
        connect_to(&e->disc.addr, 5000);
        if (!b.connecting) b.pairing_conn = false;
        return 0;
    }
    case BLE_GAP_EVENT_DISC_COMPLETE:
        b.scanning = false;
        return 0;
#if defined(BLE_GAP_EVENT_LINK_ESTAB) && MYNEWT_VAL(BLE_ENABLE_CONN_REATTEMPT)
    case BLE_GAP_EVENT_LINK_ESTAB:
#else
    case BLE_GAP_EVENT_CONNECT:
#endif
        b.connecting = false;
        if (e->connect.status != 0) { b.pairing_conn = false; return 0; }
        b.conn = e->connect.conn_handle;
        b.st = ST_IDLE;
        ESP_LOGI(TAG, "connected (handle %u)%s", b.conn, b.pairing_conn ? ", pairing" : "");
        gamepad_tp_detail(b.pairing_conn ? "Pairing with the gamepad" : "Gamepad link up, securing it");
        ble_gattc_exchange_mtu(b.conn, NULL, NULL);
        ble_gap_security_initiate(b.conn);           // bond (new pad) or encrypt with the stored keys
        return 0;
    case BLE_GAP_EVENT_ENC_CHANGE:
        if (e->enc_change.conn_handle != b.conn) return 0;
        if (e->enc_change.status != 0) {
            ESP_LOGW(TAG, "encryption failed (status %d)%s", e->enc_change.status,
                     b.pairing_conn ? "" : ": the pad may have lost its pairing; pair it again");
            gamepad_tp_detail(b.pairing_conn ? "Pairing failed" : "The gamepad refused its stored pairing: pair it again");
            ble_gap_terminate(b.conn, BLE_ERR_REM_USER_CONN_TERM);
            return 0;
        }
        b.st = ST_SVCS;
        setup_next();
        return 0;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        struct ble_gap_conn_desc d;
        if (ble_gap_conn_find(e->repeat_pairing.conn_handle, &d) == 0) ble_store_util_delete_peer(&d.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    case BLE_GAP_EVENT_DISCONNECT: {
        bool was_ready = b.st == ST_READY;
        ESP_LOGI(TAG, "disconnected (reason 0x%x)", e->disconnect.reason);
        reset_conn();
        gamepad_tp_connected(false);                 // at once: Spinnvill releases the pad
        if (was_ready) gamepad_tp_detail("Gamepad disconnected");
        return 0;
    }
    case BLE_GAP_EVENT_NOTIFY_RX:
        if (e->notify_rx.conn_handle == b.conn) on_notify(e->notify_rx.attr_handle, e->notify_rx.om);
        return 0;
    case BLE_GAP_EVENT_CONN_UPDATE_REQ:
    case BLE_GAP_EVENT_L2CAP_UPDATE_REQ: {
        // Accept the pad's interval, but never a supervision timeout over 500 ms or any latency.
        // A link-layer request gives us self_params to fill in; an L2CAP one gives
        // only peer_params (self_params is NULL), which are changed in place.
        struct ble_gap_upd_params *s = e->type == BLE_GAP_EVENT_CONN_UPDATE_REQ && e->conn_update_req.self_params
                                           ? e->conn_update_req.self_params
                                           : (struct ble_gap_upd_params *)e->conn_update_req.peer_params;
        if (!s) return 0;
        if (s != e->conn_update_req.peer_params && e->conn_update_req.peer_params) *s = *e->conn_update_req.peer_params;
        if (s->itvl_max > 40) s->itvl_max = 40;          // 50 ms
        if (s->itvl_min > s->itvl_max) s->itvl_min = s->itvl_max;
        s->latency = 0;
        s->supervision_timeout = SUPERVISION_10MS;
        return 0;
    }
    case BLE_GAP_EVENT_MTU:
        return 0;
    default:
        return 0;
    }
}

// ── the tick (on the host task) ─────────────────────────────────────────────
static void gp_tick(void);

static void tick(struct ble_npl_event *ev)
{
    (void)ev;
    if (!b.synced) return;
    gp_tick();
    // The label printer (lp.c) shares the radio: it searches and connects only when
    // the gamepad is doing neither, and the gamepad holds back while it does.
    lp_tick(!b.scanning && !b.connecting && !s_want_pairing);
}

static void gp_tick(void)
{
    if (s_want_forget) {
        s_want_forget = false;
        if (b.conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(b.conn, BLE_ERR_REM_USER_CONN_TERM);
        if (b.connecting) { ble_gap_conn_cancel(); b.connecting = false; }
        ble_store_clear();                           // pads are the panel's only bonds (the printer has none)
        b.bonded = false; b.name[0] = 0;
        nvs_save(false);
        publish_identity();
        ESP_LOGI(TAG, "forgot the gamepad");
    }
    bool pairing = s_want_pairing && gamepad_tp_pairing();
    if (s_want_pairing && !pairing) { s_want_pairing = false; gamepad_tp_detail(b.bonded ? "" : "No gamepad paired"); }

    if (b.conn != BLE_HS_CONN_HANDLE_NONE) {
        // Pairing a new pad needs the one connection slot.
        if (pairing && !b.pairing_conn) { ble_gap_terminate(b.conn, BLE_ERR_REM_USER_CONN_TERM); return; }
        if (b.st == ST_READY) {
            int8_t rssi;
            if (ble_gap_conn_rssi(b.conn, &rssi) == 0) gamepad_tp_alive(rssi);   // the heartbeat
            int64_t now = esp_timer_get_time();
            if (b.bat_handle && now - b.bat_us > BATTERY_EVERY_US) { b.bat_us = now; ble_gattc_read(b.conn, b.bat_handle, on_battery, NULL); }
        }
        return;
    }
    if (!pairing && lp_needs_radio()) {
        if (b.scanning) { ble_gap_disc_cancel(); b.scanning = false; }
        if (b.connecting && !b.pairing_conn) { ble_gap_conn_cancel(); b.connecting = false; }
        return;
    }
    if (pairing) {
        if (b.connecting && !b.pairing_conn) { ble_gap_conn_cancel(); b.connecting = false; }
        if (!b.scanning && !b.connecting) {
            struct ble_gap_disc_params p = { .itvl = 0x50, .window = 0x30, .filter_policy = 0,
                                             .limited = 0, .passive = 0, .filter_duplicates = 0 };
            int rc = ble_gap_disc(b.own_addr_type, BLE_HS_FOREVER, &p, gap_cb, NULL);
            if (rc == 0) { b.scanning = true; gamepad_tp_detail("Looking for a gamepad in pairing mode"); }
            else ESP_LOGW(TAG, "scan: rc=%d", rc);
        }
        return;
    }
    if (b.scanning) { ble_gap_disc_cancel(); b.scanning = false; }
    if (b.bonded && !b.connecting) connect_to(&b.addr, 10000);   // waits for the pad to wake
}

// ── bring-up ─────────────────────────────────────────────────────────────────
// Our own address for pairing. LE Secure Connections hashes both addresses into
// the DHKey check, so the host must use exactly the address the controller sends.
// The factory C6 slave's reported public address cannot be trusted for that (an
// Xbox pad answered "DHKey check failed" every time), so the panel uses its own
// static random address, made once and kept in NVS so bonds survive a restart.
static void own_static_addr(void)
{
    uint8_t a[6];
    size_t n = sizeof(a);
    nvs_handle_t h;
    bool have = false;
    if (nvs_open("fp_gp", NVS_READONLY, &h) == ESP_OK) {
        have = nvs_get_blob(h, "own", a, &n) == ESP_OK && n == sizeof(a);
        nvs_close(h);
    }
    if (!have) {
        ble_addr_t r;
        if (ble_hs_id_gen_rnd(0, &r) != 0) return;     // static random: top two bits set
        memcpy(a, r.val, sizeof(a));
        if (nvs_open("fp_gp", NVS_READWRITE, &h) == ESP_OK) { nvs_set_blob(h, "own", a, sizeof(a)); nvs_commit(h); nvs_close(h); }
    }
    if (ble_hs_id_set_rnd(a) == 0) {
        b.own_addr_type = BLE_OWN_ADDR_RANDOM;
        ESP_LOGI(TAG, "own address %02x:%02x:%02x:%02x:%02x:%02x (static random)", a[5], a[4], a[3], a[2], a[1], a[0]);
    }
}

static void on_sync(void)
{
    uint8_t pub[6];
    if (ble_hs_id_copy_addr(BLE_ADDR_PUBLIC, pub, NULL) == 0)
        ESP_LOGI(TAG, "controller public address %02x:%02x:%02x:%02x:%02x:%02x", pub[5], pub[4], pub[3], pub[2], pub[1], pub[0]);
    b.own_addr_type = BLE_OWN_ADDR_PUBLIC;
    own_static_addr();
    if (b.own_addr_type != BLE_OWN_ADDR_RANDOM) {
        ble_hs_util_ensure_addr(0);
        ble_hs_id_infer_auto(0, &b.own_addr_type);
    }
    b.synced = true;
    lp_on_sync(b.own_addr_type);
    ESP_LOGI(TAG, "Bluetooth host synced with its controller");
    gamepad_tp_checked();
    gamepad_tp_supported(true, b.bonded ? "Waiting for the gamepad" : "No gamepad paired");
}

static void on_reset(int reason)
{
    ESP_LOGW(TAG, "Bluetooth host reset (reason %d)", reason);
    b.synced = false;
    lp_on_reset();
    if (b.conn != BLE_HS_CONN_HANDLE_NONE || b.st == ST_READY) { reset_conn(); gamepad_tp_connected(false); }
    b.scanning = b.connecting = false;
}

static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static bool bring_up(void)
{
    gamepad_tp_detail("Starting Bluetooth");
    char why[120] = "";
#if CONFIG_ESP_HOSTED_ENABLE_BT_NIMBLE
    // The C6 link: already up if the panel's Wi-Fi brought it up; idempotent otherwise.
    panel_c6_lock();
    esp_hosted_connect_to_slave();
    if (!is_transport_tx_ready()) {
        panel_c6_unlock();
        gamepad_tp_supported(false, "the C6 co-processor does not answer over SDIO");
        return false;
    }
    esp_hosted_coprocessor_fwver_t v = {0};
    bool have_ver = esp_hosted_get_coprocessor_fwversion(&v) == ESP_OK;
    bool ok = true;
    panel_wifi_share_radio();
    if (!have_ver) {
        // Either the C6 is not answering at all, or its slave predates the version RPC.
        ESP_LOGW(TAG, "the C6 did not report its esp_hosted version");
        c6_note_version("");
    } else {
        ESP_LOGI(TAG, "C6 co-processor: esp_hosted %lu.%lu.%lu", (unsigned long)v.major1,
                 (unsigned long)v.minor1, (unsigned long)v.patch1);
        char ver[32];
        snprintf(ver, sizeof(ver), "%lu.%lu.%lu", (unsigned long)v.major1, (unsigned long)v.minor1, (unsigned long)v.patch1);
        c6_note_version(ver);
    }
    // esp_hosted >= 2.5.2 slaves keep the controller off until the host enables it;
    // older ones run it from boot and have no RPC for it (it would time out).
    bool modern = have_ver && (v.major1 > 2 || (v.major1 == 2 && (v.minor1 > 5 || (v.minor1 == 5 && v.patch1 >= 2))));
    if (modern || !have_ver) {
        esp_err_t e = esp_hosted_bt_controller_init();
        if (e == ESP_OK) e = esp_hosted_bt_controller_enable();
        if (e != ESP_OK) {
            ESP_LOGW(TAG, "esp_hosted_bt_controller_init/enable: %s", esp_err_to_name(e));
            if (modern) { ok = false; snprintf(why, sizeof(why), "the C6 refused to start its Bluetooth controller (esp_hosted %lu.%lu.%lu)",
                                               (unsigned long)v.major1, (unsigned long)v.minor1, (unsigned long)v.patch1); }
        }
    } else {
        ESP_LOGI(TAG, "pre-2.5.2 slave: its Bluetooth controller runs from boot");
    }
    panel_c6_unlock();
    if (!ok) { gamepad_tp_supported(false, why); return false; }
#endif  // else the chip's own controller, which nimble_port_init() starts

    if (nimble_port_init() != ESP_OK) { gamepad_tp_supported(false, "the Bluetooth host could not start"); return false; }
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_NO_IO;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 0;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_store_config_init();
    ble_npl_event_init(&s_tick_ev, tick, NULL);
    nimble_port_freertos_init(host_task);

    for (int i = 0; i < 80 && !b.synced; i++) vTaskDelay(pdMS_TO_TICKS(100));
    if (!b.synced) {
#if CONFIG_ESP_HOSTED_ENABLE_BT_NIMBLE
        if (have_ver) snprintf(why, sizeof(why), "the C6 (esp_hosted %lu.%lu.%lu) does not answer Bluetooth HCI: see FILLA-PANEL.md 15",
                               (unsigned long)v.major1, (unsigned long)v.minor1, (unsigned long)v.patch1);
        else snprintf(why, sizeof(why), "the C6 does not answer Bluetooth HCI: its esp_hosted firmware needs Bluetooth (FILLA-PANEL.md 15)");
#else
        snprintf(why, sizeof(why), "the Bluetooth controller does not answer");
#endif
        ESP_LOGE(TAG, "%s", why);
        gamepad_tp_supported(false, why);
        // The host keeps trying; on_sync marks it supported if the controller ever answers.
    }
    return true;
}

static void bt_task(void *arg)
{
    (void)arg;
    // Bluetooth (and the C6 link) start only when wanted: a pad is bonded, or someone
    // asked to pair one. A wired panel nobody pairs a pad with never wakes the C6.
    while (!b.bonded && !s_want_pairing && !lp_wants_bt()) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (!bring_up()) { vTaskDelete(NULL); return; }
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(200));
        ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &s_tick_ev);
    }
}

void gp_ble_start(void)
{
    nvs_load();
    publish_identity();
    gamepad_tp_supported(true, b.bonded ? "Starting Bluetooth" : "Not checked yet: Bluetooth starts when a gamepad is paired");
    psram_task(bt_task, "gp_bt", 6144, NULL, 5, &s_task);
}

// lp.c: start Bluetooth if it has not started (a printer is paired or being
// searched for), and tick now.
void gp_ble_wake(void)
{
    if (s_task) xTaskNotifyGive(s_task);
}

void gp_ble_set_pairing(bool on)
{
    s_want_pairing = on;
    if (s_task) xTaskNotifyGive(s_task);
}

void gp_ble_forget(void)
{
    s_want_forget = true;
    s_want_pairing = false;
    if (!b.synced) {                               // Bluetooth never started: just forget
        b.bonded = false; b.name[0] = 0;
        nvs_save(false);
        s_want_forget = false;
    }
    if (s_task) xTaskNotifyGive(s_task);
}

#else  // built without Bluetooth

void gp_ble_start(void) { gamepad_tp_supported(false, "this firmware was built without Bluetooth (CONFIG_BT_NIMBLE_ENABLED)"); }
void gp_ble_set_pairing(bool on) { (void)on; }
void gp_ble_wake(void) {}
void gp_ble_forget(void) {}

#endif
