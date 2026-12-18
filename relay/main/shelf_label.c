// See shelf_label.h. The screen's pages and controls are eink_ui.c; this end keeps
// them fed (the board's state, the shelf from nuvoxel.com, the keys) and decides when
// and how the panel is redrawn:
//   - only when the picture changes (its CRC, kept in NVS for what rests on the screen,
//     so a restart showing the same thing does not flash it);
//   - a page someone is turning through: the partial waveform (about 0.3 s, no flash),
//     with a full refresh every PARTIALS_MAX of them against the ghost it leaves;
//   - what rests on the screen (the label, a setup or pairing page): a full refresh;
//   - a passing state (joining the Wi-Fi, connecting) only once it has lasted a moment,
//     and after a restart nothing but the label until the shelf has been asked for.
#include "shelf_label.h"
#include "sdkconfig.h"
#if CONFIG_NUVOXEL_RELAY_EINK213
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "eink213.h"
#include "eink_gfx.h"
#include "eink_keys.h"
#include "eink_ui.h"
#include "fiq_report.h"
#include "panel_model.h"
#include "panel_wifi.h"
#include "relay.h"
#include "update.h"

static const char *TAG = "shelf";

#define CHECK_MS      (5 * 60 * 1000)    // nuvoxel.com says when to look; this is for a missed word
#define RETRY_MS      (30 * 1000)
#define SETTLE_MS     1500               // several changes at once are one fetch
#define DPI           130                // 250 dots across 48.6 mm
#define IDLE_MS       (60 * 1000)        // back to the label
#define PASSING_MS    4000               // a passing state is drawn once it lasts this long
#define OFFLINE_MS    (60 * 1000)        // the label stays through a shorter Wi-Fi drop
#define BOOT_HOLD_MS  (90 * 1000)        // after a restart, the label on the panel stays until then
#define PARTIALS_MAX  8
#define ITEMS_ASKED   12                 // a small JSON: cJSON's nodes take internal RAM
#define JSON_MAX      12288

static TaskHandle_t s_ui, s_net;
static volatile bool s_screen;
static QueueHandle_t s_keys;
static SemaphoreHandle_t s_mx;

// What the net task last learned, under s_mx.
static struct {
    ui_shelf_t shelf;
    char place[48], within[48];
    int slots, n, more;
    bool left_right, have_label, refused, fetched;
    unsigned version;                    // counts every change
    ui_item_t *items;                    // ITEMS_ASKED
    uint8_t *label;                      // GFX_BYTES
} s_got;

// A move the screen asked for, and its outcome.
static volatile bool s_move_asked;
static char s_move_id[40];
static int s_move_slot;
static volatile int s_move_result;       // 0 none, 1 saved, 2 not
static char s_move_msg[96];

static void *big_alloc(size_t n)
{
    void *p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : calloc(1, n);
}

// What is on the screen, kept over a restart so that starting up does not flash it.
static uint32_t shown_load(void)
{
    nvs_handle_t h;
    uint32_t v = 0;
    if (nvs_open("shelf", NVS_READONLY, &h) == ESP_OK) { nvs_get_u32(h, "shown", &v); nvs_close(h); }
    return v;
}

static void shown_save(uint32_t v)
{
    nvs_handle_t h;
    if (nvs_open("shelf", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u32(h, "shown", v);
    nvs_commit(h);
    nvs_close(h);
}

// ── nuvoxel.com ──────────────────────────────────────────────────────────────

static void copy_str(char *dst, size_t n, const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItem(o, key);
    gfx_ascii(dst, n, cJSON_IsString(v) ? v->valuestring : "");
}

// The shelf's items (/api/v1/label/shelf-items). Returns the HTTP status.
static int fetch_items(void)
{
    char *body = big_alloc(JSON_MAX + 1);
    if (!body) return 0;
    size_t n = 0;
    char path[64];
    snprintf(path, sizeof(path), "/api/v1/label/shelf-items?max=%d", ITEMS_ASKED);
    int status = fiq_report_http_get(path, (uint8_t *)body, JSON_MAX, &n);
    body[n] = 0;
    cJSON *o = status == 200 && n < JSON_MAX ? cJSON_Parse(body) : NULL;
    free(body);
    if (status == 200 && !o) { ESP_LOGW(TAG, "the shelf's items did not parse (%u bytes)", (unsigned)n); return 0; }
    if (!o) return status;
    const cJSON *place = cJSON_GetObjectItem(o, "place");
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (!cJSON_IsObject(place)) {
        s_got.shelf = UI_SHELF_NONE;
        s_got.n = s_got.more = 0;
        s_got.have_label = false;
    } else {
        s_got.shelf = UI_SHELF_SET;
        copy_str(s_got.place, sizeof(s_got.place), place, "name");
        copy_str(s_got.within, sizeof(s_got.within), place, "within");
        const cJSON *v = cJSON_GetObjectItem(place, "slots");
        s_got.slots = cJSON_IsNumber(v) ? v->valueint : 0;
        s_got.left_right = cJSON_IsTrue(cJSON_GetObjectItem(place, "leftRight"));
        const cJSON *list = cJSON_GetObjectItem(o, "items"), *it;
        int k = 0;
        cJSON_ArrayForEach(it, list) {
            if (k == ITEMS_ASKED) break;
            ui_item_t *d = &s_got.items[k++];
            memset(d, 0, sizeof(*d));
            copy_str(d->id, sizeof(d->id), it, "id");
            copy_str(d->title, sizeof(d->title), it, "title");
            copy_str(d->brand, sizeof(d->brand), it, "brand");
            copy_str(d->material, sizeof(d->material), it, "material");
            copy_str(d->color, sizeof(d->color), it, "colorName");
            copy_str(d->amount, sizeof(d->amount), it, "amount");
            copy_str(d->slot_name, sizeof(d->slot_name), it, "slotName");
            copy_str(d->where, sizeof(d->where), it, "where");
            v = cJSON_GetObjectItem(it, "slot");
            d->slot = cJSON_IsNumber(v) ? v->valueint : 0;
            d->movable = cJSON_IsTrue(cJSON_GetObjectItem(it, "movable"));
        }
        s_got.n = k;
        v = cJSON_GetObjectItem(o, "more");
        s_got.more = (cJSON_IsNumber(v) ? v->valueint : 0) + (cJSON_GetArraySize(list) - k);
    }
    s_got.version++;
    xSemaphoreGive(s_mx);
    cJSON_Delete(o);
    return 200;
}

// The label (/api/v1/label/render). Returns how long to wait before looking again.
static int fetch_label(void)
{
    char path[112];
    snprintf(path, sizeof(path), "/api/v1/label/render?kind=shelf&format=raw&width=%d&height=%d&dpi=%d",
             GFX_W, GFX_H, DPI);
    uint8_t *bits = big_alloc(GFX_BYTES + 1);         // one more, to notice a longer answer
    if (!bits) return RETRY_MS;
    size_t n = 0;
    int wait = CHECK_MS;
    int status = fiq_report_http_get(path, bits, GFX_BYTES + 1, &n);
    if (status != 200) {
        ESP_LOGW(TAG, "no label (HTTP %d)", status);
        // No answer, or the server is in trouble: soon. Refused: that will not change by itself.
        if (status == 0 || status >= 500) wait = RETRY_MS;
        if (status == 403) { xSemaphoreTake(s_mx, portMAX_DELAY); s_got.refused = true; s_got.version++; xSemaphoreGive(s_mx); }
    } else if (n != GFX_BYTES) {
        // A server without shelf labels answers with a spool label of another size.
        ESP_LOGW(TAG, "a label of %u bytes does not fit this screen", (unsigned)n);
    } else {
        xSemaphoreTake(s_mx, portMAX_DELAY);
        if (!s_got.have_label || memcmp(s_got.label, bits, GFX_BYTES)) {
            memcpy(s_got.label, bits, GFX_BYTES);
            s_got.have_label = true;
            s_got.version++;
        }
        s_got.refused = false;
        xSemaphoreGive(s_mx);
    }
    free(bits);
    return wait;
}

static int fetch(void)
{
    int st = fetch_items();
    int wait = st == 0 || st >= 500 ? RETRY_MS : CHECK_MS;
    if (st == 403) {
        xSemaphoreTake(s_mx, portMAX_DELAY); s_got.refused = true; s_got.version++; xSemaphoreGive(s_mx);
    } else if (st == 200 || st == 404) {
        // 404: a server from before the item list; it still has the label.
        xSemaphoreTake(s_mx, portMAX_DELAY);
        bool none = st == 200 && s_got.shelf == UI_SHELF_NONE;
        if (st == 404) s_got.shelf = UI_SHELF_UNKNOWN;
        xSemaphoreGive(s_mx);
        if (!none) wait = fetch_label();
    }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_got.fetched = true;
    s_got.version++;
    xSemaphoreGive(s_mx);
    return wait;
}

static void save_move(void)
{
    char body[96], ans[256];
    snprintf(body, sizeof(body), "{\"itemId\":\"%s\",\"slot\":%d}", s_move_id, s_move_slot);
    size_t n = 0;
    int st = fiq_report_http_post("/api/v1/label/shelf-slot", body, (uint8_t *)ans, sizeof(ans) - 1, &n);
    ans[n] = 0;
    cJSON *o = cJSON_Parse(ans);
    const cJSON *e = o ? cJSON_GetObjectItem(o, "error") : NULL;
    const cJSON *name = o ? cJSON_GetObjectItem(o, "slotName") : NULL;
    if (st == 200) {
        char w[16];
        gfx_ascii(w, sizeof(w), cJSON_IsString(name) ? name->valuestring : "");
        if (!strcmp(w, "Left") || !strcmp(w, "Right")) snprintf(s_move_msg, sizeof(s_move_msg), "It is on the %s now.", !strcmp(w, "Left") ? "left" : "right");
        else snprintf(s_move_msg, sizeof(s_move_msg), "It is in position %d now.", s_move_slot);
    } else if (cJSON_IsString(e)) {
        char w[80];
        gfx_ascii(w, sizeof(w), e->valuestring);
        snprintf(s_move_msg, sizeof(s_move_msg), "%s.", w);
    } else snprintf(s_move_msg, sizeof(s_move_msg), st ? "nuvoxel.com answered HTTP %d." : "nuvoxel.com did not answer.", st);
    cJSON_Delete(o);
    ESP_LOGI(TAG, "move to %d: HTTP %d", s_move_slot, st);
    s_move_result = st == 200 ? 1 : 2;
}

static void net_task(void *arg)
{
    (void)arg;
    int wait = 2000;
    for (;;) {
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait))) {
            vTaskDelay(pdMS_TO_TICKS(SETTLE_MS));
            ulTaskNotifyTake(pdTRUE, 0);
        }
        // Until it is paired and online there is nothing to ask for.
        if (!fiq_report_registered() || !fiq_report_connected()) {
            if (s_move_asked) {
                s_move_asked = false;
                snprintf(s_move_msg, sizeof(s_move_msg), "Not connected to nuvoxel.com. Try again in a moment.");
                s_move_result = 2;
                xTaskNotifyGive(s_ui);
            }
            wait = 2000;
            continue;
        }
        if (s_move_asked) {
            s_move_asked = false;
            save_move();
            xTaskNotifyGive(s_ui);
        }
        wait = fetch();
        xTaskNotifyGive(s_ui);
    }
}

// ── the screen ───────────────────────────────────────────────────────────────

static void on_key(ui_ev_t ev)
{
    if (xQueueSend(s_keys, &ev, 0) == pdTRUE) xTaskNotifyGive(s_ui);
}

static ui_net_t net_of(const char *w)
{
    if (!strcmp(w, "joined")) return UI_NET_UP;
    if (!strcmp(w, "setup")) return UI_NET_SETUP;
    if (!strcmp(w, "joining")) return UI_NET_JOINING;
    if (!strcmp(w, "wrong_password")) return UI_NET_WRONG_PASSWORD;
    if (!strcmp(w, "not_found")) return UI_NET_NOT_FOUND;
    return UI_NET_FAILED;
}

static void read_state(ui_state_t *s, ui_item_t *items, uint8_t *label, unsigned *seen, bool *items_new)
{
    static int64_t down_since;
    int64_t now = esp_timer_get_time();
    panel_model_t m;
    panel_model_snapshot(&m);
    ui_net_t net = net_of(relay_wifi_state());
    if (net == UI_NET_UP) down_since = 0;
    else if (!down_since) down_since = now;
    s->net = net;
    s->offline_long = net != UI_NET_UP && now - down_since > OFFLINE_MS * 1000LL;
    strlcpy(s->ssid, m.wifi_ssid, sizeof(s->ssid));
    strlcpy(s->ap, relay_wifi_setup_name(), sizeof(s->ap));
    s->ap_open = relay_wifi_setup_open();
    strlcpy(s->ip, m.wifi_ip, sizeof(s->ip));
    int rssi = 0;
    s->rssi = net == UI_NET_UP && panel_wifi_rssi(&rssi) ? rssi : 0;
    s->paired = fiq_report_registered();
    s->connected = fiq_report_connected();
    strlcpy(s->code, s->paired ? "" : m.fiq_code, sizeof(s->code));
    s->registered = s->paired || s->code[0];
    strlcpy(s->version, esp_app_get_description()->version, sizeof(s->version));
    strlcpy(s->hw, fiq_report_hardware_id(), sizeof(s->hw));
    update_info_t up;
    update_info(&up);
    if (!up.checked) s->update[0] = 0;
    else if (!up.ok) strlcpy(s->update, "could not check", sizeof(s->update));
    else if (up.rel.newer) snprintf(s->update, sizeof(s->update), "%s available", up.rel.version);
    else strlcpy(s->update, "up to date", sizeof(s->update));

    xSemaphoreTake(s_mx, portMAX_DELAY);
    s->refused = fiq_report_refused() || s_got.refused;
    *items_new = s_got.version != *seen;
    if (*items_new) {
        *seen = s_got.version;
        s->shelf = s_got.shelf;
        strlcpy(s->place, s_got.place, sizeof(s->place));
        strlcpy(s->within, s_got.within, sizeof(s->within));
        s->slots = s_got.slots;
        s->left_right = s_got.left_right;
        s->n_items = s_got.n;
        s->more = s_got.more;
        memcpy(items, s_got.items, sizeof(ui_item_t) * s_got.n);
        s->have_label = s_got.have_label;
        if (s_got.have_label) memcpy(label, s_got.label, GFX_BYTES);
    }
    xSemaphoreGive(s_mx);
    s->items = items;
}

static void ui_task(void *arg)
{
    (void)arg;
    s_screen = eink213_init();
    if (!s_screen) { s_ui = NULL; vTaskDelete(NULL); return; }
    fiq_report_caps_changed();
    ui_item_t *items = big_alloc(sizeof(ui_item_t) * ITEMS_ASKED);
    uint8_t *label = big_alloc(GFX_BYTES), *fb = big_alloc(GFX_BYTES), *prev = big_alloc(GFX_BYTES);
    s_got.items = big_alloc(sizeof(ui_item_t) * ITEMS_ASKED);
    s_got.label = big_alloc(GFX_BYTES);
    if (!items || !label || !fb || !prev || !s_got.items || !s_got.label) {
        ESP_LOGE(TAG, "no memory for the screen");
        s_ui = NULL; vTaskDelete(NULL); return;
    }
    xTaskCreate(net_task, "shelf_net", 8192, NULL, 2, &s_net);
    eink_keys_start(on_key);

    ui_t u;
    ui_init(&u);
    ui_state_t st;
    memset(&st, 0, sizeof(st));
    unsigned seen = ~0u;
    uint32_t shown = shown_load(), saved = shown, pending = 0;
    bool have_prev = false, was_paired = false, boot_hold = shown != 0;
    int partials = 0;
    int64_t last_key = 0, pending_since = 0, retry_at = 0;

    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
        int64_t now = esp_timer_get_time() / 1000;
        bool items_new = false;
        read_state(&st, items, label, &seen, &items_new);
        if (items_new) ui_items_changed(&u, &st);
        if (st.paired && !was_paired) xTaskNotifyGive(s_net);      // just paired: the shelf now
        was_paired = st.paired;

        ui_ev_t ev;
        while (xQueueReceive(s_keys, &ev, 0) == pdTRUE) { ui_event(&u, &st, ev); last_key = now; }
        if (u.page != UI_PG_REST && now - last_key > IDLE_MS) ui_event(&u, &st, UI_EV_IDLE);
        if (u.act == UI_ACT_MOVE && u.page == UI_PG_RESULT) {
            strlcpy(s_move_id, u.item_id, sizeof(s_move_id));
            s_move_slot = u.target;
            s_move_result = 0;
            s_move_asked = true;
            xTaskNotifyGive(s_net);
        } else if (u.act == UI_ACT_REFRESH) {
            xTaskNotifyGive(s_net);
        }
        u.act = UI_ACT_NONE;
        if (s_move_result) {
            ui_move_done(&u, s_move_result == 1, s_move_msg);
            s_move_result = 0;
        }

        xSemaphoreTake(s_mx, portMAX_DELAY);
        bool fetched = s_got.fetched;
        xSemaphoreGive(s_mx);
        if (boot_hold && (fetched || st.refused || !st.paired || now > BOOT_HOLD_MS)) boot_hold = false;

        ui_render(&u, &st, st.have_label ? label : NULL, fb);
        uint32_t h = gfx_hash(fb);
        if (h == shown || now < retry_at) { pending = 0; continue; }
        bool resting = u.page == UI_PG_REST;
        ui_screen_t scr = ui_resting(&st);
        if (resting && boot_hold) continue;               // the label on the panel stays for now
        if (resting && ui_screen_passing(scr)) {
            if (h != pending) { pending = h; pending_since = now; continue; }
            if (now - pending_since < PASSING_MS) continue;
        }
        pending = 0;
        bool full = resting || !have_prev || partials >= PARTIALS_MAX;
        bool ok = full ? eink213_show(fb) : eink213_show_partial(fb, prev);
        if (!ok) {
            have_prev = false;                             // half a picture may be on it
            shown = 0;
            retry_at = now + RETRY_MS;
            continue;
        }
        memcpy(prev, fb, GFX_BYTES);
        have_prev = true;
        shown = h;
        partials = full ? 0 : partials + 1;
        if (resting && h != saved) { shown_save(h); saved = h; }
        if (resting && scr == UI_SCR_LABEL) ESP_LOGI(TAG, "label drawn");
    }
}

void shelf_label_start(void)
{
    s_mx = xSemaphoreCreateMutex();
    s_keys = xQueueCreate(16, sizeof(ui_ev_t));
    xTaskCreate(ui_task, "shelf", 7168, NULL, 2, &s_ui);
}

void shelf_label_refresh(void)
{
    if (s_net) xTaskNotifyGive(s_net);
}

void shelf_label_caps(cJSON *caps)
{
    if (!s_screen) return;
    cJSON *d = cJSON_AddObjectToObject(caps, "display");
    cJSON_AddBoolToObject(d, "detected", true);
    cJSON_AddStringToObject(d, "kind", "eink");
    cJSON_AddStringToObject(d, "chip", "SSD1680");
    cJSON_AddStringToObject(d, "interface", "SPI");
    cJSON_AddNumberToObject(d, "width", EINK213_W);
    cJSON_AddNumberToObject(d, "height", EINK213_H);
    cJSON_AddBoolToObject(d, "controls", true);        // the dial and two buttons (eink_keys.h)
}
#endif
