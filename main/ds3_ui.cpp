/*
 * Cardputer-ADV ST7789 (240x135) Live DualShock 3 Visualizer UI
 */

#include "ds3_ui.h"
#include "ds3_input.h"
#include "ds3_usb.h"
#include "ds3_wifi.h"

#include <M5Unified.hpp>
#include <M5GFX.h>
#include "esp_timer.h"
#include <stdio.h>
#include <string.h>

static M5Canvas s_canvas(&M5.Display);
static uint64_t s_last_draw_us = 0;
static uint64_t s_last_batt_us = 0;
static int      s_cached_batt  = 100;
static uint32_t s_last_buttons = 0xFFFFFFFF;
static uint8_t  s_last_sticks[4] = {0};
static uint8_t  s_last_leds = 0xFF;
static bool     s_last_usb = false;
static bool     s_last_help = false;
static bool     s_last_web = false;
static ds3_wifi_state_t s_last_wifi = DS3_WIFI_INIT;
static char     s_last_ip[16] = "";
static ds3_wasd_mode_t s_last_mode = WASD_MODE_DPAD;

void ds3_ui_init(void)
{
    s_canvas.setColorDepth(16);
    s_canvas.createSprite(240, 135);
    s_canvas.setTextDatum(TL_DATUM);
}

static void draw_btn_pill(int x, int y, int w, int h, const char *label, bool active, uint16_t active_col)
{
    uint16_t bg = active ? active_col : 0x2104;
    uint16_t fg = active ? TFT_BLACK : 0xCE59;
    uint16_t bd = active ? TFT_WHITE : 0x4A69;
    s_canvas.fillRoundRect(x, y, w, h, 3, bg);
    s_canvas.drawRoundRect(x, y, w, h, 3, bd);
    s_canvas.setTextColor(fg);
    s_canvas.setTextDatum(MC_DATUM);
    s_canvas.drawString(label, x + w / 2, y + h / 2);
    s_canvas.setTextDatum(TL_DATUM);
}

static void draw_stick(int cx, int cy, int r, uint8_t ax, uint8_t ay, bool click, const char *tag)
{
    s_canvas.drawCircle(cx, cy, r, click ? TFT_CYAN : 0x5ACB);
    int dx = ((int)ax - 128) * (r - 4) / 128;
    int dy = ((int)ay - 128) * (r - 4) / 128;
    uint16_t dot_col = (dx != 0 || dy != 0 || click) ? TFT_CYAN : 0x8410;
    s_canvas.fillCircle(cx + dx, cy + dy, 4, dot_col);
    s_canvas.setTextColor(0x9CD3);
    s_canvas.setTextDatum(TC_DATUM);
    s_canvas.drawString(tag, cx, cy + r + 2);
    s_canvas.setTextDatum(TL_DATUM);
}

static void draw_help_screen(void)
{
    s_canvas.fillScreen(0x0841);
    s_canvas.fillRect(0, 0, 240, 18, 0x10A2);
    s_canvas.setTextColor(TFT_CYAN);
    s_canvas.drawString("KEYMAP (Fn+H to close)", 6, 4);

    s_canvas.setTextColor(TFT_WHITE);
    int y = 24;
    s_canvas.drawString("WASD    : D-Pad / L-Stick (Tab)", 6, y); y += 13;
    s_canvas.drawString("; , . / : Right Stick", 6, y); y += 13;
    s_canvas.drawString("I/L/K/J : Tri / Cir / X / Sqr", 6, y); y += 13;
    s_canvas.drawString("Ent/Del : X / Cir (XMB quick)", 6, y); y += 13;
    s_canvas.drawString("Q/1 O/P : L1/L2  R1/R2", 6, y); y += 13;
    s_canvas.drawString("Z / M   : L3 / R3", 6, y); y += 13;
    s_canvas.drawString("V / B   : SELECT / START", 6, y); y += 13;
    s_canvas.drawString("SPC/G0  : PS/Guide | Fn+W:AP Fn+M:Mode", 6, y);
}

void ds3_ui_render(bool force)
{
    ds3_input_state_t in;
    ds3_host_status_t hs;
    ds3_net_status_t  ns;
    ds3_usb_get_effective_input(&in);
    ds3_usb_get_host_status(&hs);
    ds3_wifi_get_status(&ns);
    ds3_wasd_mode_t mode = ds3_input_get_wasd_mode();
    bool help = ds3_input_is_help_open();
    bool usb_ok = hs.usb_mounted && !hs.usb_suspended;
    bool web_ok = ds3_usb_is_web_active();

    uint64_t now = esp_timer_get_time();
    // Cap LCD refresh to 10 FPS (100 ms) so SPI/CPU stay completely out of the input path
    if (!force && (now - s_last_draw_us < 100000ULL)) {
        return;
    }

    // Quantize stick deltas (>=8 units) so tiny analog noise never triggers SPI redraws
    uint8_t qlx = in.lx >> 3, qly = in.ly >> 3, qrx = in.rx >> 3, qry = in.ry >> 3;
    bool changed = force
        || (in.buttons != s_last_buttons)
        || (qlx != s_last_sticks[0]) || (qly != s_last_sticks[1])
        || (qrx != s_last_sticks[2]) || (qry != s_last_sticks[3])
        || (hs.player_leds != s_last_leds)
        || (usb_ok != s_last_usb)
        || (web_ok != s_last_web)
        || (ns.state != s_last_wifi)
        || (strcmp(ns.ip, s_last_ip) != 0)
        || (mode != s_last_mode)
        || (help != s_last_help);

    if (!changed && (now - s_last_draw_us < 1000000ULL)) {
        return;
    }

    // Refresh battery % and charging state over I2C only once every 15 seconds
    if (s_last_batt_us == 0 || (now - s_last_batt_us >= 15000000ULL)) {
        s_cached_batt = M5.Power.getBatteryLevel();
        bool charging = (M5.Power.isCharging() == m5::Power_Class::is_charging_t::is_charging);
        ds3_usb_set_battery(s_cached_batt, charging);
        s_last_batt_us = now;
    }

    s_last_draw_us = now;
    s_last_buttons = in.buttons;
    s_last_sticks[0] = qlx; s_last_sticks[1] = qly;
    s_last_sticks[2] = qrx; s_last_sticks[3] = qry;
    s_last_leds = hs.player_leds;
    s_last_usb = usb_ok;
    s_last_web = web_ok;
    s_last_wifi = ns.state;
    strlcpy(s_last_ip, ns.ip, sizeof(s_last_ip));
    s_last_mode = mode;
    s_last_help = help;

    s_canvas.setTextSize(1);

    if (help) {
        draw_help_screen();
        s_canvas.pushSprite(0, 0);
        return;
    }

    s_canvas.fillScreen(0x0841);

    // Top status bar
    bool is_x360 = (ds3_usb_get_mode() == DS3_USB_MODE_XBOX360);
    s_canvas.fillRect(0, 0, 240, 18, 0x10A2);
    s_canvas.setTextColor(is_x360 ? TFT_GREEN : TFT_WHITE);
    s_canvas.drawString(is_x360 ? "XBOX360" : "PS3 DS3", 6, 5);

    // USB status badge
    uint16_t usb_col = usb_ok ? TFT_GREEN : TFT_RED;
    s_canvas.fillRoundRect(56, 3, 44, 12, 2, usb_col);
    s_canvas.setTextColor(TFT_BLACK);
    s_canvas.setTextDatum(MC_DATUM);
    s_canvas.drawString(usb_ok ? "USB OK" : "NO USB", 78, 9);
    s_canvas.setTextDatum(TL_DATUM);

    // Player LEDs P1..P4 (from PS3 Output Report 0x01)
    for (int i = 0; i < 4; i++) {
        bool lit = (hs.player_leds & (1u << i)) != 0;
        int lx = 108 + i * 20;
        s_canvas.fillRoundRect(lx, 3, 17, 12, 2, lit ? TFT_RED : 0x2104);
        s_canvas.setTextColor(lit ? TFT_WHITE : 0x6B4D);
        char lbl[3] = { 'P', (char)('1' + i), '\0' };
        s_canvas.setTextDatum(MC_DATUM);
        s_canvas.drawString(lbl, lx + 8, 9);
        s_canvas.setTextDatum(TL_DATUM);
    }

    // Battery % (cached every 15s)
    int batt = s_cached_batt;
    char bstr[8];
    snprintf(bstr, sizeof(bstr), "%d%%", batt);
    s_canvas.setTextColor(batt > 30 ? TFT_GREEN : TFT_YELLOW);
    s_canvas.setTextDatum(TR_DATUM);
    s_canvas.drawString(bstr, 236, 5);
    s_canvas.setTextDatum(TL_DATUM);

    const uint32_t b = in.buttons;

    // Shoulders: L2, L1 (left) | R1, R2 (right)
    draw_btn_pill(8,   22, 34, 14, "L2", b & DS3_BTN_L2, TFT_ORANGE);
    draw_btn_pill(46,  22, 34, 14, "L1", b & DS3_BTN_L1, TFT_YELLOW);
    draw_btn_pill(160, 22, 34, 14, "R1", b & DS3_BTN_R1, TFT_YELLOW);
    draw_btn_pill(198, 22, 34, 14, "R2", b & DS3_BTN_R2, TFT_ORANGE);

    // D-Pad (left)
    draw_btn_pill(28, 42, 20, 16, "U", b & DS3_BTN_UP,    TFT_CYAN);
    draw_btn_pill(8,  59, 20, 16, "L", b & DS3_BTN_LEFT,  TFT_CYAN);
    draw_btn_pill(48, 59, 20, 16, "R", b & DS3_BTN_RIGHT, TFT_CYAN);
    draw_btn_pill(28, 76, 20, 16, "D", b & DS3_BTN_DOWN,  TFT_CYAN);

    // Face buttons (right): Tri, Sqr, Cir, Cross
    draw_btn_pill(192, 42, 20, 16, "^", b & DS3_BTN_TRIANGLE, TFT_GREEN);
    draw_btn_pill(172, 59, 20, 16, "#", b & DS3_BTN_SQUARE,   TFT_MAGENTA);
    draw_btn_pill(212, 59, 20, 16, "O", b & DS3_BTN_CIRCLE,   TFT_RED);
    draw_btn_pill(192, 76, 20, 16, "X", b & DS3_BTN_CROSS,    0x4C9F);

    // Center system buttons: SELECT, PS, START
    draw_btn_pill(82,  42, 28, 14, "SEL", b & DS3_BTN_SELECT, TFT_WHITE);
    draw_btn_pill(130, 42, 28, 14, "STA", b & DS3_BTN_START,  TFT_WHITE);
    draw_btn_pill(104, 59, 32, 16, "PS",  b & DS3_BTN_PS,     TFT_RED);

    // Analog sticks (bottom center)
    draw_stick(92,  94, 13, in.lx, in.ly, (b & DS3_BTN_L3) != 0, "L3");
    draw_stick(148, 94, 13, in.rx, in.ry, (b & DS3_BTN_R3) != 0, "R3");

    // Rumble indicator (if PS3 sends rumble)
    if (hs.rumble_small || hs.rumble_large) {
        s_canvas.fillRoundRect(108, 22, 24, 12, 2, TFT_MAGENTA);
        s_canvas.setTextColor(TFT_WHITE);
        s_canvas.setTextDatum(MC_DATUM);
        s_canvas.drawString("RMB", 120, 28);
        s_canvas.setTextDatum(TL_DATUM);
    }

    // Bottom status bar: Wi-Fi / IP + mode / WEB badge
    s_canvas.fillRect(0, 120, 240, 15, 0x10A2);
    if (ns.state == DS3_WIFI_AP_SETUP) {
        s_canvas.setTextColor(TFT_ORANGE);
        s_canvas.drawString("AP:PocketPad-Setup 192.168.4.1", 4, 124);
    } else if (ns.state == DS3_WIFI_STA_CONNECTED) {
        char ip_line[32];
        snprintf(ip_line, sizeof(ip_line), "IP:%s", ns.ip);
        s_canvas.setTextColor(TFT_GREEN);
        s_canvas.drawString(ip_line, 4, 124);
        if (web_ok) {
            s_canvas.fillRoundRect(128, 121, 28, 13, 2, TFT_CYAN);
            s_canvas.setTextColor(TFT_BLACK);
            s_canvas.setTextDatum(MC_DATUM);
            s_canvas.drawString("WEB", 142, 127);
            s_canvas.setTextDatum(TL_DATUM);
        }
        s_canvas.setTextColor(mode == WASD_MODE_DPAD ? TFT_CYAN : TFT_YELLOW);
        s_canvas.drawString(mode == WASD_MODE_DPAD ? "DPAD" : "LSTK", 164, 124);
        s_canvas.setTextColor(0x9CD3);
        s_canvas.drawString("Fn+H", 206, 124);
    } else {
        s_canvas.setTextColor(TFT_YELLOW);
        s_canvas.drawString("WiFi: Connecting...", 4, 124);
        s_canvas.setTextColor(0x9CD3);
        s_canvas.drawString("Fn+W:AP", 184, 124);
    }

    s_canvas.pushSprite(0, 0);
}
