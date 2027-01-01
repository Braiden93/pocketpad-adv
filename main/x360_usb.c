/*
 * Genuine Wired Xbox 360 Controller (045E:028E) USB Driver + Retail XSM3 Auth
 *
 * Uses TinyUSB custom vendor class driver (usbd_app_driver_get_cb) and
 * InvoxiPlayGames/libxsm3 (LGPL v2.1) for full retail Xbox 360 authentication.
 *
 * Interfaces (153-byte verbatim Xbox 360 configuration descriptor):
 *   IF 0: FF/5D/01 — Control (EP 0x81 IN 20B gamepad, EP 0x02 OUT LED/rumble)
 *   IF 1: FF/5D/03 — Audio (claimed in descriptor; endpoints not opened on S3)
 *   IF 2: FF/5D/02 — Plugin (claimed in descriptor; endpoints not opened on S3)
 *   IF 3: FF/FD/13 — XSM3 Security (EP0 vendor control 0x81/0x82/0x83/0x84/0x86/0x87)
 */

#include "x360_usb.h"
#include "ds3_usb.h"
#include "xsm3.h"

#include <string.h>
#include <stdio.h>
#include "esp_log.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "device/usbd_pvt.h"
#include "mbedtls/sha1.h"

// Hardware-accelerated SHA-1 replacement for libxsm3's ExCryptSha
void ExCryptSha(const uint8_t *input1, uint32_t input1_size, uint8_t *output)
{
    mbedtls_sha1(input1, input1_size, output);
}

static const char *TAG = "x360_usb";

#define X360_EP_IN   0x81
#define X360_EP_OUT  0x02

// ---- Verbatim 153-byte Xbox 360 Wired Controller Configuration Descriptor ----
static const uint8_t s_x360_config_desc[153] = {
    // Configuration descriptor (9 bytes): total 153, 4 interfaces, 500 mA
    0x09, 0x02, 153, 0x00, 0x04, 0x01, 0x00, 0xA0, 0xFA,

    // Interface 0: Gamepad Control (FF/5D/01) + 17B vendor desc + EP 0x81 IN + EP 0x02 OUT
    0x09, 0x04, 0x00, 0x00, 0x02, 0xFF, 0x5D, 0x01, 0x00,
    0x11, 0x21, 0x00, 0x01, 0x01, 0x25, 0x81, 0x14, 0x00, 0x00, 0x00, 0x00, 0x13, 0x02, 0x08, 0x00, 0x00,
    0x07, 0x05, 0x81, 0x03, 0x20, 0x00, 0x01,
    0x07, 0x05, 0x02, 0x03, 0x20, 0x00, 0x08,

    // Interface 1: Audio (FF/5D/03) + 27B vendor desc + 4 endpoints
    0x09, 0x04, 0x01, 0x00, 0x04, 0xFF, 0x5D, 0x03, 0x00,
    0x1B, 0x21, 0x00, 0x01, 0x01, 0x01, 0x83, 0x40, 0x01, 0x04, 0x20, 0x16, 0x85, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x16, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x07, 0x05, 0x83, 0x03, 0x20, 0x00, 0x02,
    0x07, 0x05, 0x04, 0x03, 0x20, 0x00, 0x04,
    0x07, 0x05, 0x85, 0x03, 0x20, 0x00, 0x40,
    0x07, 0x05, 0x06, 0x03, 0x20, 0x00, 0x10,

    // Interface 2: Plugin (FF/5D/02) + 9B vendor desc + 1 endpoint
    0x09, 0x04, 0x02, 0x00, 0x01, 0xFF, 0x5D, 0x02, 0x00,
    0x09, 0x21, 0x00, 0x01, 0x01, 0x22, 0x86, 0x03, 0x00,
    0x07, 0x05, 0x86, 0x03, 0x20, 0x00, 0x10,

    // Interface 3: XSM3 Security (FF/FD/13, string index 4) + 6B vendor desc
    0x09, 0x04, 0x03, 0x00, 0x00, 0xFF, 0xFD, 0x13, 0x04,
    0x06, 0x41, 0x00, 0x01, 0x01, 0x03,
};

static const tusb_desc_device_t s_x360_device_desc = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = 0xFF,
    .bDeviceSubClass    = 0xFF,
    .bDeviceProtocol    = 0xFF,
    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor           = 0x045E, // Microsoft Corp.
    .idProduct          = 0x028E, // Xbox 360 Controller
    .bcdDevice          = 0x0114,
    .iManufacturer      = 0x01,
    .iProduct           = 0x02,
    .iSerialNumber      = 0x03,
    .bNumConfigurations = 0x01,
};

static char s_serial_str[13] = "07A1B2C3D4E5";

static const char *s_x360_string_desc[] = {
    (const char[]){ 0x09, 0x04 },     // 0: English
    "Microsoft Corporation",          // 1: Manufacturer
    "Controller",                     // 2: Product
    s_serial_str,                     // 3: Serial
    "Xbox Security Method 3",         // 4: Replaced with full 178B UTF-16LE descriptor by linker wrap
};

// Full 178-byte UTF-16LE Xbox Security Method 3 string descriptor (index 4)
// "Xbox Security Method 3, Version 1.00, © 2005 Microsoft Corporation. All rights reserved." (88 chars)
static uint16_t s_xsm3_str_desc[89];

static void init_xsm3_string_desc(void)
{
    static const char *pre  = "Xbox Security Method 3, Version 1.00, ";
    static const char *post = " 2005 Microsoft Corporation. All rights reserved.";
    size_t idx = 1;
    for (const char *p = pre; *p; p++)  s_xsm3_str_desc[idx++] = (uint8_t)*p;
    s_xsm3_str_desc[idx++] = 0x00A9; // ©
    for (const char *p = post; *p; p++) s_xsm3_str_desc[idx++] = (uint8_t)*p;
    s_xsm3_str_desc[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (idx * 2));
}

// Linker wrap around esp_tinyusb's tud_descriptor_string_cb to bypass its 32-char truncation
extern uint16_t const *__real_tud_descriptor_string_cb(uint8_t index, uint16_t langid);
uint16_t const *__wrap_tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    if (ds3_usb_get_mode() == DS3_USB_MODE_XBOX360 && index == 4) {
        return s_xsm3_str_desc;
    }
    return __real_tud_descriptor_string_cb(index, langid);
}

// ---- XSM3 Retail Authentication State Machine (async worker on Core 0) ----
typedef enum {
    AUTH_IDLE = 0,
    AUTH_RECEIVE_INIT,
    AUTH_PENDING_INIT,
    AUTH_WORKING_INIT,
    AUTH_INIT_READY,
    AUTH_RECEIVE_VERIFY,
    AUTH_PENDING_VERIFY,
    AUTH_WORKING_VERIFY,
    AUTH_VERIFY_READY,
    AUTH_FAILED,
} xsm3_auth_state_t;

static portMUX_TYPE s_auth_lock = portMUX_INITIALIZER_UNLOCKED;
static volatile xsm3_auth_state_t s_auth_state = AUTH_IDLE;
static volatile uint32_t s_auth_gen = 0;
static volatile bool s_auth_done = false;
static uint8_t s_id_data[29];
static uint8_t s_challenge[34];
static uint8_t s_response[46];
static uint8_t s_response_len = 0;
static TaskHandle_t s_auth_task = NULL;

CFG_TUD_MEM_ALIGN static uint8_t s_ctrl_buf[48];

static void auth_reset_locked(void)
{
    s_auth_gen++;
    s_auth_state = AUTH_IDLE;
    s_response_len = 0;
    memset(s_response, 0, sizeof(s_response));
}

static void x360_auth_worker_task(void *arg)
{
    (void)arg;
    uint8_t ch[34];
    uint32_t crypto_gen = 0;
    bool initialized = false;

    while (1) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);

        portENTER_CRITICAL(&s_auth_lock);
        xsm3_auth_state_t st = s_auth_state;
        if (st != AUTH_PENDING_INIT && st != AUTH_PENDING_VERIFY) {
            portEXIT_CRITICAL(&s_auth_lock);
            continue;
        }
        uint32_t gen = s_auth_gen;
        memcpy(ch, s_challenge, sizeof(ch));
        s_auth_state = (st == AUTH_PENDING_INIT) ? AUTH_WORKING_INIT : AUTH_WORKING_VERIFY;
        portEXIT_CRITICAL(&s_auth_lock);

        bool ok = false;
        if (st == AUTH_PENDING_INIT) {
            xsm3_initialise_state();
            xsm3_set_identification_data(s_id_data);
            xsm3_do_challenge_init(ch);
            initialized = true;
            crypto_gen = gen;
            ok = true;
        } else if (initialized && crypto_gen == gen) {
            xsm3_do_challenge_verify(ch);
            ok = true;
        }

        portENTER_CRITICAL(&s_auth_lock);
        if (gen == s_auth_gen) {
            if (ok) {
                s_response_len = (st == AUTH_PENDING_INIT) ? 46 : 22;
                memcpy(s_response, xsm3_challenge_response, s_response_len);
                s_auth_state = (st == AUTH_PENDING_INIT) ? AUTH_INIT_READY : AUTH_VERIFY_READY;
                if (st == AUTH_PENDING_VERIFY) {
                    s_auth_done = true;
                }
            } else {
                s_response_len = 0;
                s_auth_state = AUTH_FAILED;
            }
        }
        portEXIT_CRITICAL(&s_auth_lock);
    }
}

static bool handle_xsm3_control(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request)
{
    uint8_t type = request->bmRequestType & 0x7F;
    bool is_auth_target = (type == 0x41 && (request->wIndex == 3 || request->wIndex == 0x0103)) ||
                          (type == 0x40 && request->wIndex == 0);
    if (!is_auth_target) {
        return false;
    }

    bool is_in = (request->bmRequestType & 0x80) != 0;
    uint8_t cmd = request->bRequest;

    // 0x84 OUT keepalive (0-length)
    if (!is_in && cmd == 0x84) {
        if (request->wLength != 0) return false;
        if (stage == CONTROL_STAGE_SETUP) {
            return tud_control_xfer(rhport, request, s_ctrl_buf, 0);
        }
        return true;
    }

    if (is_in) {
        if (cmd != 0x81 && cmd != 0x83 && cmd != 0x84 && cmd != 0x86) return false;
        if (stage != CONTROL_STAGE_SETUP) return true;

        uint16_t len = 0;
        portENTER_CRITICAL(&s_auth_lock);
        switch (cmd) {
        case 0x81:
            auth_reset_locked();
            memcpy(s_ctrl_buf, s_id_data, sizeof(s_id_data));
            len = sizeof(s_id_data);
            break;
        case 0x83:
            if (s_auth_state != AUTH_INIT_READY && s_auth_state != AUTH_VERIFY_READY) {
                portEXIT_CRITICAL(&s_auth_lock);
                return false;
            }
            len = s_response_len;
            memcpy(s_ctrl_buf, s_response, len);
            break;
        case 0x86:
            if (s_auth_state == AUTH_FAILED) {
                portEXIT_CRITICAL(&s_auth_lock);
                return false;
            }
            s_ctrl_buf[0] = (s_auth_state == AUTH_INIT_READY || s_auth_state == AUTH_VERIFY_READY) ? 2 : 1;
            s_ctrl_buf[1] = 0;
            len = 2;
            break;
        case 0x84:
            len = 0;
            break;
        }
        portEXIT_CRITICAL(&s_auth_lock);
        return tud_control_xfer(rhport, request, s_ctrl_buf, len);
    }

    // OUT challenges: 0x82 (34 bytes init) or 0x87 (22 bytes verify)
    bool is_init = (cmd == 0x82);
    if ((!is_init && cmd != 0x87) || request->wLength != (is_init ? 34 : 22)) {
        return false;
    }

    if (stage == CONTROL_STAGE_SETUP) {
        portENTER_CRITICAL(&s_auth_lock);
        if (!is_init && s_auth_state != AUTH_INIT_READY && s_auth_state != AUTH_VERIFY_READY) {
            portEXIT_CRITICAL(&s_auth_lock);
            return false;
        }
        if (is_init) {
            auth_reset_locked();
        }
        s_auth_state = is_init ? AUTH_RECEIVE_INIT : AUTH_RECEIVE_VERIFY;
        s_response_len = 0;
        memset(s_ctrl_buf, 0, sizeof(s_ctrl_buf));
        portEXIT_CRITICAL(&s_auth_lock);
        return tud_control_xfer(rhport, request, s_ctrl_buf, request->wLength);
    }

    if (stage == CONTROL_STAGE_DATA) {
        portENTER_CRITICAL(&s_auth_lock);
        if (s_auth_state != (is_init ? AUTH_RECEIVE_INIT : AUTH_RECEIVE_VERIFY)) {
            portEXIT_CRITICAL(&s_auth_lock);
            return false;
        }
        memcpy(s_challenge, s_ctrl_buf, request->wLength);
        s_auth_state = is_init ? AUTH_PENDING_INIT : AUTH_PENDING_VERIFY;
        portEXIT_CRITICAL(&s_auth_lock);
        if (s_auth_task) {
            xTaskNotifyGive(s_auth_task);
        }
    }
    return true;
}

// Also catch device-recipient vendor control transfers (bmRequestType = 0x40 / 0xC0)
bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request)
{
    if (ds3_usb_get_mode() != DS3_USB_MODE_XBOX360) {
        return false;
    }
    return handle_xsm3_control(rhport, stage, request);
}

// ---- TinyUSB Custom Class Driver for Xbox 360 Vendor Interfaces ----
static uint8_t s_rhport = 0;
static bool    s_ep_opened = false;
static volatile uint8_t s_leds = 0;
static volatile uint8_t s_rumble_small = 0;
static volatile uint8_t s_rumble_large = 0;

CFG_TUD_MEM_ALIGN static uint8_t s_ep_in_buf[32];
CFG_TUD_MEM_ALIGN static uint8_t s_ep_out_buf[32];

static void x360_drv_init(void) {}

static bool x360_drv_deinit(void)
{
    s_ep_opened = false;
    return true;
}

static void x360_drv_reset(uint8_t rhport)
{
    (void)rhport;
    s_ep_opened = false;
    s_leds = 0;
    s_rumble_small = 0;
    s_rumble_large = 0;
    s_auth_done = false;
    portENTER_CRITICAL(&s_auth_lock);
    auth_reset_locked();
    portEXIT_CRITICAL(&s_auth_lock);
}

static uint16_t x360_drv_open(uint8_t rhport, tusb_desc_interface_t const *itf_desc, uint16_t max_len)
{
    if (ds3_usb_get_mode() != DS3_USB_MODE_XBOX360) {
        return 0;
    }
    if (itf_desc->bInterfaceClass != 0xFF) {
        return 0;
    }

    s_rhport = rhport;
    uint16_t drv_len = itf_desc->bLength;
    uint8_t const *p = tu_desc_next(itf_desc);
    uint8_t const *end = ((uint8_t const *)itf_desc) + max_len;

    // Walk all class-specific (0x21 / 0x41) and endpoint (0x05) descriptors for this interface
    while (p < end && tu_desc_type(p) != TUSB_DESC_INTERFACE) {
        if (tu_desc_type(p) == TUSB_DESC_ENDPOINT && itf_desc->bInterfaceNumber == 0) {
            tusb_desc_endpoint_t const *ep = (tusb_desc_endpoint_t const *)p;
            if (usbd_edpt_open(rhport, ep)) {
                if (ep->bEndpointAddress == X360_EP_OUT) {
                    usbd_edpt_xfer(rhport, X360_EP_OUT, s_ep_out_buf, sizeof(s_ep_out_buf), false);
                }
            }
        }
        drv_len += tu_desc_len(p);
        p = tu_desc_next(p);
    }

    if (itf_desc->bInterfaceNumber == 0) {
        s_ep_opened = true;
    }
    return drv_len;
}

static bool x360_drv_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request)
{
    return handle_xsm3_control(rhport, stage, request);
}

static bool x360_drv_xfer_cb(uint8_t rhport, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes)
{
    if (ep_addr == X360_EP_OUT && result == XFER_RESULT_SUCCESS) {
        bool changed = false;
        if (xferred_bytes >= 6 && s_ep_out_buf[0] == 0x00 && s_ep_out_buf[1] == 0x08) {
            // Rumble packet: [0]=0x00, [1]=0x08, [2]=0x00, [3]=large, [4]=small
            uint8_t large = s_ep_out_buf[3];
            uint8_t small = s_ep_out_buf[4];
            if (large != s_rumble_large || small != s_rumble_small) {
                s_rumble_large = large;
                s_rumble_small = small;
                changed = true;
            }
        } else if (xferred_bytes >= 3 && s_ep_out_buf[0] == 0x01 && s_ep_out_buf[1] == 0x03) {
            // LED Ring command: 0x02/0x06=P1, 0x03/0x07=P2, 0x04/0x08=P3, 0x05/0x09=P4
            uint8_t led = s_ep_out_buf[2];
            uint8_t mapped = s_leds;
            switch (led) {
            case 0x02: case 0x06: mapped = 0x01; break;
            case 0x03: case 0x07: mapped = 0x02; break;
            case 0x04: case 0x08: mapped = 0x04; break;
            case 0x05: case 0x09: mapped = 0x08; break;
            case 0x00:            mapped = 0x00; break;
            default: break;
            }
            if (mapped != s_leds) {
                s_leds = mapped;
                changed = true;
            }
        }
        // Always re-arm OUT endpoint even on short/unknown packets
        usbd_edpt_xfer(rhport, X360_EP_OUT, s_ep_out_buf, sizeof(s_ep_out_buf), false);
        if (changed) {
            ds3_usb_notify_host_change();
        }
    }
    return true;
}

static const usbd_class_driver_t s_x360_driver = {
#if CFG_TUSB_DEBUG >= 2
    .name             = "XINPUT",
#endif
    .init             = x360_drv_init,
    .deinit           = x360_drv_deinit,
    .reset            = x360_drv_reset,
    .open             = x360_drv_open,
    .control_xfer_cb  = x360_drv_control_xfer_cb,
    .xfer_cb          = x360_drv_xfer_cb,
    .sof              = NULL,
};

usbd_class_driver_t const *usbd_app_driver_get_cb(uint8_t *driver_count)
{
    if (ds3_usb_get_mode() == DS3_USB_MODE_XBOX360) {
        *driver_count = 1;
        return &s_x360_driver;
    }
    *driver_count = 0;
    return NULL;
}

void x360_usb_prepare(void)
{
    init_xsm3_string_desc();

    // Generate deterministic 12-char hex serial from ESP32-S3 eFuse MAC
    uint8_t mac[6] = {0};
    if (esp_efuse_mac_get_default(mac) == ESP_OK) {
        snprintf(s_serial_str, sizeof(s_serial_str), "%02X%02X%02X%02X%02X%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }

    memcpy(s_id_data, xsm3_id_data_ms_controller, sizeof(s_id_data));
    memcpy(s_id_data + 5, s_serial_str, 12);
    uint8_t xor_sum = 0;
    for (int i = 5; i < 28; i++) xor_sum ^= s_id_data[i];
    s_id_data[28] = xor_sum;

    xsm3_initialise_state();
    xsm3_set_identification_data(s_id_data);

    if (!s_auth_task) {
        xTaskCreatePinnedToCore(x360_auth_worker_task, "x360_auth", 4096, NULL, 4, &s_auth_task, 0);
    }
    ESP_LOGI(TAG, "Xbox 360 XInput + libxsm3 prepared (serial=%s)", s_serial_str);
}

void x360_usb_fill_config(tinyusb_config_t *cfg)
{
    cfg->device_descriptor       = &s_x360_device_desc;
    cfg->string_descriptor       = s_x360_string_desc;
    cfg->string_descriptor_count = sizeof(s_x360_string_desc) / sizeof(s_x360_string_desc[0]);
    cfg->external_phy            = false;
#if (TUD_OPT_HIGH_SPEED)
    cfg->fs_configuration_descriptor = s_x360_config_desc;
    cfg->hs_configuration_descriptor = s_x360_config_desc;
    cfg->qualifier_descriptor        = NULL;
#else
    cfg->configuration_descriptor    = s_x360_config_desc;
#endif
}

bool x360_usb_ready(void)
{
    return s_ep_opened && tud_mounted() && !tud_suspended() && !usbd_edpt_busy(s_rhport, X360_EP_IN);
}

static int16_t u8_to_x360_axis(uint8_t v, bool invert)
{
    int32_t s = ((int32_t)v - 128) * 256;
    if (v == 255) s = 32767;
    if (v == 0)   s = -32768;
    if (invert) {
        s = (s == -32768) ? 32767 : -s;
    }
    return (int16_t)s;
}

bool x360_usb_send_report(const ds3_input_state_t *in)
{
    if (!in || !x360_usb_ready()) {
        return false;
    }

    const uint32_t b = in->buttons;
    uint8_t r[20] = {0};
    r[0] = 0x00;
    r[1] = 0x14;

    // r[2]: Up(0), Down(1), Left(2), Right(3), Start(4), Back(5), LS(6), RS(7)
    if (b & DS3_BTN_UP)     r[2] |= (1u << 0);
    if (b & DS3_BTN_DOWN)   r[2] |= (1u << 1);
    if (b & DS3_BTN_LEFT)   r[2] |= (1u << 2);
    if (b & DS3_BTN_RIGHT)  r[2] |= (1u << 3);
    if (b & DS3_BTN_START)  r[2] |= (1u << 4);
    if (b & DS3_BTN_SELECT) r[2] |= (1u << 5);
    if (b & DS3_BTN_L3)     r[2] |= (1u << 6);
    if (b & DS3_BTN_R3)     r[2] |= (1u << 7);

    // r[3]: LB(0), RB(1), Guide(2), (3 unused), A(4), B(5), X(6), Y(7)
    if (b & DS3_BTN_L1)       r[3] |= (1u << 0);
    if (b & DS3_BTN_R1)       r[3] |= (1u << 1);
    if (b & DS3_BTN_PS)       r[3] |= (1u << 2); // PS Button -> Xbox Guide Button
    if (b & DS3_BTN_CROSS)    r[3] |= (1u << 4); // Cross    -> A
    if (b & DS3_BTN_CIRCLE)   r[3] |= (1u << 5); // Circle   -> B
    if (b & DS3_BTN_SQUARE)   r[3] |= (1u << 6); // Square   -> X
    if (b & DS3_BTN_TRIANGLE) r[3] |= (1u << 7); // Triangle -> Y

    // Analog triggers
    r[4] = in->l2_analog ? in->l2_analog : ((b & DS3_BTN_L2) ? 0xFF : 0x00);
    r[5] = in->r2_analog ? in->r2_analog : ((b & DS3_BTN_R2) ? 0xFF : 0x00);

    // Analog sticks (16-bit signed LE; XInput Y axis is inverted vs DS3)
    int16_t lx = u8_to_x360_axis(in->lx, false);
    int16_t ly = u8_to_x360_axis(in->ly, true);
    int16_t rx = u8_to_x360_axis(in->rx, false);
    int16_t ry = u8_to_x360_axis(in->ry, true);
    memcpy(r + 6,  &lx, 2);
    memcpy(r + 8,  &ly, 2);
    memcpy(r + 10, &rx, 2);
    memcpy(r + 12, &ry, 2);

    memcpy(s_ep_in_buf, r, 20);
    return usbd_edpt_xfer(s_rhport, X360_EP_IN, s_ep_in_buf, 20, false);
}

uint8_t x360_usb_get_leds(void)          { return s_leds; }
uint8_t x360_usb_get_rumble_small(void)  { return s_rumble_small; }
uint8_t x360_usb_get_rumble_large(void)  { return s_rumble_large; }
void    x360_usb_clear_rumble(void)      { s_rumble_small = 0; s_rumble_large = 0; }
bool    x360_usb_is_authenticated(void)  { return s_auth_done; }
