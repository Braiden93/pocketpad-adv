/*
 * Genuine Sony DualShock 3 / Sixaxis (054C:0268) USB HID Device for ESP32-S3
 *
 * Implements:
 *   - Verbatim 148-byte Sony Sixaxis/DS3 HID Report Descriptor
 *   - Sony VID/PID (0x054C:0x0268), "Sony" / "PLAYSTATION(R)3 Controller"
 *   - Dual interrupt endpoints: EP 0x81 IN (64B, 1ms) + EP 0x02 OUT (64B, 1ms)
 *   - Full PS3 control-transfer handshake:
 *       GET_REPORT(Feature): 0x01, 0xF2, 0xF5, 0xEF, 0xF7, 0xF8
 *       SET_REPORT(Feature): 0xEF, 0xF5, 0xF4 (operational enable)
 *       SET_REPORT(Output) / EP02 OUT: 0x01 (Player LEDs P1-P4 + rumble)
 *   - 49-byte Input Report 0x01 (all 17 buttons incl. PS, 4 stick axes,
 *     12 pressure-sensitive analog bytes, power/cable status, neutral IMU)
 */

#include "ds3_usb.h"
#include "ds3_web.h"
#include "ds3_udp.h"
#include "x360_usb.h"

#include <string.h>
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tinyusb.h"
#include "tusb.h"
#include "class/hid/hid_device.h"

static const char *TAG = "ds3_usb";

#define EPNUM_DS3_IN   0x81
#define EPNUM_DS3_OUT  0x02
#define TUSB_DESC_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_HID_INOUT_DESC_LEN)

// Verbatim 148-byte Sony Sixaxis / DualShock 3 HID Report Descriptor
static const uint8_t s_ds3_hid_report_desc[148] = {
    0x05, 0x01, 0x09, 0x04, 0xA1, 0x01, 0xA1, 0x02, 0x85, 0x01, 0x75, 0x08,
    0x95, 0x01, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x81, 0x03, 0x75, 0x01, 0x95,
    0x13, 0x15, 0x00, 0x25, 0x01, 0x35, 0x00, 0x45, 0x01, 0x05, 0x09, 0x19,
    0x01, 0x29, 0x13, 0x81, 0x02, 0x75, 0x01, 0x95, 0x0D, 0x06, 0x00, 0xFF,
    0x81, 0x03, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x05, 0x01, 0x09, 0x01, 0xA1,
    0x00, 0x75, 0x08, 0x95, 0x04, 0x35, 0x00, 0x46, 0xFF, 0x00, 0x09, 0x30,
    0x09, 0x31, 0x09, 0x32, 0x09, 0x35, 0x81, 0x02, 0xC0, 0x05, 0x01, 0x75,
    0x08, 0x95, 0x27, 0x09, 0x01, 0x81, 0x02, 0x75, 0x08, 0x95, 0x30, 0x09,
    0x01, 0x91, 0x02, 0x75, 0x08, 0x95, 0x30, 0x09, 0x01, 0xB1, 0x02, 0xC0,
    0xA1, 0x02, 0x85, 0x02, 0x75, 0x08, 0x95, 0x30, 0x09, 0x01, 0xB1, 0x02,
    0xC0, 0xA1, 0x02, 0x85, 0xEE, 0x75, 0x08, 0x95, 0x30, 0x09, 0x01, 0xB1,
    0x02, 0xC0, 0xA1, 0x02, 0x85, 0xEF, 0x75, 0x08, 0x95, 0x30, 0x09, 0x01,
    0xB1, 0x02, 0xC0, 0xC0
};

static const tusb_desc_device_t s_ds3_device_desc = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = 0x00,
    .bDeviceSubClass    = 0x00,
    .bDeviceProtocol    = 0x00,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor           = 0x054C, // Sony Corp.
    .idProduct          = 0x0268, // PLAYSTATION(R)3 Controller
    .bcdDevice          = 0x0100,
    .iManufacturer      = 0x01,
    .iProduct           = 0x02,
    .iSerialNumber      = 0x00,
    .bNumConfigurations = 0x01,
};

static const char *s_ds3_string_desc[] = {
    (const char[]){ 0x09, 0x04 },     // 0: English (0x0409)
    "Sony",                           // 1: Manufacturer
    "PLAYSTATION(R)3 Controller",     // 2: Product
};

static const uint8_t s_ds3_config_desc[] = {
    // Config number, interface count, string index, total length, attribute, power in mA
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, TUSB_DESC_TOTAL_LEN, TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 500),
    // Interface 0, string idx 0, protocol none, report desc len 148, EP OUT 0x02, EP IN 0x81, 64B, 1ms
    TUD_HID_INOUT_DESCRIPTOR(0, 0, HID_ITF_PROTOCOL_NONE, sizeof(s_ds3_hid_report_desc),
                             EPNUM_DS3_OUT, EPNUM_DS3_IN, 64, 1),
};

// Genuine DS3/Sixaxis Feature Report templates (64 bytes each)
static const uint8_t s_report_01[64] = {
    0x00, 0x01, 0x04, 0x00, 0x07, 0x0c, 0x01, 0x02, 0x18, 0x18, 0x18,
    0x18, 0x09, 0x0a, 0x10, 0x11, 0x12, 0x13, 0x00, 0x00, 0x00, 0x00,
    0x04, 0x00, 0x02, 0x02, 0x02, 0x02, 0x00, 0x00, 0x00, 0x04, 0x04,
    0x04, 0x04, 0x00, 0x00, 0x03, 0x00, 0x01, 0x02, 0x00, 0x00, 0x17,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

static const uint8_t s_report_f2[64] = {
    0xf2, 0xff, 0xff, 0x00, 0x00, 0x1b, 0xdc, 0x4f, 0x55, 0x80, 0x00,
    0x03, 0x50, 0x81, 0xd8, 0x01, 0x8a, 0x13, 0x00, 0x00, 0x00, 0x00,
    0x04, 0x00, 0x02, 0x02, 0x02, 0x02, 0x00, 0x00, 0x00, 0x04, 0x04,
    0x04, 0x04, 0x00, 0x00, 0x04, 0x00, 0x01, 0x02, 0x07, 0x00, 0x17,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

static const uint8_t s_report_f5[64] = {
    0x01, 0x00, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xff, 0xf7, 0x00,
    0x03, 0x50, 0x81, 0xd8, 0x01, 0x8a, 0x13, 0x00, 0x00, 0x00, 0x00,
    0x04, 0x00, 0x02, 0x02, 0x02, 0x02, 0x00, 0x00, 0x00, 0x04, 0x04,
    0x04, 0x04, 0x00, 0x00, 0x04, 0x00, 0x01, 0x02, 0x07, 0x00, 0x17,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

// Feature 0xEF Page 0xA0: Sixaxis sensor calibration EEPROM (16 bytes at offset 0x11)
// Four big-endian u16 pairs (zero, -1g): X=512/399, Y=512/399, Z=512/399 (113 counts/g), Gyro=512/0
static const uint8_t s_report_ef_a0[64] = {
    0x00, 0xef, 0x04, 0x00, 0x07, 0x03, 0x01, 0xa0, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x02, 0x00, 0x01, 0x8f, // Accel X: 0g=512, -1g=399
    0x02, 0x00, 0x01, 0x8f, // Accel Y: 0g=512, -1g=399
    0x02, 0x00, 0x01, 0x8f, // Accel Z: 0g=512, -1g=399
    0x02, 0x00, 0x00, 0x00, // Gyro Z: rest=512, cal_byte=0
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

static const uint8_t s_report_ef[64] = {
    0x00, 0xef, 0x04, 0x00, 0x07, 0x03, 0x01, 0xb0, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x6b, 0x02, 0x68, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

static const uint8_t s_report_f8[64] = {
    0x00, 0x01, 0x00, 0x00, 0x07, 0x03, 0x01, 0xb0, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x6b, 0x02, 0x68, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

static const uint8_t s_report_f7[64] = {
    0x01, 0x04, 0xc4, 0x02, 0xd6, 0x01, 0xee, 0xff, 0x14, 0x13, 0x01,
    0x02, 0xc4, 0x01, 0xd6, 0x00, 0x00, 0x02, 0x02, 0x02, 0x00, 0x03,
    0x00, 0x00, 0x02, 0x00, 0x00, 0x02, 0x62, 0x01, 0x02, 0x01, 0x5e,
    0x00, 0x32, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static ds3_input_state_t s_local_input = {
    .buttons = 0, .lx = 0x80, .ly = 0x80, .rx = 0x80, .ry = 0x80, .l2_analog = 0, .r2_analog = 0,
    .accel_x = DS3_IMU_NEUTRAL, .accel_y = DS3_IMU_NEUTRAL, .accel_z = DS3_IMU_Z_FLAT, .gyro_z = DS3_IMU_NEUTRAL,
};
static ds3_input_state_t s_web_input = {
    .buttons = 0, .lx = 0x80, .ly = 0x80, .rx = 0x80, .ry = 0x80, .l2_analog = 0, .r2_analog = 0,
    .accel_x = DS3_IMU_NEUTRAL, .accel_y = DS3_IMU_NEUTRAL, .accel_z = DS3_IMU_Z_FLAT, .gyro_z = DS3_IMU_NEUTRAL,
};
static uint64_t s_web_last_us = 0;
#define WEB_INPUT_TIMEOUT_US 500000ULL
static ds3_host_status_t s_status = { .battery_pct = 100, .battery_charging = false };
static uint64_t s_rumble_small_until_us = 0;
static uint64_t s_rumble_large_until_us = 0;
static TaskHandle_t s_tx_task = NULL;
static ds3_usb_mode_t s_usb_mode = DS3_USB_MODE_PS3;

static uint8_t s_ds3_mac[6] = { 0x00, 0x1B, 0xDC, 0x4F, 0x55, 0x80 };
static uint8_t s_master_mac[6] = { 0 };
static bool    s_have_master = false;
static uint8_t s_byte6_ef = 0xb0;

// TinyUSB HID descriptor callback
uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    return s_ds3_hid_report_desc;
}

// Reproduce exact wire bytes for Sixaxis GET_REPORT(Feature).
// TinyUSB writes report_id at buffer[-1] before calling tud_hid_get_report_cb when report_id != 0.
static uint16_t emit_feature(uint8_t *buf, uint16_t reqlen, const uint8_t arr[64])
{
    if (reqlen < 2) {
        return 0;
    }
    buf[-1] = arr[0];
    uint16_t n = 63;
    if (n > reqlen) {
        n = reqlen;
    }
    memcpy(buf, arr + 1, n);
    return n;
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id,
                               hid_report_type_t report_type,
                               uint8_t *buffer, uint16_t reqlen)
{
    (void)instance;
    if (report_type != HID_REPORT_TYPE_FEATURE || !buffer || reqlen == 0) {
        return 0;
    }

    uint8_t r[64];
    switch (report_id) {
    case 0x01:
        return emit_feature(buffer, reqlen, s_report_01);

    case 0xF2:
        portENTER_CRITICAL(&s_lock);
        s_status.host_enabled = true;
        s_status.rx_outputs++;
        portEXIT_CRITICAL(&s_lock);
        memcpy(r, s_report_f2, 64);
        memcpy(r + 4, s_ds3_mac, 6);
        return emit_feature(buffer, reqlen, r);

    case 0xF5:
        memcpy(r, s_report_f5, 64);
        if (s_have_master) {
            memcpy(r + 2, s_master_mac, 6);
        }
        return emit_feature(buffer, reqlen, r);

    case 0xEF:
        if (s_byte6_ef == 0xA0) {
            memcpy(r, s_report_ef_a0, 64);
        } else {
            memcpy(r, s_report_ef, 64);
            r[7] = s_byte6_ef;
        }
        return emit_feature(buffer, reqlen, r);

    case 0xF8:
        if (s_byte6_ef == 0xA0) {
            memcpy(r, s_report_ef_a0, 64);
            r[0] = 0x00; r[1] = 0x01; r[2] = 0x00; r[3] = 0x00;
        } else {
            memcpy(r, s_report_f8, 64);
            r[7] = s_byte6_ef;
        }
        return emit_feature(buffer, reqlen, r);

    case 0xF7:
        return emit_feature(buffer, reqlen, s_report_f7);

    default:
        return 0;
    }
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id,
                           hid_report_type_t report_type,
                           uint8_t const *buffer, uint16_t bufsize)
{
    (void)instance;
    if (!buffer || bufsize == 0) {
        return;
    }

    if (report_type == HID_REPORT_TYPE_FEATURE) {
        if (report_id == 0xEF && bufsize >= 7) {
            s_byte6_ef = buffer[6];
        } else if (report_id == 0xF5 && bufsize >= 8) {
            memcpy(s_master_mac, buffer + 2, 6);
            s_have_master = true;
        } else if (report_id == 0xF4) {
            portENTER_CRITICAL(&s_lock);
            s_status.host_enabled = true;
            portEXIT_CRITICAL(&s_lock);
        }
        portENTER_CRITICAL(&s_lock);
        s_status.rx_outputs++;
        portEXIT_CRITICAL(&s_lock);
        return;
    }

    if (report_type != HID_REPORT_TYPE_OUTPUT) {
        return;
    }

    // Normalize output report 0x01 payload (after report ID byte)
    const uint8_t *p = NULL;
    uint16_t pn = 0;
    if (report_id == 0) {
        if (buffer[0] != 0x01) return;
        p = buffer + 1;
        pn = bufsize - 1;
    } else if (report_id == 0x01) {
        if (buffer[0] == 0x01 && bufsize >= 49) {
            p = buffer + 1;
            pn = bufsize - 1;
        } else {
            p = buffer;
            pn = bufsize;
        }
    } else {
        return;
    }

    uint64_t now_us = (uint64_t)esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    s_status.rx_outputs++;
    if (pn >= 5) {
        // DS3 Output Report 0x01: p[1]=right_dur, p[2]=right_on, p[3]=left_dur, p[4]=left_force
        uint8_t r_dur = p[1], r_pwr = p[2];
        uint8_t l_dur = p[3], l_pwr = p[4];
        if (r_dur == 0 || r_pwr == 0) {
            s_status.rumble_small = 0;
            s_rumble_small_until_us = 0;
        } else {
            s_status.rumble_small = 255;
            s_rumble_small_until_us = (r_dur == 0xFF) ? UINT64_MAX : (now_us + (uint64_t)r_dur * 20000ULL);
        }
        if (l_dur == 0 || l_pwr == 0) {
            s_status.rumble_large = 0;
            s_rumble_large_until_us = 0;
        } else {
            s_status.rumble_large = l_pwr;
            s_rumble_large_until_us = (l_dur == 0xFF) ? UINT64_MAX : (now_us + (uint64_t)l_dur * 20000ULL);
        }
    }
    if (pn >= 10) {
        // DS3 LED bitmask at p[9]: 0x02=P1, 0x04=P2, 0x08=P3, 0x10=P4
        s_status.player_leds = (p[9] >> 1) & 0x0F;
    }
    portEXIT_CRITICAL(&s_lock);
    ds3_usb_notify_host_change();
}

void tud_mount_cb(void)
{
    portENTER_CRITICAL(&s_lock);
    s_status.usb_mounted = true;
    s_status.usb_suspended = false;
    portEXIT_CRITICAL(&s_lock);
    ds3_usb_notify_host_change();
    ESP_LOGI(TAG, "USB mounted");
}

void tud_umount_cb(void)
{
    portENTER_CRITICAL(&s_lock);
    s_status.usb_mounted = false;
    s_status.usb_suspended = false;
    s_status.host_enabled = false;
    s_status.player_leds = 0;
    s_status.rumble_small = 0;
    s_status.rumble_large = 0;
    s_rumble_small_until_us = 0;
    s_rumble_large_until_us = 0;
    portEXIT_CRITICAL(&s_lock);
    x360_usb_clear_rumble();
    ds3_usb_notify_host_change();
    ESP_LOGI(TAG, "USB unmounted");
}

void tud_suspend_cb(bool remote_wakeup_en)
{
    (void)remote_wakeup_en;
    portENTER_CRITICAL(&s_lock);
    s_status.usb_suspended = true;
    s_status.rumble_small = 0;
    s_status.rumble_large = 0;
    s_rumble_small_until_us = 0;
    s_rumble_large_until_us = 0;
    portEXIT_CRITICAL(&s_lock);
    x360_usb_clear_rumble();
    ds3_usb_notify_host_change();
}

void tud_resume_cb(void)
{
    portENTER_CRITICAL(&s_lock);
    s_status.usb_suspended = false;
    portEXIT_CRITICAL(&s_lock);
}

static void build_ds3_payload(const ds3_input_state_t *in, uint8_t out[48])
{
    memset(out, 0, 48);

    const uint32_t b = in->buttons;

    // out[0] = reserved (must be 0x00)
    out[1] = (uint8_t)(b & 0xFF);           // Select, L3, R3, Start, Up, Right, Down, Left
    out[2] = (uint8_t)((b >> 8) & 0xFF);    // L2, R2, L1, R1, Triangle, Circle, Cross, Square
    out[3] = (uint8_t)((b >> 16) & 0x01);   // PS Button

    // Analog sticks (0x80 center)
    out[5] = in->lx;
    out[6] = in->ly;
    out[7] = in->rx;
    out[8] = in->ry;

    // 12 pressure-sensitive analog button bytes (0x00 or 0xFF)
    out[13] = (b & DS3_BTN_UP)       ? 0xFF : 0x00;
    out[14] = (b & DS3_BTN_RIGHT)    ? 0xFF : 0x00;
    out[15] = (b & DS3_BTN_DOWN)     ? 0xFF : 0x00;
    out[16] = (b & DS3_BTN_LEFT)     ? 0xFF : 0x00;
    out[17] = in->l2_analog ? in->l2_analog : ((b & DS3_BTN_L2) ? 0xFF : 0x00);
    out[18] = in->r2_analog ? in->r2_analog : ((b & DS3_BTN_R2) ? 0xFF : 0x00);
    out[19] = (b & DS3_BTN_L1)       ? 0xFF : 0x00;
    out[20] = (b & DS3_BTN_R1)       ? 0xFF : 0x00;
    out[21] = (b & DS3_BTN_TRIANGLE) ? 0xFF : 0x00;
    out[22] = (b & DS3_BTN_CIRCLE)   ? 0xFF : 0x00;
    out[23] = (b & DS3_BTN_CROSS)    ? 0xFF : 0x00;
    out[24] = (b & DS3_BTN_SQUARE)   ? 0xFF : 0x00;

    // Genuine wired DS3 power, live Cardputer battery, and rumble/link state
    uint8_t batt_pct;
    bool batt_chg;
    bool rumb_on;
    portENTER_CRITICAL(&s_lock);
    batt_pct = s_status.battery_pct;
    batt_chg = s_status.battery_charging;
    rumb_on  = (s_status.rumble_large > 0 || s_status.rumble_small > 0);
    portEXIT_CRITICAL(&s_lock);

    out[28] = 0x02; // USB cable plugged in
    if (batt_chg && batt_pct < 98) {
        out[29] = 0xEE; // Charging over USB (PS3 XMB shows charging animation)
    } else if (batt_pct >= 98) {
        out[29] = 0xEF; // Fully charged on USB
    } else if (batt_pct <= 10) {
        out[29] = 0x01; // Critical / dying
    } else if (batt_pct <= 30) {
        out[29] = 0x02; // Low (1 bar)
    } else if (batt_pct <= 60) {
        out[29] = 0x03; // Medium (2 bars)
    } else if (batt_pct <= 85) {
        out[29] = 0x04; // High (3 bars)
    } else {
        out[29] = 0x05; // Full (3 bars)
    }
    out[30] = rumb_on ? 0x12 : 0x10; // Wired USB + live rumble active flag

    // Sixaxis IMU (10-bit BIG-ENDIAN, 0..1023, neutral = 512 = 0x0200)
    // Wire offsets 41-48 (payload[40..47]): AccelX, AccelY, AccelZ, GyroZ (yaw)
    uint16_t ax = in->accel_x & 0x03FFu;
    uint16_t ay = in->accel_y & 0x03FFu;
    uint16_t az = in->accel_z & 0x03FFu;
    uint16_t gz = in->gyro_z  & 0x03FFu;
    out[40] = (uint8_t)(ax >> 8); out[41] = (uint8_t)(ax & 0xFF); // Accel X
    out[42] = (uint8_t)(ay >> 8); out[43] = (uint8_t)(ay & 0xFF); // Accel Y
    out[44] = (uint8_t)(az >> 8); out[45] = (uint8_t)(az & 0xFF); // Accel Z
    out[46] = (uint8_t)(gz >> 8); out[47] = (uint8_t)(gz & 0xFF); // Gyro Z (yaw)
}

static void compute_effective_locked(ds3_input_state_t *out)
{
    uint64_t now = (uint64_t)esp_timer_get_time();
    bool web_ok = (s_web_last_us != 0) && ((now - s_web_last_us) < WEB_INPUT_TIMEOUT_US);
    if (!web_ok) {
        *out = s_local_input;
        return;
    }
    out->buttons   = s_local_input.buttons | s_web_input.buttons;
    out->lx        = (s_local_input.lx != 0x80) ? s_local_input.lx : s_web_input.lx;
    out->ly        = (s_local_input.ly != 0x80) ? s_local_input.ly : s_web_input.ly;
    out->rx        = (s_local_input.rx != 0x80) ? s_local_input.rx : s_web_input.rx;
    out->ry        = (s_local_input.ry != 0x80) ? s_local_input.ry : s_web_input.ry;
    out->l2_analog = (s_local_input.l2_analog > s_web_input.l2_analog) ? s_local_input.l2_analog : s_web_input.l2_analog;
    out->r2_analog = (s_local_input.r2_analog > s_web_input.r2_analog) ? s_local_input.r2_analog : s_web_input.r2_analog;
    out->accel_x   = s_web_input.accel_x;
    out->accel_y   = s_web_input.accel_y;
    out->accel_z   = s_web_input.accel_z;
    out->gyro_z    = s_web_input.gyro_z;
}

static void ds3_usb_tx_task(void *arg)
{
    (void)arg;
    uint8_t payload[48];
    uint8_t last_pushed[4] = { 0xFF, 0xFF, 0xFF, 0xFF };

    while (1) {
        // Wake immediately on new input, or send 250 Hz keepalive every 4 ms
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(4));

        // Auto-expire timed DS3 rumble motors when duration elapses
        uint64_t now_us = (uint64_t)esp_timer_get_time();
        portENTER_CRITICAL(&s_lock);
        if (s_status.rumble_small > 0 && s_rumble_small_until_us != UINT64_MAX && now_us >= s_rumble_small_until_us) {
            s_status.rumble_small = 0;
            s_rumble_small_until_us = 0;
        }
        if (s_status.rumble_large > 0 && s_rumble_large_until_us != UINT64_MAX && now_us >= s_rumble_large_until_us) {
            s_status.rumble_large = 0;
            s_rumble_large_until_us = 0;
        }
        portEXIT_CRITICAL(&s_lock);

        // Push 0x44 status frame immediately to WS client when USB, LEDs, or rumble change
        ds3_host_status_t cur_hs;
        ds3_usb_get_host_status(&cur_hs);
        uint8_t cur_sig[4] = {
            (uint8_t)((cur_hs.usb_mounted && !cur_hs.usb_suspended) ? 1 : 0),
            cur_hs.player_leds,
            cur_hs.rumble_large,
            cur_hs.rumble_small,
        };
        if (memcmp(cur_sig, last_pushed, sizeof(cur_sig)) != 0) {
            // Only advance last_pushed if both WS and UDP pushes were queued/sent;
            // otherwise retry on the next 4 ms tick so fast ramps & stops never drop.
            bool ws_ok = ds3_web_notify_status();
            bool udp_ok = ds3_udp_notify_status();
            if (ws_ok && udp_ok) {
                memcpy(last_pushed, cur_sig, sizeof(cur_sig));
            }
        }

        if (!tud_mounted() || tud_suspended()) {
            continue;
        }

        bool ready = (s_usb_mode == DS3_USB_MODE_XBOX360) ? x360_usb_ready() : tud_hid_ready();
        if (!ready) {
            vTaskDelay(pdMS_TO_TICKS(1));
            ready = (s_usb_mode == DS3_USB_MODE_XBOX360) ? x360_usb_ready() : tud_hid_ready();
            if (!ready) {
                continue;
            }
        }

        ds3_input_state_t snap;
        portENTER_CRITICAL(&s_lock);
        compute_effective_locked(&snap);
        portEXIT_CRITICAL(&s_lock);

        bool sent = false;
        if (s_usb_mode == DS3_USB_MODE_XBOX360) {
            sent = x360_usb_send_report(&snap);
        } else {
            build_ds3_payload(&snap, payload);
            sent = tud_hid_report(0x01, payload, sizeof(payload));
        }
        if (sent) {
            portENTER_CRITICAL(&s_lock);
            s_status.tx_reports++;
            portEXIT_CRITICAL(&s_lock);
        }
    }
}

static ds3_usb_mode_t load_usb_mode(void)
{
    nvs_handle_t h;
    uint8_t val = 0;
    if (nvs_open("usb_cfg", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "mode", &val);
        nvs_close(h);
    }
    return (val == (uint8_t)DS3_USB_MODE_XBOX360) ? DS3_USB_MODE_XBOX360 : DS3_USB_MODE_PS3;
}

static void reboot_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
}

ds3_usb_mode_t ds3_usb_get_mode(void)
{
    return s_usb_mode;
}

void ds3_usb_switch_mode_and_reboot(ds3_usb_mode_t new_mode)
{
    nvs_handle_t h;
    if (nvs_open("usb_cfg", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "mode", (uint8_t)new_mode);
        nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGI(TAG, "Switching USB mode -> %s, rebooting...",
             new_mode == DS3_USB_MODE_XBOX360 ? "Xbox 360" : "PS3");
    xTaskCreate(reboot_task, "mode_rst", 2048, NULL, 5, NULL);
}

void ds3_usb_init(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    s_usb_mode = load_usb_mode();

    tinyusb_config_t tusb_cfg = {0};
    if (s_usb_mode == DS3_USB_MODE_XBOX360) {
        x360_usb_prepare();
        x360_usb_fill_config(&tusb_cfg);
    } else {
        // Derive unique last 3 bytes of virtual DS3 BT MAC from chip eFuse MAC
        uint8_t base_mac[6] = {0};
        if (esp_efuse_mac_get_default(base_mac) == ESP_OK) {
            s_ds3_mac[3] = base_mac[3];
            s_ds3_mac[4] = base_mac[4];
            s_ds3_mac[5] = base_mac[5];
        }
        tusb_cfg.device_descriptor       = &s_ds3_device_desc;
        tusb_cfg.string_descriptor       = s_ds3_string_desc;
        tusb_cfg.string_descriptor_count = sizeof(s_ds3_string_desc) / sizeof(s_ds3_string_desc[0]);
        tusb_cfg.external_phy            = false;
#if (TUD_OPT_HIGH_SPEED)
        tusb_cfg.fs_configuration_descriptor = s_ds3_config_desc;
        tusb_cfg.hs_configuration_descriptor = s_ds3_config_desc;
        tusb_cfg.qualifier_descriptor        = NULL;
#else
        tusb_cfg.configuration_descriptor    = s_ds3_config_desc;
#endif
    }

    ESP_ERROR_CHECK(tinyusb_driver_install(&tusb_cfg));
    // Pin USB HID TX task to Core 1 alongside TinyUSB (isolated from Wi-Fi/lwIP on Core 0)
    xTaskCreatePinnedToCore(ds3_usb_tx_task, "ds3_usb_tx", 4096, NULL, 7, &s_tx_task, 1);
    ESP_LOGI(TAG, "USB initialized in %s mode",
             s_usb_mode == DS3_USB_MODE_XBOX360 ? "Xbox 360 (045E:028E + XSM3)" : "PS3 DS3 (054C:0268)");
}

void ds3_usb_set_local_input(const ds3_input_state_t *state)
{
    if (!state) return;
    bool changed = false;
    portENTER_CRITICAL(&s_lock);
    if (memcmp(&s_local_input, state, sizeof(s_local_input)) != 0) {
        s_local_input = *state;
        changed = true;
    }
    portEXIT_CRITICAL(&s_lock);
    if (changed && s_tx_task) {
        xTaskNotifyGive(s_tx_task);
    }
}

void ds3_usb_set_web_input(const ds3_input_state_t *state)
{
    if (!state) return;
    uint64_t now = (uint64_t)esp_timer_get_time();
    bool changed = false;
    portENTER_CRITICAL(&s_lock);
    if (memcmp(&s_web_input, state, sizeof(s_web_input)) != 0) {
        s_web_input = *state;
        changed = true;
    }
    s_web_last_us = now;
    portEXIT_CRITICAL(&s_lock);
    if (changed && s_tx_task) {
        xTaskNotifyGive(s_tx_task);
    }
}

void ds3_usb_clear_web_input(void)
{
    portENTER_CRITICAL(&s_lock);
    memset(&s_web_input, 0, sizeof(s_web_input));
    s_web_input.lx = s_web_input.ly = s_web_input.rx = s_web_input.ry = 0x80;
    s_web_input.accel_x = s_web_input.accel_y = s_web_input.gyro_z = DS3_IMU_NEUTRAL;
    s_web_input.accel_z = DS3_IMU_Z_FLAT;
    s_web_last_us = 0;
    portEXIT_CRITICAL(&s_lock);
    if (s_tx_task) {
        xTaskNotifyGive(s_tx_task);
    }
}

void ds3_usb_get_effective_input(ds3_input_state_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_lock);
    compute_effective_locked(out);
    portEXIT_CRITICAL(&s_lock);
}

bool ds3_usb_is_web_active(void)
{
    uint64_t now = (uint64_t)esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    bool active = (s_web_last_us != 0) && ((now - s_web_last_us) < WEB_INPUT_TIMEOUT_US);
    portEXIT_CRITICAL(&s_lock);
    return active;
}

void ds3_usb_get_host_status(ds3_host_status_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_lock);
    *out = s_status;
    portEXIT_CRITICAL(&s_lock);
    out->usb_mounted   = tud_mounted();
    out->usb_suspended = tud_suspended();
    if (s_usb_mode == DS3_USB_MODE_XBOX360) {
        out->player_leds  = x360_usb_get_leds();
        out->rumble_small = x360_usb_get_rumble_small();
        out->rumble_large = x360_usb_get_rumble_large();
        out->host_enabled = x360_usb_is_authenticated();
    }
}

void ds3_usb_set_battery(int pct, bool charging)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    portENTER_CRITICAL(&s_lock);
    s_status.battery_pct = (uint8_t)pct;
    s_status.battery_charging = charging;
    portEXIT_CRITICAL(&s_lock);
}

void ds3_usb_notify_host_change(void)
{
    if (s_tx_task) {
        xTaskNotifyGive(s_tx_task);
    }
}

bool ds3_usb_is_connected(void)
{
    return tud_mounted() && !tud_suspended();
}
