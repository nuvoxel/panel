// FillaPanel — pin map for the ws43 + backbox-poe stack.
//
// Copied (trimmed to what the bridge uses) from mmkeypad's firmware-idf/main/board.h,
// MMK_BOARD_WS43 section — github.com/nuvoxel/MMKeypad, Apache-2.0. Those values
// are verified on this hardware (see apps/mmkeypad/hardware/backbox-poe/
// BRINGUP-LOG-revC.md); keep them in step if either side changes.
#pragma once

#define FILLA_PANEL_BOARD_NAME   "ws43+backbox-poe"

// ── Display: native portrait 480x800 ST7701 over 2-lane MIPI-DSI ────────────
#define LCD_WIDTH        480
#define LCD_HEIGHT       800
#define DSI_LANES        2
#define DSI_LANE_MBPS    500
#define DSI_DPI_CLK_MHZ  30
#define DSI_PHY_LDO_CHAN 3      // LDO_VO3 powers the MIPI D-PHY (2.5 V)
#define DSI_PHY_LDO_MV   2500
#define DSI_HSYNC_PULSE  12
#define DSI_HBP          42
#define DSI_HFP          42
#define DSI_VSYNC_PULSE  8
#define DSI_VBP          2
#define DSI_VFP          60

// GPIO39-48 sit on their own LDO domain (LDO_VO4); acquire it or they idle ~1.2 V
// and the halo (GPIO48) stays dark.
#define IO_LDO_CHAN      4
#define IO_LDO_MV        3300

// Backlight: direct GPIO, LEDC PWM, output INVERTED (see bsp_ws43.c).
#define PIN_LCD_BL       26
#define LCD_BL_PWM_HZ    5000
#define PIN_LCD_RST      27

// GT911 touch on I2C0 (SDA 7 / SCL 8), INT not connected -> polled.
#define TOUCH_I2C_PORT   0
#define PIN_TOUCH_SDA    7
#define PIN_TOUCH_SCL    8
#define PIN_TOUCH_RST    23
#define PIN_TOUCH_INT    -1

// ── backbox-poe carrier ──────────────────────────────────────────────────────
// IP101GA over RMII; ESP-IDF's P4 ETH_ESP32_EMAC_DEFAULT_CONFIG() already matches
// (MDC=31 MDIO=52 CLK_EXT_IN=50 TX_EN=49 TXD0=34 TXD1=35 CRS_DV=28 RXD0=29 RXD1=30).
#define ETH_PHY_RST_GPIO 51
#define ETH_PHY_ADDR     1

// Halo: 24x SK6812SIDE ring, GPIO48 via a 74AHCT level shifter.
#define PIN_RGB_LED      48
#define HALO_COUNT       24
#define HALO_BRIGHT_SCALE 50    // a 24 px ring at full white is ~1.4 A; cap it

// ── USB host toward the Z1 ───────────────────────────────────────────────────
// The P4's HS OTG PHY is wired to the ws43's own USB-C #1 ("native"). J3 on the
// carrier is the FS USB-Serial-JTAG console and cannot host.
// HW VERIFY: whether USB-C #1 sources VBUS in host mode (it may only sink). The
// Z1 is self-powered, so its device side may enumerate without VBUS — or may
// wait for it. Meter it before relying on it (docs/FILLA-PANEL-MAKERA-Z1.md, open questions).
