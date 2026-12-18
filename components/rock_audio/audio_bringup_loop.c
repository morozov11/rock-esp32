// RE-4 concurrent loopback stress phase (continuous tone + microphone
// capture alongside LVGL/GT911/Wi-Fi) and the bring-up task entry point.

#include "audio_bringup_internal.h"

#include "esp_codec_dev.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdatomic.h>
#include <math.h>
#include <stdint.h>

#if CONFIG_ROCK_BRINGUP_TESTS

static const char *TAG = "rock-audio";

static TaskHandle_t s_bringup_task;
static TaskHandle_t s_writer_task;
static TaskHandle_t s_reader_task;
static UBaseType_t s_writer_stack_min;
static UBaseType_t s_reader_stack_min;
static UBaseType_t s_bringup_stack_min;
static volatile bool s_loop_run;

// ---------------------------------------------------------------------------
// Concurrent loopback: continuous tone to the speaker + mic capture while
// LVGL, GT911 and the ESP-Hosted Wi-Fi scanner keep running.
static void loopback_writer(void *arg)
{
    (void)arg;
    static int16_t chunk[ROCK_CHUNK_SAMPLES];
    tone_gen_t gen;
    tone_init(&gen, ROCK_TONE_HZ, 3000, ROCK_LOOP_AMP);
    gen.total_samples = UINT32_MAX; // continuous; fade-out set on stop
    int64_t prev_end = 0;
    while (s_loop_run) {
        tone_fill(&gen, chunk, ROCK_CHUNK_SAMPLES);
        int64_t t0 = esp_timer_get_time();
        if (esp_codec_dev_write(audio_bsp_codec(), chunk, sizeof(chunk)) != 0) {
            atomic_fetch_add(&audio_bsp_loop_counters()->write_errors, 1);
        }
        int64_t t1 = esp_timer_get_time();
        note_write_gap(t0, prev_end);
        prev_end = t1;
    }
    // Stop cleanly: emit a short fade-out so the PA cut is click-free.
    gen.total_samples = gen.pos + ROCK_FADE_OUT_SAMPLES;
    size_t n = tone_fill(&gen, chunk, ROCK_CHUNK_SAMPLES);
    if (n > 0) {
        esp_codec_dev_write(audio_bsp_codec(), chunk, (int)(n * sizeof(int16_t)));
    }
    atomic_fetch_add(&audio_bsp_loop_counters()->workers_done, 1);
    vTaskDelete(NULL);
}

static void loopback_reader(void *arg)
{
    static uint8_t raw[ROCK_CHUNK_SAMPLES * 2];
    static int16_t samples[ROCK_CHUNK_SAMPLES];
    pcm_stats_t *st = (pcm_stats_t *)arg;
    while (s_loop_run) {
        if (esp_codec_dev_read(audio_bsp_codec(), raw, sizeof(raw)) != 0) {
            atomic_fetch_add(&audio_bsp_loop_counters()->read_errors, 1);
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        size_t n = extract_samples(raw, sizeof(raw), g_bringup_wire_fmt, samples);
        pcm_stats_feed(st, samples, n);
    }
    pcm_stats_bucket_close(st);
    atomic_fetch_add(&audio_bsp_loop_counters()->workers_done, 1);
    vTaskDelete(NULL);
}

static void loopback_reset_counters(void)
{
    atomic_store(&audio_bsp_loop_counters()->rx_overrun, 0);
    atomic_store(&audio_bsp_loop_counters()->read_errors, 0);
    atomic_store(&audio_bsp_loop_counters()->write_errors, 0);
    atomic_store(&audio_bsp_loop_counters()->workers_done, 0);
    reset_underrun_stats();
}

static void loopback_measure_baseline(int base_pct[2])
{
    // 3 s baseline: LVGL + touch polling + Wi-Fi scanner already running,
    // audio streams not yet started. The RX DMA keeps filling its queue
    // without a reader here, so queue overflows during the baseline are
    // expected and are reset before the loaded window starts.
    cpu_mon_reset();
    int64_t t_base = esp_timer_get_time();
    vTaskDelay(pdMS_TO_TICKS(3000));
    cpu_mon_read(base_pct, esp_timer_get_time() - t_base);
    atomic_store(&audio_bsp_loop_counters()->rx_overrun, 0);
}

static int loopback_start_workers(pcm_stats_t *st)
{
    s_loop_run = true;
    rock_audio_pa_set(true);
    if (xTaskCreate(loopback_writer, "rock_au_out", 4096, NULL, 5, &s_writer_task) != pdPASS ||
        xTaskCreate(loopback_reader, "rock_au_in", 4096, st, 5, &s_reader_task) != pdPASS) {
        ESP_LOGE(TAG, "loopback worker creation failed");
        s_loop_run = false;
        rock_audio_pa_set(false);
        cpu_mon_stop();
        return -1;
    }
    return 0;
}

static void loopback_sample_once(uint32_t elapsed, uint32_t seconds, int64_t t_loop,
                                 i2c_master_dev_handle_t *gt911,
                                 int *gt911_ok, int *gt911_total, uint32_t *int_free_min)
{
    vTaskDelay(pdMS_TO_TICKS(10000));
    int64_t now = esp_timer_get_time();
    int pct[2];
    cpu_mon_read(pct, now - t_loop);
    uint32_t int_free = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (int_free < *int_free_min) *int_free_min = int_free;
    (*gt911_total)++;
    *gt911_ok += gt911_probe(gt911) ? 1 : 0;
    if (s_writer_task) s_writer_stack_min = uxTaskGetStackHighWaterMark(s_writer_task);
    if (s_reader_task) s_reader_stack_min = uxTaskGetStackHighWaterMark(s_reader_task);
    if (s_bringup_task) s_bringup_stack_min = uxTaskGetStackHighWaterMark(s_bringup_task);
    ESP_LOGI(TAG, "LOOP %us/%us: cpu0=%d%% cpu1=%d%%, int_ram_free=%uB, psram_free=%uB, "
             "stack_min(out/in/mon)=%u/%u/%uB, uflow(warn/def)=%d/%d, rx_ovf=%d, "
             "rw_err=%d/%d, gt911=%d/%d",
             (unsigned)(elapsed + 10), (unsigned)seconds, pct[0], pct[1],
             int_free,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             s_writer_stack_min, s_reader_stack_min, s_bringup_stack_min,
             g_bringup_underrun_warn, g_bringup_underrun_definite, atomic_load(&audio_bsp_loop_counters()->rx_overrun),
             atomic_load(&audio_bsp_loop_counters()->write_errors), atomic_load(&audio_bsp_loop_counters()->read_errors),
             *gt911_ok, *gt911_total);
}

static void loopback_stop_workers(void)
{
    s_loop_run = false;
    for (int i = 0; i < 200 && atomic_load(&audio_bsp_loop_counters()->workers_done) < 2; i++) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    vTaskDelay(pdMS_TO_TICKS(ROCK_DMA_DEPTH_MS + 100));
    rock_audio_pa_set(false);
    cpu_mon_stop();
}

static void loopback_log_summary(const pcm_stats_t *st, const int base_pct[2],
                                 int64_t t_loop, int64_t t_end,
                                 int gt911_ok, int gt911_total, uint32_t int_free_min)
{
    double rms = st->samples ? sqrt((double)st->sum_sq / st->samples) : 0.0;
    int pct[2];
    cpu_mon_read(pct, t_end - t_loop);
    ESP_LOGI(TAG, "LOOP done: baseline cpu0=%d%% cpu1=%d%%; loaded avg cpu0=%d%% cpu1=%d%%",
             base_pct[0], base_pct[1], pct[0], pct[1]);
    ESP_LOGI(TAG, "LOOP audio: captured=%llu samples, peak=%d (%.1f dBFS), rms=%.1f dBFS, clip=%u; "
             "max inter-write gap=%lld us (DMA depth %d ms)",
             (unsigned long long)st->samples, st->peak, dbfs((double)st->peak), dbfs(rms), st->clip,
             (long long)g_bringup_max_write_gap_us, ROCK_DMA_DEPTH_MS);
    ESP_LOGI(TAG, "LOOP i2s: tx_underrun(warn/definite)=%d/%d, rx_overrun=%d; GT911 probe %d/%d ok",
             g_bringup_underrun_warn, g_bringup_underrun_definite, atomic_load(&audio_bsp_loop_counters()->rx_overrun), gt911_ok, gt911_total);
    ESP_LOGI(TAG, "LOOP ram: int_ram_free_min=%uB, largest_int_block=%uB",
             int_free_min,
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

static int loopback_run(uint32_t seconds)
{
    ESP_LOGI(TAG, "LOOP start: %u s concurrent playback (%u Hz, amp %d) + capture, LVGL/GT911/Wi-Fi scanner active",
             (unsigned)seconds, (unsigned)ROCK_TONE_HZ, ROCK_LOOP_AMP);
    loopback_reset_counters();
    cpu_mon_start();
    int base_pct[2];
    loopback_measure_baseline(base_pct);

    pcm_stats_t st;
    pcm_stats_reset(&st, true);
    if (loopback_start_workers(&st) != 0) {
        return -1;
    }

    i2c_master_dev_handle_t gt911 = NULL;
    int gt911_ok = 0, gt911_total = 0;
    uint32_t int_free_min = UINT32_MAX;
    cpu_mon_reset();
    int64_t t_loop = esp_timer_get_time();
    for (uint32_t elapsed = 0; elapsed < seconds; elapsed += 10) {
        loopback_sample_once(elapsed, seconds, t_loop, &gt911,
                             &gt911_ok, &gt911_total, &int_free_min);
    }
    int64_t t_end = esp_timer_get_time();
    loopback_stop_workers();
    loopback_log_summary(&st, base_pct, t_loop, t_end, gt911_ok, gt911_total, int_free_min);
    return 0;
}

// ---------------------------------------------------------------------------
static void audio_bringup_task(void *arg)
{
    (void)arg;
    // Let the display and Wi-Fi come up first so the concurrency loop sees
    // the full system, exactly like the acceptance scenario requires.
    vTaskDelay(pdMS_TO_TICKS(1500));
    if (rock_audio_init() != 0) {
        ESP_LOGE(TAG, "audio init failed; PA stays off");
        rock_audio_pa_set(false);
        vTaskDelete(NULL);
        return;
    }
    int rc = 0;
    rc |= play_tone(ROCK_TONE_HZ, ROCK_TONE_MS, ROCK_TONE_AMP, true);
    vTaskDelay(pdMS_TO_TICKS(500));
    rc |= capture_metrics(ROCK_CAPTURE_S);
    vTaskDelay(pdMS_TO_TICKS(500));
    rc |= loopback_run(ROCK_LOOP_S);

    esp_codec_dev_close(audio_bsp_codec());
    rock_audio_pa_set(false);
    ESP_LOGI(TAG, "RE-4 bring-up sequence finished, codec closed, PA off, overall rc=%d", rc);
    vTaskDelete(NULL);
}

int rock_audio_bringup_start(void)
{
    if (s_bringup_task) return 0;
    if (xTaskCreate(audio_bringup_task, "rock_audio", 6144, NULL, 3, &s_bringup_task) != pdPASS) {
        s_bringup_task = NULL;
        return -1;
    }
    return 0;
}
#endif // CONFIG_ROCK_BRINGUP_TESTS
