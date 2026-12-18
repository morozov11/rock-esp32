// Relay stream I/O helpers: backpressure-tolerant socket sends, WAV header
// construction and media-clock PCM pacing (split out of rock_source.c).

#include "relay_source_internal.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <errno.h>
#include <string.h>
#include <sys/socket.h>

static const char *TAG = "rock_relay";

bool relay_send_all(int sock, const void *buf, size_t len)
{
    const uint8_t *data = buf;
    bool backpressure_logged = false;
    uint32_t retries = 0;
    while (len > 0) {
        int sent = send(sock, data, len, 0);
        if (sent > 0) {
            data += sent;
            len -= (size_t)sent;
            retries = 0;
            continue;
        }

        // A Chromecast may briefly apply TCP backpressure while it starts the
        // decoder. Treat a timed-out send as transient, just like the desktop
        // relay, rather than tearing down a healthy live stream.
        if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK
                || errno == ETIMEDOUT || errno == EINTR)) {
            if (!backpressure_logged) {
                ESP_LOGW(TAG, "Relay socket backpressure while sending %u bytes: errno %d",
                    (unsigned)len, errno);
                backpressure_logged = true;
            }
            if (relay_stopped()) {
                return false;
            }
            if (++retries > 10) {
                ESP_LOGW(TAG, "Relay socket send timed out after %u retries", (unsigned)retries);
                return false;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        ESP_LOGW(TAG, "Relay socket send failed: errno %d", errno);
        return false;
    }
    return true;
}

bool relay_send_audio(
    int sock,
    const uint8_t *data,
    size_t len,
    size_t *total_bytes,
    size_t *last_log_bytes
)
{
    // Whole-chunk sends only: 1 KB pieces meant ~200 send() calls per second
    // of audio, and that SDIO/Wi-Fi TX flood starved the C6's RX path - the
    // Chromecast's ACKs and window updates got dropped and the stream died in
    // a zero-window deadlock.  Big writes let lwip segment at full MSS.
    while (len > 0) {
        if (!relay_send_all(sock, data, len)) {
            return false;
        }
        *total_bytes += len;
        if (*total_bytes - *last_log_bytes >= RELAY_PROGRESS_BYTES) {
            *last_log_bytes = *total_bytes;
            ESP_LOGI(TAG, "Relay streamed %u bytes to Chromecast", (unsigned)*total_bytes);
        }
        break;
    }
    return true;
}

// Emit decoded PCM on the media clock (rockcast fanout::pace_pcm_chunk):
// decode-and-burst fills the ring, drops the oldest audio and bursts sockets.
bool relay_pace_before_push(uint64_t pushed, size_t chunk_len, int64_t start_us)
{
    while (true) {
        int64_t allowed = (int64_t)(RELAY_PREFILL_BYTES + RELAY_PACE_BANK_BYTES)
            + (esp_timer_get_time() - start_us) * (int64_t)RELAY_PCM_BYTES_PER_SEC / 1000000;
        int64_t overshoot = (int64_t)(pushed + chunk_len) - allowed;
        if (overshoot <= 0) {
            return true;
        }
        if (relay_stopped()) {
            return false;
        }
        int64_t sleep_us = overshoot * 1000000 / (int64_t)RELAY_PCM_BYTES_PER_SEC;
        if (sleep_us > RELAY_PACE_SLICE_MS * 1000) {
            sleep_us = RELAY_PACE_SLICE_MS * 1000;
        }
        vTaskDelay(pdMS_TO_TICKS((unsigned)((sleep_us + 999) / 1000)));
    }
}

static void put_le16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
}

static void put_le32(uint8_t *dst, uint32_t value)
{
    put_le16(dst, (uint16_t)value);
    put_le16(dst + 2, (uint16_t)(value >> 16));
}

void relay_make_wav_header(uint8_t header[44])
{
    memset(header, 0, 44);
    memcpy(header, "RIFF", 4);
    put_le32(header + 4, UINT32_MAX);
    memcpy(header + 8, "WAVEfmt ", 8);
    put_le32(header + 16, 16);
    put_le16(header + 20, 1);
    put_le16(header + 22, 2);
    put_le32(header + 24, 48000);
    put_le32(header + 28, 48000 * 2 * 2);
    put_le16(header + 32, 2 * 2);
    put_le16(header + 34, 16);
    memcpy(header + 36, "data", 4);
    put_le32(header + 40, UINT32_MAX);
}
