/*
 * PocketPad-ADV Low-Latency UDP Fast-Path (Port 5050)
 *
 * Eliminates TCP head-of-line blocking on congested 2.4 GHz Wi-Fi:
 * a dropped wireless frame costs 4 ms (one skipped packet) instead of
 * a 200-300 ms TCP retransmission stall.
 *
 * Binary frames (client -> Cardputer-ADV):
 *   0x54 (12 or 20 B): Sequenced controller + optional Sixaxis IMU frame
 *       [0]      = 0x54
 *       [1..2]   = uint16 LE sequence number (stale out-of-order frames dropped)
 *       [3..5]   = 17-bit DS3 button bitmask (LE)
 *       [6..9]   = lx, ly, rx, ry (0..255, center 128)
 *       [10..11] = l2, r2 analog triggers (0..255)
 *       [12..19] = optional 4x uint16 LE 10-bit IMU (accel_x, accel_y, accel_z, gyro_z)
 *   0x53 (10 or 18 B): Unsequenced controller frame (same layout as /ws)
 *   0x50 (1 or 5 B):   Ping (optional 4-byte token echoed in 0x44 reply for exact RTT)
 *   0x55 (1 B):        Clean client disconnect (immediately releases sticks/buttons)
 *
 * Binary frames (Cardputer-ADV -> client):
 *   0x44 (5 or 9 B):   [0]=0x44, [1]=usb_ok, [2]=player_leds, [3]=rumble_large, [4]=rumble_small
 *                      [5..8]=optional 4-byte ping token echo
 */

#include "ds3_udp.h"
#include "ds3_state.h"
#include "ds3_usb.h"

#include <string.h>
#include <errno.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"

static const char *TAG = "ds3_udp";

#define UDP_PEER_TIMEOUT_US   3000000ULL  // 3 seconds
#define UDP_SEQ_RESET_US       500000ULL  // 500 ms idle resets sequence tracker
#define UDP_WMM_VO_TOS         0xC0       // DSCP CS6 -> WMM Voice (AC_VO)

static portMUX_TYPE s_peer_lock = portMUX_INITIALIZER_UNLOCKED;
static int s_sock = -1;
static struct sockaddr_in s_peer = {0};
static bool s_peer_valid = false;
static uint64_t s_peer_last_us = 0;
static uint64_t s_last_push_us = 0;

static bool s_have_seq = false;
static uint16_t s_last_seq = 0;

static void record_peer(const struct sockaddr_in *from, uint64_t now_us)
{
    portENTER_CRITICAL(&s_peer_lock);
    bool same = s_peer_valid &&
                s_peer.sin_addr.s_addr == from->sin_addr.s_addr &&
                s_peer.sin_port == from->sin_port;
    if (!same || (now_us - s_peer_last_us) > UDP_SEQ_RESET_US) {
        s_have_seq = false;
    }
    s_peer = *from;
    s_peer_valid = true;
    s_peer_last_us = now_us;
    portEXIT_CRITICAL(&s_peer_lock);
}

static void ds3_udp_rx_task(void *arg)
{
    (void)arg;
    uint8_t buf[64];

    while (1) {
        struct sockaddr_in from = {0};
        socklen_t from_len = sizeof(from);
        int len = recvfrom(s_sock, buf, sizeof(buf), 0, (struct sockaddr *)&from, &from_len);
        if (len <= 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        uint64_t now_us = (uint64_t)esp_timer_get_time();
        uint8_t op = buf[0];

        if (op == 0x54 && len >= 12) {
            record_peer(&from, now_us);
            uint16_t seq = (uint16_t)buf[1] | ((uint16_t)buf[2] << 8);
            if (s_have_seq && (int16_t)(seq - s_last_seq) <= 0) {
                // Stale or duplicate out-of-order UDP packet — drop
                continue;
            }
            s_last_seq = seq;
            s_have_seq = true;

            ds3_input_state_t st = {
                .buttons   = (uint32_t)buf[3] | ((uint32_t)buf[4] << 8) | (((uint32_t)buf[5] & 0x01u) << 16),
                .lx        = buf[6],
                .ly        = buf[7],
                .rx        = buf[8],
                .ry        = buf[9],
                .l2_analog = buf[10],
                .r2_analog = buf[11],
                .accel_x   = DS3_IMU_NEUTRAL,
                .accel_y   = DS3_IMU_NEUTRAL,
                .accel_z   = DS3_IMU_Z_FLAT,
                .gyro_z    = DS3_IMU_NEUTRAL,
            };
            if (len >= 20) {
                st.accel_x = (uint16_t)(((uint16_t)buf[12] | ((uint16_t)buf[13] << 8)) & 0x03FFu);
                st.accel_y = (uint16_t)(((uint16_t)buf[14] | ((uint16_t)buf[15] << 8)) & 0x03FFu);
                st.accel_z = (uint16_t)(((uint16_t)buf[16] | ((uint16_t)buf[17] << 8)) & 0x03FFu);
                st.gyro_z  = (uint16_t)(((uint16_t)buf[18] | ((uint16_t)buf[19] << 8)) & 0x03FFu);
            }
            ds3_usb_set_web_input(&st);
        } else if (op == 0x53 && len >= 10) {
            record_peer(&from, now_us);
            ds3_input_state_t st = {
                .buttons   = (uint32_t)buf[1] | ((uint32_t)buf[2] << 8) | (((uint32_t)buf[3] & 0x01u) << 16),
                .lx        = buf[4],
                .ly        = buf[5],
                .rx        = buf[6],
                .ry        = buf[7],
                .l2_analog = buf[8],
                .r2_analog = buf[9],
                .accel_x   = DS3_IMU_NEUTRAL,
                .accel_y   = DS3_IMU_NEUTRAL,
                .accel_z   = DS3_IMU_Z_FLAT,
                .gyro_z    = DS3_IMU_NEUTRAL,
            };
            if (len >= 18) {
                st.accel_x = (uint16_t)(((uint16_t)buf[10] | ((uint16_t)buf[11] << 8)) & 0x03FFu);
                st.accel_y = (uint16_t)(((uint16_t)buf[12] | ((uint16_t)buf[13] << 8)) & 0x03FFu);
                st.accel_z = (uint16_t)(((uint16_t)buf[14] | ((uint16_t)buf[15] << 8)) & 0x03FFu);
                st.gyro_z  = (uint16_t)(((uint16_t)buf[16] | ((uint16_t)buf[17] << 8)) & 0x03FFu);
            }
            ds3_usb_set_web_input(&st);
        } else if (op == 0x50) {
            record_peer(&from, now_us);
            ds3_host_status_t hs;
            ds3_usb_get_host_status(&hs);
            uint8_t resp[9] = {
                0x44,
                (uint8_t)((hs.usb_mounted && !hs.usb_suspended) ? 1 : 0),
                hs.player_leds,
                hs.rumble_large,
                hs.rumble_small,
                0, 0, 0, 0,
            };
            size_t rlen = 5;
            if (len >= 5) {
                memcpy(resp + 5, buf + 1, 4);
                rlen = 9;
            }
            sendto(s_sock, resp, rlen, MSG_DONTWAIT, (const struct sockaddr *)&from, sizeof(from));
        } else if (op == 0x55) {
            portENTER_CRITICAL(&s_peer_lock);
            s_peer_valid = false;
            s_have_seq = false;
            portEXIT_CRITICAL(&s_peer_lock);
            ds3_usb_clear_web_input();
        }
    }
}

void ds3_udp_init(void)
{
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGE(TAG, "Failed to create UDP socket (errno=%d)", errno);
        return;
    }

    int reuse = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    int tos = UDP_WMM_VO_TOS;
    setsockopt(sock, IPPROTO_IP, IP_TOS, &tos, sizeof(tos));

    int rcvbuf = 8192;
    setsockopt(sock, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(DS3_UDP_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(sock, (const struct sockaddr *)&addr, sizeof(addr)) < 0) {
        ESP_LOGE(TAG, "Failed to bind UDP :%d (errno=%d)", DS3_UDP_PORT, errno);
        close(sock);
        return;
    }

    s_sock = sock;
    // Pin to Core 0 (network plane) above httpd (8) so incoming UDP frames never wait on HTTP
    xTaskCreatePinnedToCore(ds3_udp_rx_task, "ds3_udp_rx", 4096, NULL, 9, NULL, 0);
    ESP_LOGI(TAG, "UDP fast-path listening on port %d (IP_TOS=0x%02X WMM VO)", DS3_UDP_PORT, UDP_WMM_VO_TOS);
}

bool ds3_udp_notify_status(void)
{
    if (s_sock < 0) {
        return true;
    }
    uint64_t now_us = (uint64_t)esp_timer_get_time();

    struct sockaddr_in peer;
    bool active = false;
    portENTER_CRITICAL(&s_peer_lock);
    if (s_peer_valid && (now_us - s_peer_last_us) < UDP_PEER_TIMEOUT_US) {
        peer = s_peer;
        active = true;
    }
    portEXIT_CRITICAL(&s_peer_lock);

    if (!active) {
        return true; // No active UDP peer; nothing to retry
    }

    ds3_host_status_t hs;
    ds3_usb_get_host_status(&hs);
    bool is_stop = (hs.rumble_large == 0 && hs.rumble_small == 0);
    if (!is_stop && (now_us - s_last_push_us) < 16000ULL) {
        return false; // Rate-limited (~60 Hz); caller retries next tick
    }
    s_last_push_us = now_us;

    uint8_t resp[5] = {
        0x44,
        (uint8_t)((hs.usb_mounted && !hs.usb_suspended) ? 1 : 0),
        hs.player_leds,
        hs.rumble_large,
        hs.rumble_small,
    };
    sendto(s_sock, resp, sizeof(resp), MSG_DONTWAIT, (const struct sockaddr *)&peer, sizeof(peer));
    return true;
}

int ds3_udp_client_count(void)
{
    uint64_t now_us = (uint64_t)esp_timer_get_time();
    portENTER_CRITICAL(&s_peer_lock);
    bool active = s_peer_valid && (now_us - s_peer_last_us) < UDP_PEER_TIMEOUT_US;
    portEXIT_CRITICAL(&s_peer_lock);
    return active ? 1 : 0;
}
