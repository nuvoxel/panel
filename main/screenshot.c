// FillaPanel — screenshots for GET /api/v1/screen.
//
// LVGL renders the active screen again into a PSRAM buffer (lv_snapshot), in the
// logical landscape orientation, so the result is what a person facing the panel
// sees, not the panel's native portrait framebuffer. A top layer with content (the
// settings page, its keyboard) is rendered separately and blended over it. The
// image goes out as a bottom-up 24-bit BMP, 16 rows per chunk: LVGL's RGB888 is
// already in BMP's B,G,R byte order, so the rows go as they are.
#include "screenshot.h"
#include "bsp.h"
#include <string.h>
#include <stdio.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "lvgl.h"

static const char *TAG = "screen";
static uint32_t s_seq;

static void put_le(uint8_t *p, uint32_t v, int n) { for (int i = 0; i < n; i++) p[i] = (uint8_t)(v >> (8 * i)); }

static void blend_top(lv_draw_buf_t *base, const lv_draw_buf_t *top)
{
    uint32_t w = base->header.w, h = base->header.h;
    if (top->header.w != w || top->header.h != h) return;
    for (uint32_t y = 0; y < h; y++) {
        uint8_t *d = base->data + y * base->header.stride;
        const uint8_t *s = top->data + y * top->header.stride;
        for (uint32_t x = 0; x < w; x++, d += 3, s += 4) {
            uint32_t a = s[3];
            if (!a) continue;
            for (int c = 0; c < 3; c++) d[c] = (uint8_t)((s[c] * a + d[c] * (255 - a)) / 255);
        }
    }
}

esp_err_t screenshot_send(httpd_req_t *req)
{
    lv_draw_buf_t *img = NULL;
    if (!bsp_has_display()) {
        httpd_resp_set_status(req, "404 Not Found");
        return httpd_resp_sendstr(req, "{\"error\":\"no_screen\",\"message\":\"This Panel has no screen.\"}");
    }
    if (!lvgl_port_lock(2000)) {
        httpd_resp_set_status(req, "503 Service Unavailable");
        return httpd_resp_sendstr(req, "The screen is busy; try again.");
    }
    img = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB888);
    lv_obj_t *top = lv_layer_top();
    if (img && top && lv_obj_get_child_count(top) > 0) {
        lv_draw_buf_t *over = lv_snapshot_take(top, LV_COLOR_FORMAT_ARGB8888);
        if (over) { blend_top(img, over); lv_draw_buf_destroy(over); }
    }
    lvgl_port_unlock();
    if (!img) {
        ESP_LOGW(TAG, "snapshot failed (out of memory?)");
        httpd_resp_set_status(req, "500 Internal Server Error");
        return httpd_resp_sendstr(req, "Could not capture the screen.");
    }

    uint32_t w = img->header.w, h = img->header.h;
    uint32_t row = w * 3, pad = (4 - row % 4) % 4, size = 54 + (row + pad) * h;
    uint8_t hdr[54] = { 'B', 'M' };
    put_le(hdr + 2, size, 4);
    put_le(hdr + 10, 54, 4);
    put_le(hdr + 14, 40, 4);
    put_le(hdr + 18, w, 4);
    put_le(hdr + 22, h, 4);           // positive height: rows bottom-up
    put_le(hdr + 26, 1, 2);
    put_le(hdr + 28, 24, 2);
    put_le(hdr + 34, (row + pad) * h, 4);
    put_le(hdr + 38, 2835, 4);
    put_le(hdr + 42, 2835, 4);

    char seq[16];
    snprintf(seq, sizeof(seq), "%lu", (unsigned long)++s_seq);
    httpd_resp_set_type(req, "image/bmp");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Access-Control-Expose-Headers", "X-Screen-Seq");
    httpd_resp_set_hdr(req, "X-Screen-Seq", seq);
    esp_err_t e = httpd_resp_send_chunk(req, (const char *)hdr, sizeof(hdr));
    // Many rows at a time: each chunk is a round of small packets of its own.
    uint32_t full = row + pad, at = 0, room = full * 16;
    uint8_t *some = heap_caps_calloc(1, room, MALLOC_CAP_SPIRAM);
    if (!some) e = ESP_ERR_NO_MEM;
    for (int32_t y = (int32_t)h - 1; e == ESP_OK && y >= 0; y--) {
        memcpy(some + at, img->data + y * img->header.stride, row);
        at += full;
        if (at == room || !y) { e = httpd_resp_send_chunk(req, (const char *)some, at); at = 0; }
    }
    heap_caps_free(some);
    if (e == ESP_OK) e = httpd_resp_send_chunk(req, NULL, 0);
    lv_draw_buf_destroy(img);
    return e;
}
