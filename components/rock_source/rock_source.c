// Unified stream source, public ABI and source lifecycle: global state,
// start/stop, content-type/status accessors and the speaker tap pacing.
// Upstream, decode, ICY metadata, stream I/O and feeder live in the
// sibling relay_*.c modules; shared plumbing is relay_source_internal.h.

#include "rock_source.h"
#include "relay_source_internal.h"
#include "control_platform.h"

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "rock_relay";

char s_upstream_uri[512] = {0};
char s_upstream_bearer[600] = {0};
SemaphoreHandle_t s_config_lock = NULL;
atomic_bool s_relay_stop = false;
atomic_bool s_relay_running = false;
atomic_uint s_upstream_reconnects = 0;
bool s_passthrough = false;
char s_content_type[RELAY_CONTENT_TYPE_MAX] = "audio/mpeg";
rock_source_content_type_t s_content_enum = ROCK_SOURCE_CT_MPEG;
rock_source_pcm_tap_fn s_pcm_tap_fn = NULL;
void *s_pcm_tap_ctx = NULL;
esp_audio_dec_handle_t s_shadow_mp3_dec = NULL;
feeder_stats_t s_fstats = {0};
relay_upstream_t s_upstream = {0};
SemaphoreHandle_t s_source_started = NULL;
bool s_source_start_ok = false;
rock_ring_t s_ring = {0};
bool s_tap_joined = false;
uint64_t s_tap_pos = 0;
int64_t s_tap_budget_scaled = 0;
int64_t s_tap_last_refill_us = 0;

bool relay_stopped(void)
{
    return atomic_load(&s_relay_stop);
}

bool relay_is_running(void)
{
    return atomic_load(&s_relay_running);
}

bool relay_is_passthrough(void)
{
    return s_passthrough;
}

const char *relay_content_type(void)
{
    return s_content_type;
}

size_t relay_cushion_bytes(void)
{
    return s_passthrough ? RELAY_JOIN_CUSHION_BYTES_PASSTHROUGH : RELAY_JOIN_CUSHION_BYTES_PCM;
}

rock_ring_t *relay_ring(void)
{
    return &s_ring;
}

static void source_clear_config(void)
{
    xSemaphoreTake(s_config_lock, portMAX_DELAY);
    s_upstream_uri[0] = '\0';
    s_upstream_bearer[0] = '\0';
    xSemaphoreGive(s_config_lock);
}

static void source_reset_session(void)
{
    // A previous source cycle leaves the stop flag asserted; without this
    // reset the prefill loop below would bail out instantly at 0 bytes.
    atomic_store(&s_relay_stop, false);
    atomic_store(&s_upstream_reconnects, 0);
    s_tap_joined = false;
    s_tap_pos = 0;
    relay_meta_clear_title();
}

static bool source_set_config(const char *upstream_uri, const char *bearer)
{
    if (!s_config_lock) {
        s_config_lock = xSemaphoreCreateMutex();
        if (!s_config_lock) {
            return false;
        }
    }
    xSemaphoreTake(s_config_lock, portMAX_DELAY);
    strncpy(s_upstream_uri, upstream_uri, sizeof(s_upstream_uri) - 1);
    s_upstream_uri[sizeof(s_upstream_uri) - 1] = '\0';
    if (bearer && bearer[0]) {
        strncpy(s_upstream_bearer, bearer, sizeof(s_upstream_bearer) - 1);
        s_upstream_bearer[sizeof(s_upstream_bearer) - 1] = '\0';
    } else {
        s_upstream_bearer[0] = '\0';
    }
    xSemaphoreGive(s_config_lock);
    return true;
}

static bool source_setup_upstream(void)
{
    memset(&s_upstream, 0, sizeof(s_upstream));
    s_upstream.http_cfg = (esp_http_client_config_t){
        .url = s_upstream_uri,
        .timeout_ms = 25000,
        .disable_auto_redirect = false,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 4096,
        .buffer_size_tx = 1024,
        .event_handler = relay_on_upstream_http_event,
        .user_data = &s_upstream.headers,
        .save_client_session = true,
    };
    s_upstream.raw = heap_caps_malloc(RELAY_RAW_BUFFER_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_upstream.raw) {
        ESP_LOGE(TAG, "Failed to allocate source staging buffer");
        return false;
    }
    return true;
}

esp_err_t rock_source_start(const char *upstream_uri, const char *bearer)
{
    if (!upstream_uri || !upstream_uri[0]) {
        return ESP_ERR_INVALID_ARG;
    }

    if (atomic_load(&s_relay_running)) {
        rock_source_stop();
        if (atomic_load(&s_relay_running)) {
            return ESP_ERR_INVALID_STATE;
        }
    }

    source_reset_session();
    if (!source_set_config(upstream_uri, bearer)) {
        return ESP_ERR_NO_MEM;
    }

    if (!rock_ring_init(&s_ring)) {
        ESP_LOGE(TAG, "Failed to allocate source ring");
        source_clear_config();
        return ESP_ERR_NO_MEM;
    }

    if (!source_setup_upstream()) {
        goto fail;
    }

    relay_clients_reset();
    if (!s_source_started) {
        s_source_started = xSemaphoreCreateBinary();
        if (!s_source_started) {
            ESP_LOGE(TAG, "Failed to create source start signal");
            goto fail;
        }
    }
    s_source_start_ok = false;
    BaseType_t ret = xTaskCreatePinnedToCore(relay_task, "rock_relay", 12288, NULL, 5,
        NULL, 1);
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to spawn source feeder task");
        goto fail;
    }
    xSemaphoreTake(s_source_started, portMAX_DELAY);
    if (!s_source_start_ok) {
        goto fail_started;
    }

    ESP_LOGI(TAG, "Stream source started (%s)",
        s_passthrough ? "compressed passthrough" : "48 kHz stereo PCM");
    return ESP_OK;

fail:
    free(s_upstream.raw);
    s_upstream.raw = NULL;
fail_started:
    rock_ring_reset(&s_ring);
    source_clear_config();
    return ESP_FAIL;
}

esp_err_t rock_source_update_bearer(const char *bearer)
{
    if (!bearer || !bearer[0] || strpbrk(bearer, "\r\n")
        || strlen(bearer) >= sizeof(s_upstream_bearer)) {
        return ESP_ERR_INVALID_ARG;
    }
    // No source session has ever started: the stored bearer is dead config
    // that rock_source_start overwrites anyway, so there is nothing to refresh.
    // Treat this as a successful no-op, not an error for the caller to report.
    if (!s_config_lock) {
        return ESP_OK;
    }
    xSemaphoreTake(s_config_lock, portMAX_DELAY);
    strncpy(s_upstream_bearer, bearer, sizeof(s_upstream_bearer) - 1);
    s_upstream_bearer[sizeof(s_upstream_bearer) - 1] = '\0';
    xSemaphoreGive(s_config_lock);
    return ESP_OK;
}

bool rock_source_is_active(void)
{
    return atomic_load(&s_relay_running);
}

uint32_t rock_source_reconnect_count(void)
{
    return (uint32_t)atomic_load(&s_upstream_reconnects);
}

bool rock_source_is_pcm(void)
{
    return atomic_load(&s_relay_running) && !s_passthrough;
}

const char *rock_source_content_type(void)
{
    return s_content_type;
}

rock_source_content_type_t rock_source_content_type_enum(void)
{
    return s_content_enum;
}

int rock_source_content_type_copy(char *out, size_t cap)
{
    if (!out || cap == 0) {
        return -1;
    }
    // Snapshot under the config lock: the Rust session task may call this
    // while a new source session is rewriting the string.
    if (s_config_lock) {
        xSemaphoreTake(s_config_lock, portMAX_DELAY);
    }
    int n = snprintf(out, cap, "%s", s_content_type);
    if (s_config_lock) {
        xSemaphoreGive(s_config_lock);
    }
    return (n >= 0 && (size_t)n < cap) ? n : -1;
}

static void source_tap_join(void)
{
    if (s_tap_joined) {
        return;
    }
    s_tap_pos = rock_ring_join_position(&s_ring, relay_cushion_bytes());
    // Full burst credit at join: the initial cushion is readable
    // immediately so the PCM preroll fills without a pacing delay.
    s_tap_budget_scaled = (int64_t)RELAY_TAP_BURST_BYTES * RELAY_TAP_BUDGET_SCALE;
    s_tap_last_refill_us = esp_timer_get_time();
    s_tap_joined = true;
    ESP_LOGI(TAG, "Speaker tap joined the %s ring behind the live edge",
        s_passthrough ? "compressed" : "PCM");
}

// Speaker jitter buffer: rate-limit the tap to the media clock (token bucket
// at RELAY_PCM_BYTES_PER_SEC with a 1 s burst).  A greedy tap pins to the
// live edge, the cushion never regrows after a delivery dip and the DAC
// underruns within ~1.5 s of buffered PCM.  With pacing, upstream bursts
// bank playable audio in the ring and dips drain that bank smoothly.
static size_t source_tap_paced_cap(size_t cap)
{
    int64_t now_us = esp_timer_get_time();
    int64_t delta_us = now_us - s_tap_last_refill_us;
    if (delta_us < 0) {
        delta_us = 0;
    }
    // Credit above one burst is clamped below; bound the multiply so a long
    // pause (RX flow-control while the ring is full) cannot overflow on resume.
    const int64_t max_delta_us = 2 * 1000000;
    if (delta_us > max_delta_us) {
        delta_us = max_delta_us;
    }
    // Keep sub-byte credit in fixed point. Truncating bytes on every call
    // lost ~0.15% of realtime at the RX polling rate and slowly drained the
    // speaker PCM ring even when upstream delivered exactly realtime.
    s_tap_budget_scaled += delta_us * (int64_t)RELAY_PCM_BYTES_PER_SEC;
    const int64_t max_scaled = (int64_t)RELAY_TAP_BURST_BYTES * RELAY_TAP_BUDGET_SCALE;
    if (s_tap_budget_scaled > max_scaled) {
        s_tap_budget_scaled = max_scaled;
    }
    if (s_tap_budget_scaled < 0) {
        s_tap_budget_scaled = 0;
    }
    s_tap_last_refill_us = now_us;
    uint64_t budget_bytes = (uint64_t)(s_tap_budget_scaled / RELAY_TAP_BUDGET_SCALE);
    uint64_t ahead = s_ring.end - s_tap_pos;
    uint64_t paced = ahead < budget_bytes ? ahead : budget_bytes;
    // 48 kHz stereo 16-bit PCM: the grant must stay a whole-sample-frame
    // (4-byte) multiple or the player's PCM ring byte-shifts and the DAC
    // emits white noise until the stream restarts. Ring positions and
    // pushes are 4-byte aligned; only the token grant is arbitrary.
    paced &= ~3ULL;
    return paced < cap ? (size_t)paced : cap;
}

int rock_source_read(uint8_t *out, size_t cap)
{
    if (!out || cap == 0) {
        return -1;
    }
    if (!atomic_load(&s_relay_running) || !s_ring.lock) {
        return -1;
    }
    source_tap_join();
    size_t n = 0;
    size_t read_cap = cap;
    if (!s_passthrough) {
        read_cap = source_tap_paced_cap(cap);
        if (read_cap == 0) {
            // Distinguish "nothing yet" from "source died between checks".
            if (!atomic_load(&s_relay_running)) {
                return -1;
            }
            return 0;
        }
    }
    rock_ring_read_result_t r = rock_ring_read(&s_ring, s_tap_pos, out, read_cap, &n);
    if (!s_passthrough) {
        s_tap_budget_scaled -= (int64_t)n * RELAY_TAP_BUDGET_SCALE;
        if (s_tap_budget_scaled < 0) {
            s_tap_budget_scaled = 0;
        }
    }
    if (r == ROCK_RING_READ_OVERRUN) {
        s_tap_pos = rock_ring_clamp_position(&s_ring, s_tap_pos, relay_cushion_bytes());
        return 0;
    }
    if (r == ROCK_RING_READ_EMPTY) {
        // Distinguish "nothing yet" from "source died between checks".
        if (!atomic_load(&s_relay_running)) {
            return -1;
        }
        return 0;
    }
    s_tap_pos += n;
    return (int)n;
}

void rock_source_stop(void)
{
    if (!atomic_load(&s_relay_running)) {
        return;
    }

    ESP_LOGI(TAG, "Stopping stream source...");
    atomic_store(&s_relay_stop, true);

    // The feeder may sit in a blocking upstream read (up to ~10 s), so join
    // longer than one heartbeat interval but keep the common case fast.
    int wait_ms = 0;
    while (atomic_load(&s_relay_running) && wait_ms < RELAY_STOP_JOIN_MS) {
        vTaskDelay(pdMS_TO_TICKS(50));
        wait_ms += 50;
    }

    // Client tasks stream from the ring: they must be gone before it is
    // reset.  They exit within ~2 s of the stop flag (send timeout bound).
    int client_wait_ms = 0;
    while (relay_client_count() > 0 && client_wait_ms < 3000) {
        vTaskDelay(pdMS_TO_TICKS(50));
        client_wait_ms += 50;
    }

    // Wake a lingering accept() without closing the fd: the feeder owns it
    // and closes it on exit (observing s_relay_running == false implies the
    // close already happened), which avoids fd-reuse races.
    relay_listener_wake();

    // Persistent ring: reset contents, keep the allocation for the next
    // source session so late consumers can never touch freed memory.
    rock_ring_reset(&s_ring);
    s_tap_joined = false;
    s_tap_pos = 0;
    // Clear the upstream config only when the feeder has exited: on a join
    // timeout it may still read the buffers on a reconnect attempt.  A missed
    // clear is harmless — rock_source_start overwrites both buffers before
    // any new session can use them.
    if (!atomic_load(&s_relay_running)) {
        xSemaphoreTake(s_config_lock, portMAX_DELAY);
        s_upstream_uri[0] = '\0';
        s_upstream_bearer[0] = '\0';
        xSemaphoreGive(s_config_lock);
    }
    relay_meta_clear_title();
    ESP_LOGI(TAG, "Stream source stopped");
}

uint32_t rock_source_get_meta_title(char *buf, size_t cap)
{
    return relay_meta_get_title(buf, cap);
}

uint32_t rock_source_meta_generation(void)
{
    return relay_meta_generation();
}

void rock_source_clear_meta_title(void)
{
    relay_meta_clear_title();
}

void rock_source_set_pcm_tap(rock_source_pcm_tap_fn tap_fn, void *ctx)
{
    s_pcm_tap_fn = tap_fn;
    s_pcm_tap_ctx = ctx;
}
