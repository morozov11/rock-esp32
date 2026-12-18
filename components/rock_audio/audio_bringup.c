// RE-4 audio bring-up measurement helpers: per-core CPU accounting, GT911
// health probe, PCM statistics/wire-format detection, deterministic tone
// generator, TX starvation tracking, tone playback and capture metrics.

#include "audio_bringup_internal.h"

#include "esp_freertos_hooks.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

#if CONFIG_ROCK_BRINGUP_TESTS

static const char *TAG = "rock-audio";

#define ROCK_GT911_PROBE_REG 0x8140
#define ROCK_GT911_ADDR 0x5D // 7-bit, same address the touch driver uses
// Idle-hook CPU accounting: while a core stays in the idle loop, the hook
// fires every few microseconds; gaps above this threshold are busy periods
// (running tasks or ISRs).
#define ROCK_IDLE_GAP_BUSY_US 250

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

wire_fmt_t g_bringup_wire_fmt = WIRE_16_MONO;
volatile int g_bringup_underrun_definite;
volatile int g_bringup_underrun_warn;
volatile int64_t g_bringup_max_write_gap_us;

static volatile int64_t s_idle_busy_us[2];
static volatile int64_t s_idle_last_us[2];

static void idle_account(int cpu)
{
    int64_t now = esp_timer_get_time();
    int64_t last = s_idle_last_us[cpu];
    s_idle_last_us[cpu] = now;
    if (last == 0) return;
    int64_t gap = now - last;
    if (gap > ROCK_IDLE_GAP_BUSY_US) {
        __atomic_fetch_add(&s_idle_busy_us[cpu], gap, __ATOMIC_RELAXED);
    }
}

// The hooks must return false: esp_vApplicationIdleHook() only re-loops when
// a hook refuses idle, otherwise it parks the core in WFI until the next
// interrupt and the hook fires once per tick - which would make every gap
// look like busy time. Refusing idle keeps the hook spinning in a tight
// loop while the core is truly idle, so gaps above the threshold are real
// busy periods. Hooks are deregistered again right after the measurement.
static bool IRAM_ATTR idle_hook_cpu0(void) { idle_account(0); return false; }
static bool IRAM_ATTR idle_hook_cpu1(void) { idle_account(1); return false; }

void cpu_mon_start(void)
{
    esp_register_freertos_idle_hook_for_cpu(idle_hook_cpu0, 0);
    esp_register_freertos_idle_hook_for_cpu(idle_hook_cpu1, 1);
}

void cpu_mon_stop(void)
{
    esp_deregister_freertos_idle_hook_for_cpu(idle_hook_cpu0, 0);
    esp_deregister_freertos_idle_hook_for_cpu(idle_hook_cpu1, 1);
}

void cpu_mon_reset(void)
{
    for (int i = 0; i < 2; i++) {
        __atomic_store_n(&s_idle_busy_us[i], 0, __ATOMIC_RELAXED);
        __atomic_store_n(&s_idle_last_us[i], 0, __ATOMIC_RELAXED);
    }
}

// Busy percent of each core over the window since the last cpu_mon_reset.
void cpu_mon_read(int pct[2], int64_t window_us)
{
    for (int i = 0; i < 2; i++) {
        int64_t busy = __atomic_load_n(&s_idle_busy_us[i], __ATOMIC_RELAXED);
        pct[i] = window_us > 0 ? (int)(busy * 100 / window_us) : 0;
        if (pct[i] < 0) pct[i] = 0;
        if (pct[i] > 100) pct[i] = 100;
    }
}

int gt911_probe(i2c_master_dev_handle_t *dev)
{
    if (!*dev) {
        const i2c_device_config_t cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = ROCK_GT911_ADDR,
            .scl_speed_hz = 100000,
        };
        if (i2c_master_bus_add_device(rock_i2c1_bus_acquire(), &cfg, dev) != ESP_OK) {
            return 0;
        }
    }
    const uint8_t reg[2] = { ROCK_GT911_PROBE_REG >> 8, ROCK_GT911_PROBE_REG & 0xff };
    uint8_t id[3] = { 0 };
    if (i2c_master_transmit_receive(*dev, reg, sizeof(reg), id, sizeof(id), pdMS_TO_TICKS(100)) != ESP_OK) {
        return 0;
    }
    return id[0] == '9' && id[1] == '1' && id[2] == '1';
}

double dbfs(double rms)
{
    return 20.0 * log10(rms / 32768.0 + 1e-12);
}

void pcm_stats_reset(pcm_stats_t *st, bool quiet)
{
    memset(st, 0, sizeof(*st));
    st->quiet = quiet;
    st->min_bucket_dbfs = 0.0;    // replaced by the first bucket
    st->max_bucket_dbfs = -120.0; // anything real is louder
}

void pcm_stats_bucket_close(pcm_stats_t *st)
{
    if (st->bucket_samples == 0) return;
    double rms = sqrt((double)st->bucket_sum_sq / (double)st->bucket_samples);
    double d = dbfs(rms);
    if (st->buckets == 0 || d < st->min_bucket_dbfs) st->min_bucket_dbfs = d;
    if (d > st->max_bucket_dbfs) st->max_bucket_dbfs = d;
    st->buckets++;
    if (!st->quiet) {
        ESP_LOGI(TAG, "CAPTURE 1s window %u: rms=%.1f dBFS peak=%.1f dBFS",
                 st->buckets, d, dbfs((double)st->bucket_peak));
    }
    st->bucket_samples = 0;
    st->bucket_sum_sq = 0;
    st->bucket_peak = 0;
}

void pcm_stats_feed(pcm_stats_t *st, const int16_t *samples, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        int32_t s = samples[i];
        int32_t a = s < 0 ? -s : s;
        if (a > st->peak) st->peak = a;
        if (a > st->bucket_peak) st->bucket_peak = a;
        if (a >= 32700) st->clip++;
        st->sum_sq += (int64_t)s * s;
        st->bucket_sum_sq += (int64_t)s * s;
        st->samples++;
        st->bucket_samples++;
        if (st->bucket_samples >= ROCK_SAMPLE_RATE) {
            pcm_stats_bucket_close(st);
        }
    }
}

// Classify the raw byte stream by comparing mean magnitudes of even/odd
// int16 lanes, so the reported levels are computed over the real samples
// even when the wire format differs from the requested 16-bit mono (plan
// step 1.7 explicitly asks to verify it).
wire_fmt_t detect_wire_fmt(const uint8_t *buf, size_t len)
{
    int64_t even_abs = 0, odd_abs = 0;
    size_t pairs = len / 4;
    const int16_t *s = (const int16_t *)buf;
    for (size_t i = 0; i + 1 < len / 2; i += 2) {
        even_abs += s[i] < 0 ? -s[i] : s[i];
        odd_abs += s[i + 1] < 0 ? -s[i + 1] : s[i + 1];
    }
    if (pairs < 32) return WIRE_16_MONO;
    int64_t even = even_abs / (int64_t)pairs;
    int64_t odd = odd_abs / (int64_t)pairs;
    if (even == 0 && odd == 0) return WIRE_16_MONO; // digital silence
    if (even * 16 < odd) return WIRE_32_FRAME_16;   // low half of 32-bit frames
    if (odd * 16 < even) return WIRE_16_EMPTY_RIGHT; // right slot unused
    return WIRE_16_MONO;
}

const char *wire_fmt_str(wire_fmt_t f)
{
    switch (f) {
    case WIRE_16_MONO: return "16-bit mono int16 (matches request)";
    case WIRE_16_EMPTY_RIGHT: return "16-bit stereo frames, right slot unused (stride 2)";
    case WIRE_32_FRAME_16: return "32-bit I2S frames, 16-bit data in high half (stride 2)";
    }
    return "unknown";
}

// Number of logical samples extracted from one esp_codec_dev_read buffer.
size_t extract_samples(const uint8_t *buf, size_t len, wire_fmt_t fmt, int16_t *out)
{
    size_t n = 0;
    const int16_t *s = (const int16_t *)buf;
    switch (fmt) {
    case WIRE_16_MONO:
        memcpy(out, buf, len);
        return len / 2;
    case WIRE_16_EMPTY_RIGHT:
        for (size_t i = 0; i + 1 < len / 2; i += 2) out[n++] = s[i];
        return n;
    case WIRE_32_FRAME_16:
        for (size_t i = 1; i < len / 2; i += 2) out[n++] = s[i];
        return n;
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Deterministic sine tone with a short fade-in and a long fade-out (no click).
void tone_init(tone_gen_t *g, uint32_t freq_hz, uint32_t duration_ms, int32_t amplitude)
{
    memset(g, 0, sizeof(*g));
    g->freq_hz = freq_hz;
    g->amplitude = amplitude;
    g->total_samples = (uint32_t)((uint64_t)duration_ms * ROCK_SAMPLE_RATE / 1000);
    g->fade_in = ROCK_FADE_IN_SAMPLES;
    g->fade_out = ROCK_FADE_OUT_SAMPLES;
    if (g->fade_out > g->total_samples / 2) g->fade_out = g->total_samples / 2;
}

size_t tone_fill(tone_gen_t *g, int16_t *dst, size_t count)
{
    size_t made = 0;
    while (made < count && g->pos < g->total_samples) {
        double env = 1.0;
        if (g->pos < g->fade_in) {
            env = (double)g->pos / g->fade_in;
        } else if (g->pos >= g->total_samples - g->fade_out) {
            env = (double)(g->total_samples - g->pos) / g->fade_out;
        }
        double t = (double)g->pos / ROCK_SAMPLE_RATE;
        double v = sin(2.0 * M_PI * g->freq_hz * t) * env * g->amplitude;
        int32_t q = (int32_t)(v > 0 ? v + 0.5 : v - 0.5);
        if (q > 32767) q = 32767;
        if (q < -32768) q = -32768;
        dst[made++] = (int16_t)q;
        g->pos++;
    }
    return made;
}

void reset_underrun_stats(void)
{
    g_bringup_underrun_definite = 0;
    g_bringup_underrun_warn = 0;
    g_bringup_max_write_gap_us = 0;
}

void note_write_gap(int64_t start_us, int64_t prev_end_us)
{
    if (prev_end_us == 0) return;
    int64_t gap = start_us - prev_end_us;
    if (gap > g_bringup_max_write_gap_us) g_bringup_max_write_gap_us = gap;
    if (gap > (int64_t)ROCK_DMA_DEPTH_MS * 1000) g_bringup_underrun_definite++;
    else if (gap > (int64_t)ROCK_DMA_DEPTH_MS * 500) g_bringup_underrun_warn++;
}

int play_tone(uint32_t freq_hz, uint32_t duration_ms, int32_t amplitude, bool with_pa)
{
    ESP_LOGI(TAG, "TONE start: sine %u Hz, %u ms, 16-bit mono %d Hz, amp=%d (%.1f dBFS), PA=%s",
             (unsigned)freq_hz, (unsigned)duration_ms, ROCK_SAMPLE_RATE, amplitude,
             dbfs((double)amplitude), with_pa ? "on during output" : "off");
    tone_gen_t gen;
    tone_init(&gen, freq_hz, duration_ms, amplitude);
    static int16_t chunk[ROCK_CHUNK_SAMPLES];
    reset_underrun_stats();
    if (with_pa) rock_audio_pa_set(true);
    int failures = 0;
    int64_t prev_end = 0;
    while (gen.pos < gen.total_samples) {
        size_t n = tone_fill(&gen, chunk, ROCK_CHUNK_SAMPLES);
        if (n == 0) break;
        int64_t t0 = esp_timer_get_time();
        if (esp_codec_dev_write(audio_bsp_codec(), chunk, (int)(n * sizeof(int16_t))) != 0) failures++;
        int64_t t1 = esp_timer_get_time();
        note_write_gap(t0, prev_end);
        prev_end = t1;
    }
    // Let the DMA queue drain before cutting the PA so the fade-out survives.
    vTaskDelay(pdMS_TO_TICKS(ROCK_DMA_DEPTH_MS + 100));
    if (with_pa) rock_audio_pa_set(false);
    ESP_LOGI(TAG, "TONE done: %u samples (%u ms), write failures=%d, max inter-write gap=%lld us (DMA depth %d ms)",
             (unsigned)gen.total_samples, (unsigned)duration_ms, failures,
             (long long)g_bringup_max_write_gap_us, ROCK_DMA_DEPTH_MS);
    return failures == 0 ? 0 : -1;
}

int capture_metrics(uint32_t seconds)
{
    ESP_LOGI(TAG, "CAPTURE start: %u s mic PCM, requested 16-bit mono %d Hz, in gain %.0f dB",
             (unsigned)seconds, ROCK_SAMPLE_RATE, ROCK_IN_GAIN_DB);
    static uint8_t raw[ROCK_CHUNK_SAMPLES * 2];
    static int16_t samples[ROCK_CHUNK_SAMPLES];
    pcm_stats_t st;
    pcm_stats_reset(&st, false);
    int read_errors = 0;

    // Wire-format detection first, so the metric phase interprets the stream
    // correctly. The first two chunks are skipped: the RX DMA start and the
    // codec enable transition can leave stale samples in the queue. Majority
    // vote across the next three chunks; the verdict is reused by the
    // loopback reader so both phases interpret the stream identically.
    wire_fmt_t votes[3] = { WIRE_16_MONO, WIRE_16_MONO, WIRE_16_MONO };
    for (int chunk = 0; chunk < 5; chunk++) {
        if (esp_codec_dev_read(audio_bsp_codec(), raw, sizeof(raw)) != 0) {
            if (++read_errors > 5) break;
            chunk--;
            continue;
        }
        if (chunk >= 2) votes[chunk - 2] = detect_wire_fmt(raw, sizeof(raw));
    }
    if (votes[0] == votes[1] || votes[0] == votes[2]) g_bringup_wire_fmt = votes[0];
    else if (votes[1] == votes[2]) g_bringup_wire_fmt = votes[1];

    const uint32_t target = seconds * ROCK_SAMPLE_RATE;
    while (st.samples < target) {
        if (esp_codec_dev_read(audio_bsp_codec(), raw, sizeof(raw)) != 0) {
            if (++read_errors > 5) break;
            continue;
        }
        size_t n = extract_samples(raw, sizeof(raw), g_bringup_wire_fmt, samples);
        pcm_stats_feed(&st, samples, n);
    }
    pcm_stats_bucket_close(&st);
    double rms = st.samples ? sqrt((double)st.sum_sq / st.samples) : 0.0;
    ESP_LOGI(TAG, "CAPTURE summary: samples=%llu, wire format: %s",
             (unsigned long long)st.samples, wire_fmt_str(g_bringup_wire_fmt));
    ESP_LOGI(TAG, "CAPTURE levels: peak=%d (%.1f dBFS), rms=%.1f dBFS, clipping(|s|>=32700)=%u, read_errors=%d",
             st.peak, dbfs((double)st.peak), dbfs(rms), st.clip, read_errors);
    ESP_LOGI(TAG, "CAPTURE noise floor (quietest 1 s window)=%.1f dBFS, loudest window=%.1f dBFS",
             st.min_bucket_dbfs, st.max_bucket_dbfs);
    return (st.samples >= target && st.peak > 0) ? 0 : -1;
}

#endif // CONFIG_ROCK_BRINGUP_TESTS
