// RE-4 audio core for the JC4880P443C_I_W board: ES8311 codec + full-
// duplex I2S through esp_codec_dev, manual PA control, capture read and
// format reconfiguration. The RE-4 bring-up proof (tones, capture metrics,
// concurrent loopback) is split into audio_bringup.c / audio_bringup_loop.c.

#include "audio_bsp.h"
#include "audio_bsp_internal.h"
#include "board_bus.h"

#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "driver/i2s_std.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static const char *TAG = "rock-audio";

// ES8311 and I2S wiring (docs/board-hardware.md). ES8311_CODEC_DEFAULT_ADDR
// is the 8-bit form (0x30); the control interface shifts it to 7-bit 0x18.
#define ROCK_CODEC_ADDR ES8311_CODEC_DEFAULT_ADDR
#define ROCK_I2S_PORT I2S_NUM_0
#define ROCK_I2S_MCLK_GPIO GPIO_NUM_13
#define ROCK_I2S_BCLK_GPIO GPIO_NUM_12
#define ROCK_I2S_WS_GPIO GPIO_NUM_10
#define ROCK_I2S_DOUT_GPIO GPIO_NUM_9
#define ROCK_I2S_DIN_GPIO GPIO_NUM_48

static esp_codec_dev_handle_t s_codec;
static i2s_chan_handle_t s_tx_chan;
static i2s_chan_handle_t s_rx_chan;
static const audio_codec_data_if_t *s_data_if;
static const audio_codec_ctrl_if_t *s_ctrl_if;
static const audio_codec_gpio_if_t *s_gpio_if;
static const audio_codec_if_t *s_es8311_if;
static loop_counters_t s_loop;

static void pa_init(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << ROCK_PA_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);
    gpio_set_level(ROCK_PA_GPIO, 0);
}

static inline void pa_set(bool on)
{
    gpio_set_level(ROCK_PA_GPIO, on ? 1 : 0);
}


// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
static bool IRAM_ATTR rx_overflow_cb(i2s_chan_handle_t chan, i2s_event_data_t *event, void *user_ctx)
{
    (void)chan; (void)event; (void)user_ctx;
    atomic_fetch_add(&s_loop.rx_overrun, 1);
    return false;
}
static bool s_audio_initialized = false;
static SemaphoreHandle_t s_capture_lock;
static atomic_uint s_capture_rate = ROCK_SAMPLE_RATE;
static atomic_uint s_capture_channels = 1;

static int audio_i2s_setup(void)
{
    // Full-duplex I2S pair; esp_codec_dev owns enable/disable and reconfigures
    // slots/clock itself when the device is opened, matching the vendor demo.
    const i2s_chan_config_t chan_cfg = {
        .id = ROCK_I2S_PORT,
        .role = I2S_ROLE_MASTER,
        .dma_desc_num = ROCK_DMA_DESC_NUM,
        .dma_frame_num = ROCK_DMA_FRAME_NUM,
        .auto_clear_after_cb = true,
        .auto_clear_before_cb = false,
        .intr_priority = 0,
    };
    if (i2s_new_channel(&chan_cfg, &s_tx_chan, &s_rx_chan) != ESP_OK) {
        ESP_LOGE(TAG, "I2S channel pair creation failed");
        return -1;
    }
    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(ROCK_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = ROCK_I2S_MCLK_GPIO,
            .bclk = ROCK_I2S_BCLK_GPIO,
            .ws = ROCK_I2S_WS_GPIO,
            .dout = ROCK_I2S_DOUT_GPIO,
            .din = ROCK_I2S_DIN_GPIO,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    if (i2s_channel_init_std_mode(s_tx_chan, &std_cfg) != ESP_OK ||
        i2s_channel_init_std_mode(s_rx_chan, &std_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "I2S std mode init failed");
        return -1;
    }
    // Event callbacks must be registered while the channel is still stopped,
    // and the channels are pre-enabled so the disable/enable cycle
    // esp_codec_dev runs during open hits enabled channels quietly (same
    // order as the vendor demo).
    const i2s_event_callbacks_t rx_cbs = { .on_recv_q_ovf = rx_overflow_cb };
    i2s_channel_register_event_callback(s_rx_chan, &rx_cbs, NULL);
    i2s_channel_enable(s_tx_chan);
    i2s_channel_enable(s_rx_chan);
    return 0;
}

static int audio_codec_setup(i2c_master_bus_handle_t bus)
{
    const audio_codec_i2s_cfg_t i2s_cfg = {
        .port = ROCK_I2S_PORT,
        .rx_handle = s_rx_chan,
        .tx_handle = s_tx_chan,
    };
    s_data_if = audio_codec_new_i2s_data((audio_codec_i2s_cfg_t *)&i2s_cfg);
    if (!s_data_if) return -1;

    // ES8311 hangs off the same I2C1 bus as the GT911 (single bus owner).
    const audio_codec_i2c_cfg_t i2c_cfg = {
        .port = I2C_NUM_1,
        .addr = ROCK_CODEC_ADDR,
        .bus_handle = bus,
        .clock_speed_hz = 400000,
    };
    s_ctrl_if = audio_codec_new_i2c_ctrl((audio_codec_i2c_cfg_t *)&i2c_cfg);
    if (!s_ctrl_if) return -1;

    s_gpio_if = audio_codec_new_gpio();
    if (!s_gpio_if) return -1;

    const es8311_codec_cfg_t es8311_cfg = {
        .ctrl_if = s_ctrl_if,
        .gpio_if = s_gpio_if,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_BOTH,
        // PA is driven manually from this module so it is on only while
        // samples are really being played.
        .pa_pin = -1,
        .pa_reverted = false,
        .master_mode = false,
        .use_mclk = true,
        .hw_gain = { .pa_voltage = 5.0, .codec_dac_voltage = 3.3 },
    };
    s_es8311_if = es8311_codec_new((es8311_codec_cfg_t *)&es8311_cfg);
    if (!s_es8311_if) return -1;

    const esp_codec_dev_cfg_t dev_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_IN_OUT,
        .codec_if = s_es8311_if,
        .data_if = s_data_if,
    };
    s_codec = esp_codec_dev_new((esp_codec_dev_cfg_t *)&dev_cfg);
    if (!s_codec) return -1;
    return 0;
}

static int audio_open_default_format(void)
{
    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = 16,
        .channel = 1,
        .channel_mask = 0,
        .sample_rate = ROCK_SAMPLE_RATE,
        .mclk_multiple = 0,
    };
    if (esp_codec_dev_open(s_codec, &fs) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "esp_codec_dev_open failed");
        return -1;
    }
    esp_codec_dev_set_out_vol(s_codec, ROCK_OUT_VOL);
    esp_codec_dev_set_in_gain(s_codec, ROCK_IN_GAIN_DB);
    return 0;
}

int rock_audio_init(void)
{
    if (s_audio_initialized) return 0;
    if (!s_capture_lock) {
        s_capture_lock = xSemaphoreCreateMutex();
        if (!s_capture_lock) return -1;
    }
    i2c_master_bus_handle_t bus = rock_i2c1_bus_acquire();
    if (!bus) return -1;
    if (audio_i2s_setup() != 0 || audio_codec_setup(bus) != 0 || audio_open_default_format() != 0) {
        return -1;
    }

    pa_init();
    s_audio_initialized = true;
    atomic_store(&s_capture_rate, ROCK_SAMPLE_RATE);
    atomic_store(&s_capture_channels, 1);
    ESP_LOGI(TAG, "ES8311+I2S up: fs=%d Hz, ch=1, bits=16, vol=%d, in_gain=%.0f dB, MCLK=%d Hz, PA=GPIO%d (off)",
             ROCK_SAMPLE_RATE, ROCK_OUT_VOL, ROCK_IN_GAIN_DB,
             ROCK_SAMPLE_RATE * 256, ROCK_PA_GPIO);
    return 0;
}

void *rock_audio_codec_handle(void)
{
    return (void *)s_codec;
}

int rock_audio_capture_read(void *buffer, size_t bytes)
{
    if (!s_audio_initialized || !buffer || bytes == 0 || bytes > 3200 || (bytes & 1)) return -1;
    if (xSemaphoreTake(s_capture_lock, portMAX_DELAY) != pdTRUE) return -1;
    int result = esp_codec_dev_read(s_codec, buffer, bytes) == ESP_CODEC_DEV_OK ? (int)bytes : -1;
    xSemaphoreGive(s_capture_lock);
    return result;
}

void rock_audio_capture_format(uint32_t *sample_rate, uint8_t *channels)
{
    if (sample_rate) *sample_rate = atomic_load(&s_capture_rate);
    if (channels) *channels = (uint8_t)atomic_load(&s_capture_channels);
}

void rock_audio_pa_set(bool on)
{
    pa_set(on);
}

int rock_audio_reconfig(uint32_t sample_rate, uint8_t channels)
{
    if (!s_codec) return -1;
    if (xSemaphoreTake(s_capture_lock, portMAX_DELAY) != pdTRUE) return -1;
    ESP_LOGI(TAG, "Reconfig audio: DMA free=%u largest=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = 16,
        .channel = channels,
        .channel_mask = 0,
        .sample_rate = sample_rate,
        .mclk_multiple = 0,
    };
    // Note: esp_codec_dev_close disables the I2S channels. Subsequent esp_codec_dev_open
    // invokes _i2s_data_set_fmt which unconditionally calls i2s_channel_disable without
    // checking channel state, logging cosmetic "the channel has not been enabled yet"
    // errors from esp_codec_dev. Functionality and clock reconfiguration are unaffected.
    esp_codec_dev_close(s_codec);
    if (esp_codec_dev_open(s_codec, &fs) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "esp_codec_dev_open failed during reconfig (%lu Hz, %u ch)", (unsigned long)sample_rate, channels);
        xSemaphoreGive(s_capture_lock);
        return -1;
    }
    atomic_store(&s_capture_rate, sample_rate);
    atomic_store(&s_capture_channels, channels);
    xSemaphoreGive(s_capture_lock);
    return 0;
}

esp_codec_dev_handle_t audio_bsp_codec(void)
{
    return s_codec;
}

loop_counters_t *audio_bsp_loop_counters(void)
{
    return &s_loop;
}
