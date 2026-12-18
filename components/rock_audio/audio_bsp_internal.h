#pragma once

// Private plumbing shared between the audio BSP core (audio_bsp.c) and the
// optional RE-4 bring-up proof modules (audio_bringup*.c). Not part of the
// component ABI; public entry points stay in include/audio_bsp.h.

#include "audio_bsp.h"

#include "driver/gpio.h"
#include "esp_codec_dev.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ES8311 and I2S wiring (docs/board-hardware.md). ES8311_CODEC_DEFAULT_ADDR
// is the 8-bit form (0x30); the control interface shifts it to 7-bit 0x18.
#define ROCK_SAMPLE_RATE 16000
#define ROCK_DMA_DESC_NUM 6
#define ROCK_DMA_FRAME_NUM 240
#define ROCK_DMA_DEPTH_MS (ROCK_DMA_DESC_NUM * ROCK_DMA_FRAME_NUM / (ROCK_SAMPLE_RATE / 1000))
#define ROCK_PA_GPIO GPIO_NUM_11

// RE-4 bring-up knobs.
#define ROCK_TONE_HZ 440
#define ROCK_TONE_MS 3000
#define ROCK_TONE_AMP 16000 // ~-6.3 dBFS, comfortable speaker level
#define ROCK_LOOP_AMP 12000
#define ROCK_CAPTURE_S 10
#define ROCK_LOOP_S 60
#define ROCK_CHUNK_SAMPLES 1600 // 100 ms of mono 16 kHz
#define ROCK_FADE_IN_SAMPLES (ROCK_SAMPLE_RATE / 33) // ~30 ms
#define ROCK_FADE_OUT_SAMPLES (ROCK_SAMPLE_RATE / 3) // ~300 ms
#define ROCK_OUT_VOL 70
// +6 dB over the original 30 dB: measured 2026-10-27, live voice at 1-2 m
// peaked at only 5551/32767 at 30 dB, leaving the Yandex short-audio STT
// under its recognition threshold; 36 dB keeps close speech below clipping.
#define ROCK_IN_GAIN_DB 36.0f

typedef struct {
    atomic_int rx_overrun;
    atomic_int read_errors;
    atomic_int write_errors;
    atomic_int workers_done;
} loop_counters_t;

// Active codec device handle (NULL before rock_audio_init succeeds).
esp_codec_dev_handle_t audio_bsp_codec(void);

// Shared RX-overflow/loopback counters updated from the I2S ISR callback.
loop_counters_t *audio_bsp_loop_counters(void);
