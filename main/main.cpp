/*
 * Cardputer-SixAxis — Genuine Sony DualShock 3 / Sixaxis USB Emulator
 * Hardware: M5Stack Cardputer-ADV (ESP32-S3 + TCA8418 Keyboard + ST7789 LCD)
 */

#include <M5Unified.hpp>
#include <M5GFX.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "ds3_usb.h"
#include "ds3_input.h"
#include "ds3_ui.h"
#include "ds3_wifi.h"
#include "ds3_web.h"
#include "ds3_udp.h"

static const char *TAG = "pocketpad_adv";

// Pin local keyboard (I2C) + LCD (SPI) loop to Core 1 so Core 0 is 100% dedicated to Wi-Fi/lwIP/UDP/WS
static void ui_input_task(void *arg)
{
    (void)arg;
    ds3_ui_render(true);
    while (1) {
        ds3_input_update();
        ds3_ui_render(false);
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

extern "C" void app_main(void)
{
    ESP_LOGI(TAG, "=== PocketPad-ADV (PS3 DS3 / Xbox 360) ===");

    auto cfg = M5.config();
    M5.begin(cfg);
    // Newer M5GFX boots Cardputer-ADV in landscape (rotation 0); older M5GFX needed rotation 1
    if (M5.Display.width() < M5.Display.height()) {
        M5.Display.setRotation(1);
    }
    M5.Display.setBrightness(120);
    M5.Display.fillScreen(TFT_BLACK);

    ds3_ui_init();
    ds3_usb_init();
    ds3_input_init();
    ds3_wifi_init();
    ds3_web_init();
    ds3_udp_init();

    // Priority 2 on Core 1 (below TinyUSB prio 6 & USB TX prio 7)
    xTaskCreatePinnedToCore(ui_input_task, "ui_input", 6144, NULL, 2, NULL, 1);
}
