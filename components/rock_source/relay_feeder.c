// Source feeder task: prefill, transport negotiation and the passthrough /
// transcode feed loops (split out of rock_source.c).

#include "relay_source_internal.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdint.h>
#include <string.h>

static const char *TAG = "rock_relay";

// --------------------------------------------------------------- tasks ---

// Feeder: keep the ring filled from the single upstream connection at media
// pace and poll for new Cast clients when the relay listener is attached
// (one task per client, like rockcast).
static bool relay_prepare(uint8_t *scratch, uint8_t *filtered, uint8_t *pcm, uint8_t *wav);

static void feeder_open_shadow_decoder(void)
{
    if (!s_passthrough) {
        return;
    }
    esp_audio_dec_cfg_t dec_cfg = {
        .type = ESP_AUDIO_TYPE_MP3,
        .cfg = NULL,
        .cfg_sz = 0,
    };
    if (esp_audio_dec_open(&dec_cfg, &s_shadow_mp3_dec) != ESP_AUDIO_ERR_OK) {
        ESP_LOGW(TAG, "Failed to open shadow MP3 decoder for spectrum tap");
        s_shadow_mp3_dec = NULL;
    } else {
        ESP_LOGI(TAG, "Shadow MP3 decoder opened for spectrum tap");
    }
}

static void feeder_init_stats(int64_t start_us)
{
    // Start the perf window clean: prefill-stage counters are not part of it.
    memset(&s_fstats, 0, sizeof(s_fstats));
    s_fstats.window_start_us = start_us;
    s_fstats.ring_min = ROCK_RING_UNUSED;
    s_fstats.session_start_us = start_us;
}

static void feeder_log_stats(int64_t now_us)
{
    if (now_us - s_fstats.window_start_us < 5000000) {
        return;
    }
    if (!s_passthrough) {
        size_t tap_behind = s_tap_joined ? (size_t)(s_ring.end - s_tap_pos) : 0;
        int64_t session_ms = (now_us - s_fstats.session_start_us) / 1000;
        uint32_t fps_tenths = session_ms > 0
            ? (uint32_t)(s_fstats.session_frames * 10000 / (uint64_t)session_ms)
            : 0;
        ESP_LOGI(TAG,
            "feeder %lld ms: read=%lu dec=%lu(max %lu us) pace=%lu in=%u out=%u frames=%u(s%u/l%u max %u B) adts p%u f%u dec=%luHz %lukbps fs=%u ring=%u..%u tap_behind=%u fps=%u.%u",
            (long long)(now_us - s_fstats.window_start_us) / 1000,
            (unsigned long)s_fstats.read_us / 1000,
            (unsigned long)s_fstats.decode_us / 1000,
            (unsigned long)s_fstats.decode_max_us,
            (unsigned long)s_fstats.pace_us / 1000,
            (unsigned)s_fstats.in_bytes, (unsigned)s_fstats.out_bytes,
            (unsigned)s_fstats.frames,
            (unsigned)s_fstats.frames_small, (unsigned)s_fstats.frames_large,
            (unsigned)s_fstats.dec_size_max,
            (unsigned)s_fstats.adts_profile, (unsigned)s_fstats.adts_freq_idx,
            (unsigned long)s_fstats.dec_rate,
            (unsigned long)(s_fstats.dec_bitrate / 1000),
            (unsigned)s_fstats.dec_frame_size,
            (unsigned)(s_fstats.ring_min == ROCK_RING_UNUSED ? 0 : s_fstats.ring_min) / 1024,
            (unsigned)s_fstats.ring_max / 1024, (unsigned)tap_behind / 1024,
            (unsigned)(fps_tenths / 10), (unsigned)(fps_tenths % 10));
    }
    uint64_t session_frames = s_fstats.session_frames;
    int64_t session_start_us = s_fstats.session_start_us;
    memset(&s_fstats, 0, sizeof(s_fstats));
    s_fstats.window_start_us = now_us;
    s_fstats.ring_min = ROCK_RING_UNUSED;
    s_fstats.session_frames = session_frames;
    s_fstats.session_start_us = session_start_us;
}

// Feed the shadow MP3 decoder used only for the spectrum PCM tap while the
// passthrough ring forwards compressed audio untouched.
static void shadow_mp3_feed_tap(uint8_t *wav, uint8_t *pcm, size_t *shadow_len)
{
    if (s_shadow_mp3_dec == NULL || s_pcm_tap_fn == NULL) {
        return;
    }
    if (*shadow_len + s_upstream.raw_len > RELAY_WAV_CHUNK_BYTES) {
        *shadow_len = 0;
    }
    memcpy(wav + *shadow_len, s_upstream.raw, s_upstream.raw_len);
    *shadow_len += s_upstream.raw_len;
    size_t consumed = 0;
    // MP3 decoder treats a truncated tail as a bad frame; keep lookahead for the next read.
    while (*shadow_len - consumed >= RELAY_READ_CHUNK_BYTES) {
        esp_audio_dec_in_raw_t in = {
            .buffer = wav + consumed,
            .len = (uint32_t)(*shadow_len - consumed),
        };
        esp_audio_dec_out_frame_t frame = {
            .buffer = pcm,
            .len = RELAY_PCM_CHUNK_BYTES,
        };
        esp_audio_err_t res = esp_audio_dec_process(s_shadow_mp3_dec, &in, &frame);
        if (in.consumed > in.len || frame.decoded_size > frame.len) {
            ESP_LOGW(TAG, "Shadow MP3 decoder returned an invalid frame");
            consumed = *shadow_len;
            break;
        }
        if (res == ESP_AUDIO_ERR_DATA_LACK) {
            consumed += in.consumed;
            break;
        }
        if (res == ESP_AUDIO_ERR_OK && frame.decoded_size > 0) {
            esp_audio_dec_info_t info = {0};
            if (esp_audio_dec_get_info(s_shadow_mp3_dec, &info) == ESP_AUDIO_ERR_OK
                && info.sample_rate > 0 && (info.channel == 1 || info.channel == 2)) {
                s_pcm_tap_fn(pcm, frame.decoded_size, info.sample_rate,
                             (uint8_t)info.channel, s_pcm_tap_ctx);
            }
        }
        if (in.consumed > 0) consumed += in.consumed;
        else if (res == ESP_AUDIO_ERR_OK) break;
        else consumed++;
    }
    memmove(wav, wav + consumed, *shadow_len - consumed);
    *shadow_len -= consumed;
}

// Upstream sets the pace; the ring absorbs bursts (no transcode clock to
// follow). Mirrors run_feeder_passthrough.
static bool feeder_passthrough_step(uint8_t *scratch, uint8_t *filtered,
                                    uint8_t *pcm, uint8_t *wav, size_t *shadow_len)
{
    int pumped = relay_upstream_pump(&s_upstream, scratch, filtered);
    if (pumped < 0) {
        ESP_LOGW(TAG, "Relay upstream failed; stopping feeder");
        return false;
    }
    if (pumped > 0) {
        rock_ring_push(&s_ring, s_upstream.raw, s_upstream.raw_len);
        shadow_mp3_feed_tap(wav, pcm, shadow_len);
        s_upstream.raw_len = 0;
    } else {
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    return true;
}

static bool feeder_transcode_step(uint8_t *scratch, uint8_t *filtered,
                                  uint8_t *pcm, uint8_t *wav,
                                  uint64_t *pushed, int64_t feed_start_us)
{
    int produced = relay_upstream_decode_chunk(&s_upstream, pcm, wav);
    if (produced < 0) {
        ESP_LOGW(TAG, "Relay decode failed; stopping feeder");
        return false;
    }
    if (produced > 0) {
        int64_t pace_t0 = esp_timer_get_time();
        bool paced_ok = relay_pace_before_push(*pushed, (size_t)produced, feed_start_us);
        s_fstats.pace_us += (uint32_t)(esp_timer_get_time() - pace_t0);
        if (!paced_ok) {
            return false;
        }
        if (s_pcm_tap_fn && produced > 0) {
            s_pcm_tap_fn(wav, (size_t)produced, 48000, 2, s_pcm_tap_ctx);
        }
        rock_ring_push(&s_ring, wav, (size_t)produced);
        *pushed += (size_t)produced;
        s_fstats.out_bytes += (size_t)produced;
        size_t buffered = rock_ring_buffered(&s_ring);
        if (buffered < s_fstats.ring_min) {
            s_fstats.ring_min = buffered;
        }
        if (buffered > s_fstats.ring_max) {
            s_fstats.ring_max = buffered;
        }
        return true;
    }

    int pumped = relay_upstream_pump(&s_upstream, scratch, filtered);
    if (pumped < 0) {
        ESP_LOGW(TAG, "Relay upstream failed; stopping feeder");
        return false;
    }
    if (pumped == 0) {
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    return true;
}

void relay_task(void *pvParameters)
{
    (void)pvParameters;
    ESP_LOGI(TAG, "Source feeder task started");

    uint8_t *scratch = heap_caps_malloc(RELAY_READ_CHUNK_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *filtered = heap_caps_malloc(RELAY_READ_CHUNK_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *pcm = heap_caps_malloc(RELAY_PCM_CHUNK_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *wav = heap_caps_malloc(RELAY_WAV_CHUNK_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!scratch || !filtered || !pcm || !wav) {
        ESP_LOGE(TAG, "Failed to allocate relay feeder buffers");
        goto finish;
    }
    if (!relay_prepare(scratch, filtered, pcm, wav)) {
        relay_upstream_discard_http(&s_upstream);
        goto finish;
    }
    feeder_open_shadow_decoder();
    atomic_store(&s_relay_running, true);
    s_source_start_ok = true;
    xSemaphoreGive(s_source_started);

    int64_t feed_start_us = esp_timer_get_time();
    uint64_t pushed = s_ring.end;
    size_t shadow_len = 0;
    feeder_init_stats(feed_start_us);
    while (!relay_stopped()) {
        feeder_log_stats(esp_timer_get_time());
        // Poll for new Cast clients without ever blocking the media pace.
        // Speaker-only sessions never attach a listener.
        relay_listener_poll();
        relay_meta_check_pending();

        if (s_passthrough) {
            if (!feeder_passthrough_step(scratch, filtered, pcm, wav, &shadow_len)) {
                break;
            }
            continue;
        }
        if (!feeder_transcode_step(scratch, filtered, pcm, wav, &pushed, feed_start_us)) {
            break;
        }
    }

finish:
    if (s_shadow_mp3_dec) {
        esp_audio_dec_close(s_shadow_mp3_dec);
        s_shadow_mp3_dec = NULL;
    }
    free(scratch);
    free(filtered);
    free(pcm);
    free(wav);

    relay_listener_close();
    relay_upstream_teardown(&s_upstream);
    atomic_store(&s_relay_running, false);
    if (!s_source_start_ok) {
        xSemaphoreGive(s_source_started);
    }
    ESP_LOGI(TAG, "Relay task exited");
    // This task was created with plain xTaskCreatePinnedToCore (dynamically
    // allocated stack/TCB): it must self-delete with plain vTaskDelete.
    // vTaskDeleteWithCaps asserts (xTaskGetStaticBuffers) on non-WithCaps
    // tasks and panicked the board on the first clean source stop.
    vTaskDelete(NULL);
}

// Fill the ring before the listener starts.  PCM path prebuffers 1 s of
// 48 kHz stereo (rockcast wait_for_pcm_format + wait_for_data); passthrough
// prebuffers a small compressed cushion (rockcast min_bytes = 8 KiB).
static bool relay_prefill_ring(
    relay_upstream_t *up,
    uint8_t *scratch,
    uint8_t *filtered,
    uint8_t *pcm,
    uint8_t *wav
)
{
    size_t want = s_passthrough ? RELAY_PASSTHROUGH_PREFILL_BYTES : RELAY_PREFILL_BYTES;
    int64_t start_us = esp_timer_get_time();
    uint64_t deadline_ms = (uint64_t)start_us / 1000 + RELAY_PREFILL_WAIT_MS;
    while (rock_ring_buffered(&s_ring) < want && !relay_stopped()
        && (uint64_t)esp_timer_get_time() / 1000 < deadline_ms) {
        if (s_passthrough) {
            int pumped = relay_upstream_pump(up, scratch, filtered);
            if (pumped < 0) {
                return false;
            }
            if (pumped > 0) {
                rock_ring_push(&s_ring, up->raw, up->raw_len);
                up->raw_len = 0;
            } else {
                vTaskDelay(pdMS_TO_TICKS(15));
            }
            continue;
        }
        int produced = relay_upstream_decode_chunk(up, pcm, wav);
        if (produced < 0) {
            return false;
        }
        if (produced > 0) {
            rock_ring_push(&s_ring, wav, (size_t)produced);
            continue;
        }
        int pumped = relay_upstream_pump(up, scratch, filtered);
        if (pumped < 0) {
            return false;
        }
        if (pumped == 0) {
            vTaskDelay(pdMS_TO_TICKS(15));
        }
    }
    size_t buffered = rock_ring_buffered(&s_ring);
    if (buffered == 0) {
        ESP_LOGE(TAG, "Relay prefill failed: no audio within %d ms", RELAY_PREFILL_WAIT_MS);
        return false;
    }
    if (buffered < want) {
        ESP_LOGW(TAG, "Relay prefill partial: %u of %u bytes; continuing on live data",
            (unsigned)buffered, (unsigned)want);
    } else {
        ESP_LOGI(TAG, "Relay prefill ready: %u bytes (mode=%s)",
            (unsigned)buffered, s_passthrough ? "passthrough" : "wav");
    }
    return true;
}

static bool relay_prepare(uint8_t *scratch, uint8_t *filtered, uint8_t *pcm, uint8_t *wav)
{
    // Confidentiality: NEVER log s_upstream_uri or s_upstream_bearer.
    if (!relay_upstream_connect(&s_upstream)) {
        return false;
    }

    const char *ct = s_upstream.headers.content_type;
    const char *url = s_upstream_uri;
    bool mp3 = strcasestr(ct, "mpeg") || strcasestr(ct, "mp3")
        || strcasestr(url, ".mp3") || strcasestr(url, "/mp3");
    bool aac = strcasestr(ct, "aac") != NULL;
    if (!mp3 && !aac) {
        ESP_LOGE(TAG, "Unsupported upstream Content-Type: %s", ct[0] ? ct : "(missing)");
        return false;
    }
    s_passthrough = mp3;
    if (mp3) {
        snprintf(s_content_type, sizeof(s_content_type), "%s", ct[0] ? ct : "audio/mpeg");
        if (!ct[0] || strcasecmp(ct, "application/octet-stream") == 0) {
            snprintf(s_content_type, sizeof(s_content_type), "audio/mpeg");
        }
        s_content_enum = ROCK_SOURCE_CT_MPEG;
    } else {
        snprintf(s_content_type, sizeof(s_content_type), "audio/wav");
        s_content_enum = ROCK_SOURCE_CT_AAC;
    }
    ESP_LOGI(TAG, "Source transport: %s (%s)", s_passthrough ? "passthrough" : "wav-pcm",
        s_content_type);
    return (s_passthrough || relay_upstream_open_decoder(&s_upstream))
        && relay_prefill_ring(&s_upstream, scratch, filtered, pcm, wav);
}
