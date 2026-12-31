/*
 * Cardputer-ADV TCA8418 Keyboard Matrix + G0 Button -> DualShock 3 Mapper
 *
 * Tracks full 4x14 matrix state simultaneously (true multi-key rollover)
 * by draining all queued TCA8418 FIFO events every tick.
 */

#include "ds3_input.h"
#include "ds3_usb.h"
#include "ds3_wifi.h"
#include "hal_config.h"
#include "Adafruit_TCA8418.h"

#include <M5Unified.hpp>
#include "driver/gpio.h"
#include "esp_log.h"
#include <string.h>

static const char *TAG = "ds3_input";

static Adafruit_TCA8418 s_tca;
static bool s_tca_ok = false;
static volatile bool s_irq_flag = false;

static bool s_key_down[4][14] = {{false}};
static ds3_wasd_mode_t s_wasd_mode = WASD_MODE_DPAD;
static bool s_help_open = false;
static ds3_input_state_t s_cur_state = {
    0, 0x80, 0x80, 0x80, 0x80, 0, 0,
    DS3_IMU_NEUTRAL, DS3_IMU_NEUTRAL, DS3_IMU_NEUTRAL, DS3_IMU_NEUTRAL
};

static void IRAM_ATTR kbd_isr_handler(void *arg)
{
    (void)arg;
    s_irq_flag = true;
}

static void decode_tca_event(uint8_t raw, bool &pressed, uint8_t &row, uint8_t &col)
{
    pressed = (raw & 0x80) != 0;
    uint8_t code = (raw & 0x7F);
    if (code > 0) code--;
    uint8_t r_raw = code / 10;
    uint8_t c_raw = code % 10;

    // Cardputer-ADV physical matrix remap (matches M5Stack HAL)
    col = r_raw * 2 + (c_raw > 3 ? 1 : 0);
    row = (c_raw + 4) % 4;
}

void ds3_input_init(void)
{
    if (!s_tca.begin()) {
        ESP_LOGE(TAG, "TCA8418 init failed!");
        return;
    }
    s_tca.matrix(7, 8);
    s_tca.flush();

    gpio_config_t io_conf = {};
    io_conf.intr_type    = GPIO_INTR_ANYEDGE;
    io_conf.mode         = GPIO_MODE_INPUT;
    io_conf.pin_bit_mask = (1ULL << HAL_PIN_KEYBOARD_INT);
    io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io_conf.pull_up_en   = GPIO_PULLUP_DISABLE;
    gpio_config(&io_conf);

    esp_err_t err = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "gpio_install_isr_service: %d", err);
    }
    gpio_isr_handler_add((gpio_num_t)HAL_PIN_KEYBOARD_INT, kbd_isr_handler, NULL);
    s_tca.enableInterrupts();
    s_tca_ok = true;
    ESP_LOGI(TAG, "TCA8418 keyboard matrix initialized");
}

static inline bool k(uint8_t r, uint8_t c)
{
    return s_key_down[r][c];
}

void ds3_input_update(void)
{
    M5.update();

    if (s_tca_ok && (s_irq_flag || s_tca.available() > 0)) {
        // Drain all queued FIFO events for accurate simultaneous key tracking
        int guard = 32;
        while (s_tca.available() > 0 && guard-- > 0) {
            uint8_t ev = s_tca.getEvent();
            if (ev == 0) break;

            bool pressed = false;
            uint8_t row = 0, col = 0;
            decode_tca_event(ev, pressed, row, col);
            if (row >= 4 || col >= 14) continue;

            bool prev = s_key_down[row][col];
            s_key_down[row][col] = pressed;

            // Rising-edge mode toggles
            if (pressed && !prev) {
                // Tab (1, 0): toggle WASD between D-Pad and Left Stick
                if (row == 1 && col == 0) {
                    s_wasd_mode = (s_wasd_mode == WASD_MODE_DPAD)
                                  ? WASD_MODE_LSTICK
                                  : WASD_MODE_DPAD;
                }
                // Fn (2, 0) + H (2, 7): toggle keymap help overlay
                if (row == 2 && col == 7 && s_key_down[2][0]) {
                    s_help_open = !s_help_open;
                }
                // Fn (2, 0) + W (1, 2): open Wi-Fi Setup AP
                if (row == 1 && col == 2 && s_key_down[2][0]) {
                    ds3_wifi_start_setup_ap();
                }
                // Fn (2, 0) + M (3, 9): toggle PS3 <-> Xbox 360 USB mode & reboot
                if (row == 3 && col == 9 && s_key_down[2][0]) {
                    ds3_usb_mode_t next = (ds3_usb_get_mode() == DS3_USB_MODE_PS3)
                                          ? DS3_USB_MODE_XBOX360
                                          : DS3_USB_MODE_PS3;
                    ds3_usb_switch_mode_and_reboot(next);
                }
            }
        }

        s_tca.writeRegister8(TCA8418_REG_INT_STAT, 1);
        int intstat = s_tca.readRegister8(TCA8418_REG_INT_STAT);
        if ((intstat & 0x01) == 0) {
            s_irq_flag = false;
        }
    }

    // Build DualShock 3 state from live key matrix + G0 (BtnA)
    ds3_input_state_t st = {
        .buttons = 0,
        .lx = 0x80,
        .ly = 0x80,
        .rx = 0x80,
        .ry = 0x80,
        .l2_analog = 0,
        .r2_analog = 0,
        .accel_x = DS3_IMU_NEUTRAL,
        .accel_y = DS3_IMU_NEUTRAL,
        .accel_z = DS3_IMU_NEUTRAL,
        .gyro_z  = DS3_IMU_NEUTRAL,
    };

    bool fn_held = k(2, 0);

    // WASD -> D-Pad or Left Stick
    bool w = k(1, 2);
    bool a = k(2, 2);
    bool s = k(2, 3);
    bool d = k(2, 4);

    if (s_wasd_mode == WASD_MODE_DPAD) {
        if (w) st.buttons |= DS3_BTN_UP;
        if (a) st.buttons |= DS3_BTN_LEFT;
        if (s) st.buttons |= DS3_BTN_DOWN;
        if (d) st.buttons |= DS3_BTN_RIGHT;
    } else {
        if (a && !d)      st.lx = 0x00;
        else if (d && !a) st.lx = 0xFF;
        if (w && !s)      st.ly = 0x00;
        else if (s && !w) st.ly = 0xFF;
    }

    // Right Stick: ; (2,11)=Up, , (3,10)=Left, . (3,11)=Down, / (3,12)=Right
    bool r_up = k(2, 11);
    bool r_lt = k(3, 10);
    bool r_dn = k(3, 11);
    bool r_rt = k(3, 12);
    if (r_lt && !r_rt)      st.rx = 0x00;
    else if (r_rt && !r_lt) st.rx = 0xFF;
    if (r_up && !r_dn)      st.ry = 0x00;
    else if (r_dn && !r_up) st.ry = 0xFF;

    // Face buttons: I (1,8)=Triangle, L (2,10)=Circle, K (2,9)=Cross, J (2,8)=Square
    // Plus Enter (2,13)=Cross, Del (0,13)=Circle for effortless XMB navigation
    if (k(1, 8))             st.buttons |= DS3_BTN_TRIANGLE;
    if (k(2, 10) || k(0,13)) st.buttons |= DS3_BTN_CIRCLE;
    if (k(2, 9)  || k(2,13)) st.buttons |= DS3_BTN_CROSS;
    if (k(2, 8))             st.buttons |= DS3_BTN_SQUARE;

    // Shoulders & Triggers: Q (1,1)=L1, 1 (0,1)=L2, O (1,9)=R1, P (1,10)=R2
    if (k(1, 1))  st.buttons |= DS3_BTN_L1;
    if (k(0, 1))  { st.buttons |= DS3_BTN_L2; st.l2_analog = 0xFF; }
    if (k(1, 9))  st.buttons |= DS3_BTN_R1;
    if (k(1, 10)) { st.buttons |= DS3_BTN_R2; st.r2_analog = 0xFF; }

    // Stick clicks: Z (3,3)=L3, M (3,9)=R3
    if (k(3, 3))  st.buttons |= DS3_BTN_L3;
    if (k(3, 9))  st.buttons |= DS3_BTN_R3;

    // System buttons: V (3,6) or - (0,11) = SELECT, B (3,7) or = (0,12) = START
    if (k(3, 6) || k(0, 11)) st.buttons |= DS3_BTN_SELECT;
    if (k(3, 7) || k(0, 12)) st.buttons |= DS3_BTN_START;

    // PS Button: Space (3,13), ` (0,0), or Stamp-S3 physical G0 (BtnA)
    if (!fn_held && (k(3, 13) || k(0, 0) || M5.BtnA.isPressed())) {
        st.buttons |= DS3_BTN_PS;
    }

    s_cur_state = st;
    ds3_usb_set_local_input(&st);
}

void ds3_input_get_state(ds3_input_state_t *out)
{
    if (out) *out = s_cur_state;
}

ds3_wasd_mode_t ds3_input_get_wasd_mode(void)
{
    return s_wasd_mode;
}

bool ds3_input_is_help_open(void)
{
    return s_help_open;
}
