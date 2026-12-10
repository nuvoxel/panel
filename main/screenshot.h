// FillaPanel — the screen as it is now, for GET /api/v1/screen.
#pragma once
#include "esp_http_server.h"

// Render the active screen (and anything on the top layer over it) and send it as a
// 24-bit BMP, in the screen's landscape orientation. Takes the LVGL lock while it renders.
esp_err_t screenshot_send(httpd_req_t *req);
