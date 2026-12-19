#pragma once

// Private plumbing shared by the source-domain modules after splitting
// rock_source.c:
//   - rock_source.c:        public ABI, lifecycle, state, speaker tap;
//   - relay_upstream.c:     upstream HTTP/TLS session + ICY pump;
//   - relay_decode.c:        MP3/ADTS decode + 48 kHz stereo resampling;
//   - relay_meta.c:         ICY metadata filtering + stream title state;
//   - relay_stream_io.c:    WAV header, socket send helpers, PCM pacing;
//   - relay_feeder.c:       feeder task, prefill and transport negotiation.
// Not a public header: the ABI is rock_source.h; shared plumbing with the
// Cast listener stays in relay_internal.h.

#include "rock_source.h"
#include "relay_internal.h"

#include "esp_audio_dec.h"
#include "esp_http_client.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Compressed-audio staging buffer between the upstream socket and the decoder.
#define RELAY_RAW_BUFFER_BYTES (8 * 1024)
// 1 s of 48 kHz stereo PCM pushed to the ring before the listener starts.
#define RELAY_PREFILL_BYTES (48 * 1000 * 2 * 2)
#define RELAY_PREFILL_WAIT_MS 25000
// Bytes to keep behind the live edge when a Cast client joins:
// 144 KB (~0.75 s) for 48 kHz stereo PCM; 16 KB (~1.0 s) for compressed MP3.
#define RELAY_JOIN_CUSHION_BYTES_PCM (144 * 1024)
#define RELAY_JOIN_CUSHION_BYTES_PASSTHROUGH (16 * 1024)
#define RELAY_PROGRESS_BYTES (64 * 1024)
#define RELAY_READ_CHUNK_BYTES 4096
#define RELAY_PCM_CHUNK_BYTES 32768
#define RELAY_WAV_CHUNK_BYTES 32768
#define RELAY_PCM_BYTES_PER_SEC (48u * 1000u * 2u * 2u)
// Pacing slice, mirrors the desktop relay's pace_pcm_chunk() granularity.
#define RELAY_PACE_SLICE_MS 20
// Extra lead the transcode feeder may bank ahead of the media clock
// (1.5 MiB ~= 8 s of 48 kHz stereo).
#define RELAY_PACE_BANK_BYTES (1536 * 1024)
#define RELAY_STOP_JOIN_MS 12000
// Passthrough prefill before the listener starts (rockcast min_bytes for
// non-WAV transports).
#define RELAY_PASSTHROUGH_PREFILL_BYTES (4 * 1024)
// Sentinel for "no ring sample yet" in the feeder stats window.
#define ROCK_RING_UNUSED SIZE_MAX
// PCM speaker tap pacing burst: the media-clock token bucket may grant up to
// 1 s of PCM at once (fast preroll start, smooth bank drain afterwards).
#define RELAY_TAP_BURST_BYTES (RELAY_PCM_BYTES_PER_SEC)
// Fixed-point scale for the tap token bucket (bytes * 1e6): per-call integer
// truncation of the byte credit lost ~0.15% of realtime and slowly drained the
// speaker PCM ring even when upstream was realtime.
#define RELAY_TAP_BUDGET_SCALE 1000000LL
#define RELAY_CONTENT_TYPE_MAX 96
#define ICY_METADATA_BUF_SIZE 512

typedef struct {
    uint32_t source_rate;
    uint32_t phase;
    int16_t previous_left;
    int16_t previous_right;
    bool have_previous;
} pcm_resampler_t;

typedef struct {
    size_t metadata_interval;
    size_t until_metadata;
    size_t metadata_remaining;
    char meta_buf[ICY_METADATA_BUF_SIZE];
    size_t meta_len;
} icy_filter_t;

typedef struct {
    char content_type[96];
    size_t icy_metaint;
} upstream_headers_t;

// One live upstream session: decode once, push 48 kHz stereo PCM into the
// ring, exactly like the desktop relay feeder + fanout.
typedef struct {
    esp_http_client_config_t http_cfg;
    esp_http_client_handle_t http;
    upstream_headers_t headers;
    icy_filter_t icy;
    esp_audio_dec_handle_t dec;
    esp_audio_type_t dec_type;
    pcm_resampler_t resampler;
    uint8_t *raw;
    size_t raw_len;
    bool mp3_synced;
} relay_upstream_t;

// Transcode feeder performance window (AAC underrun diagnosis): accumulated
// wall time in the blocking stages plus ring occupancy, logged every 5 s.
typedef struct {
    int64_t window_start_us;
    uint32_t read_us;
    uint32_t decode_us;
    uint32_t decode_max_us;
    uint32_t pace_us;
    size_t in_bytes;
    size_t out_bytes;
    uint32_t frames;
    size_t ring_min;
    size_t ring_max;
    // AAC frame shape: ADTS header params of the window plus the decoded
    // frame size split around the 1024/2048-sample boundary (4096 B stereo).
    uint32_t frames_small;
    uint32_t frames_large;
    uint32_t dec_size_max;
    uint8_t adts_freq_idx;
    uint8_t adts_profile;
    // Decoder-reported format snapshot (may differ from the ADTS header
    // when the library applies SBR/PS internally).
    uint32_t dec_rate;
    uint32_t dec_bitrate;
    uint32_t dec_frame_size;
    // Monotonic session counters (never reset with the window).
    uint64_t session_frames;
    int64_t session_start_us;
} feeder_stats_t;

// Source state owned by rock_source.c, shared with the feeder/upstream/meta
// helpers. Confidentiality: s_upstream_uri and s_upstream_bearer must NEVER
// be logged or persisted.
extern char s_upstream_uri[512];
extern char s_upstream_bearer[600];
extern SemaphoreHandle_t s_config_lock;
extern atomic_bool s_relay_stop;
extern atomic_bool s_relay_running;
extern atomic_uint s_upstream_reconnects;
extern bool s_passthrough;
extern char s_content_type[RELAY_CONTENT_TYPE_MAX];
extern rock_source_content_type_t s_content_enum;
extern rock_source_pcm_tap_fn s_pcm_tap_fn;
extern void *s_pcm_tap_ctx;
extern esp_audio_dec_handle_t s_shadow_mp3_dec;
extern feeder_stats_t s_fstats;
extern relay_upstream_t s_upstream;
extern SemaphoreHandle_t s_source_started;
extern bool s_source_start_ok;
extern rock_ring_t s_ring;
extern bool s_tap_joined;
extern uint64_t s_tap_pos;
extern int64_t s_tap_budget_scaled;
extern int64_t s_tap_last_refill_us;

// relay_stream_io.c
bool relay_pace_before_push(uint64_t pushed, size_t chunk_len, int64_t start_us);

// relay_decode.c
int relay_upstream_decode_chunk(relay_upstream_t *up, uint8_t *pcm, uint8_t *wav);

// relay_meta.c
void relay_meta_update_title(const char *new_title);
void relay_meta_check_pending(void);
void relay_meta_clear_title(void);
uint32_t relay_meta_get_title(char *buf, size_t cap);
uint32_t relay_meta_generation(void);
size_t relay_filter_icy_audio(icy_filter_t *filter, const uint8_t *input,
                              size_t input_len, uint8_t *output, size_t output_cap);

// relay_upstream.c
esp_err_t relay_on_upstream_http_event(esp_http_client_event_t *event);
void relay_upstream_discard_http(relay_upstream_t *up);
void relay_upstream_teardown(relay_upstream_t *up);
bool relay_upstream_connect(relay_upstream_t *up);
bool relay_upstream_open_decoder(relay_upstream_t *up);
int relay_upstream_pump(relay_upstream_t *up, uint8_t *scratch, uint8_t *filtered);

// relay_feeder.c
void relay_task(void *pvParameters);
