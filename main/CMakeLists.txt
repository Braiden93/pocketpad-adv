idf_component_register(
    SRCS
        "main.cpp"
        "ds3_usb.c"
        "x360_usb.c"
        "ds3_input.cpp"
        "ds3_ui.cpp"
        "ds3_wifi.c"
        "ds3_web.c"
        "ds3_udp.c"
        "hal/adafruit_tca8418/Adafruit_TCA8418.cpp"
        "../components/libxsm3/xsm3.c"
        "../components/libxsm3/usbdsec.c"
        "../components/libxsm3/excrypt_des.c"
        "../components/libxsm3/excrypt_parve.c"
    INCLUDE_DIRS
        "."
        "hal"
        "hal/adafruit_tca8418"
        "../components/libxsm3"
    REQUIRES
        M5Unified
        M5GFX
        mooncake_log
        esp_tinyusb
        driver
        esp_timer
        esp_wifi
        esp_netif
        esp_event
        esp_http_server
        nvs_flash
        mbedtls
)

# Wrap esp_tinyusb's string callback so Xbox 360's 178-byte XSM3 string (index 4) isn't truncated to 31 chars
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=tud_descriptor_string_cb")
