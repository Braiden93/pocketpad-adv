#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Digital button bitmasks matching genuine Sony DualShock 3 / Sixaxis input report
// Byte 2 (payload[1])
#define DS3_BTN_SELECT    (1u << 0)
#define DS3_BTN_L3        (1u << 1)
#define DS3_BTN_R3        (1u << 2)
#define DS3_BTN_START     (1u << 3)
#define DS3_BTN_UP        (1u << 4)
#define DS3_BTN_RIGHT     (1u << 5)
#define DS3_BTN_DOWN      (1u << 6)
#define DS3_BTN_LEFT      (1u << 7)

// Byte 3 (payload[2]) — shifted by 8 in buttons bitfield
#define DS3_BTN_L2        (1u << 8)
#define DS3_BTN_R2        (1u << 9)
#define DS3_BTN_L1        (1u << 10)
#define DS3_BTN_R1        (1u << 11)
#define DS3_BTN_TRIANGLE  (1u << 12)
#define DS3_BTN_CIRCLE    (1u << 13)
#define DS3_BTN_CROSS     (1u << 14)
#define DS3_BTN_SQUARE    (1u << 15)

// Byte 4 (payload[3]) — shifted by 16 in buttons bitfield
#define DS3_BTN_PS        (1u << 16)

#define DS3_IMU_NEUTRAL   512u
#define DS3_IMU_Z_FLAT    399u  // Resting -1g on Z when flat face-up (512 - 113)

typedef struct {
    uint32_t buttons;      // DS3_BTN_* bitmask (all 17 buttons)
    uint8_t  lx;           // 0x00=left, 0x80=center, 0xFF=right
    uint8_t  ly;           // 0x00=up,   0x80=center, 0xFF=down
    uint8_t  rx;           // 0x00=left, 0x80=center, 0xFF=right
    uint8_t  ry;           // 0x00=up,   0x80=center, 0xFF=down
    uint8_t  l2_analog;    // 0x00..0xFF (analog trigger pressure)
    uint8_t  r2_analog;    // 0x00..0xFF (analog trigger pressure)
    uint16_t accel_x;      // 10-bit Sixaxis Accel X (0..1023, neutral=512, 113/g)
    uint16_t accel_y;      // 10-bit Sixaxis Accel Y (0..1023, neutral=512, 113/g)
    uint16_t accel_z;      // 10-bit Sixaxis Accel Z (0..1023, neutral=512, 113/g)
    uint16_t gyro_z;       // 10-bit Sixaxis Gyro Yaw (0..1023, neutral=512, ~1.37/dps)
} ds3_input_state_t;

typedef struct {
    bool     usb_mounted;
    bool     usb_suspended;
    bool     host_enabled;     // Set when host sends GET 0xF2 or SET 0xF4
    uint8_t  player_leds;      // Bits 0..3 = P1..P4 (decoded from Output 0x01)
    uint8_t  rumble_small;     // Right / weak motor (0..255)
    uint8_t  rumble_large;     // Left / strong motor (0..255)
    uint8_t  battery_pct;      // Cardputer-ADV battery percentage (0..100)
    bool     battery_charging; // Cardputer-ADV charging state
    uint32_t tx_reports;       // Sent HID reports counter
    uint32_t rx_outputs;       // Received host output/feature reports counter
} ds3_host_status_t;

typedef enum {
    DS3_USB_MODE_PS3 = 0,
    DS3_USB_MODE_XBOX360 = 1,
} ds3_usb_mode_t;

typedef enum {
    WASD_MODE_DPAD = 0,
    WASD_MODE_LSTICK = 1,
} ds3_wasd_mode_t;

typedef enum {
    DS3_WIFI_INIT = 0,
    DS3_WIFI_AP_SETUP,
    DS3_WIFI_STA_CONNECTING,
    DS3_WIFI_STA_CONNECTED,
} ds3_wifi_state_t;

typedef struct {
    ds3_wifi_state_t state;
    char             ip[16];
    char             ssid[33];
    int              ws_clients;
    bool             web_active;
} ds3_net_status_t;

#ifdef __cplusplus
}
#endif
