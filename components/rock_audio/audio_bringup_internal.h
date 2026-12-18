#pragma once

// Private declarations shared by the RE-4 bring-up proof modules:
// audio_bringup.c owns measurement/tone helpers, audio_bringup_loop.c owns
// the concurrent loopback task and entry point.

#include "audio_bsp_internal.h"
#include "board_bus.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if CONFIG_ROCK_BRINGUP_TESTS

typedef enum {
    WIRE_16_MONO = 0,    // plain int16 mono samples (expected)
    WIRE_16_EMPTY_RIGHT, // int16 pairs, right slot always near zero
    WIRE_32_FRAME_16,    // 16-bit data in the high half of 32-bit frames
} wire_fmt_t;

typedef struct {
    uint64_t samples;
    int64_t sum_sq;
    int32_t peak;
    uint32_t clip;
    // per-second buckets (16k samples each) for the noise-floor estimate
    uint64_t bucket_samples;
    int64_t bucket_sum_sq;
    int32_t bucket_peak;
    double min_bucket_dbfs;
    double max_bucket_dbfs;
    uint32_t buckets;
    bool quiet; // suppress per-window log lines (loopback mode)
} pcm_stats_t;

typedef struct {
    uint32_t freq_hz;
    int32_t amplitude;
    uint32_t total_samples;
    uint32_t fade_in;
    uint32_t fade_out;
    uint32_t pos; // absolute sample index of the next sample to emit
} tone_gen_t;

// Detection state shared between capture_metrics and the loopback reader.
extern wire_fmt_t g_bringup_wire_fmt;
// TX starvation tracking shared across the tone, capture and loopback phases.
extern volatile int g_bringup_underrun_definite;
extern volatile int g_bringup_underrun_warn;
extern volatile int64_t g_bringup_max_write_gap_us;

double dbfs(double rms);
void pcm_stats_reset(pcm_stats_t *st, bool quiet);
void pcm_stats_bucket_close(pcm_stats_t *st);
void pcm_stats_feed(pcm_stats_t *st, const int16_t *samples, size_t count);
wire_fmt_t detect_wire_fmt(const uint8_t *buf, size_t len);
const char *wire_fmt_str(wire_fmt_t f);
size_t extract_samples(const uint8_t *buf, size_t len, wire_fmt_t fmt, int16_t *out);
void tone_init(tone_gen_t *g, uint32_t freq_hz, uint32_t duration_ms, int32_t amplitude);
size_t tone_fill(tone_gen_t *g, int16_t *dst, size_t count);
void reset_underrun_stats(void);
void note_write_gap(int64_t start_us, int64_t prev_end_us);

void cpu_mon_start(void);
void cpu_mon_stop(void);
void cpu_mon_reset(void);
void cpu_mon_read(int pct[2], int64_t window_us);
int gt911_probe(i2c_master_dev_handle_t *dev);

int play_tone(uint32_t freq_hz, uint32_t duration_ms, int32_t amplitude, bool with_pa);
int capture_metrics(uint32_t seconds);

#endif // CONFIG_ROCK_BRINGUP_TESTS
