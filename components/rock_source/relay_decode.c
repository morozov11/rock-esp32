// MP3/ADTS decode and 48 kHz stereo resampling for the unified stream
// source (split out of rock_source.c).

#include "relay_source_internal.h"

#include "esp_log.h"
#include "esp_timer.h"

#include <string.h>

static const char *TAG = "rock_relay";

static size_t resample_to_48k_stereo(
    pcm_resampler_t *resampler,
    const int16_t *input,
    size_t input_frames,
    uint16_t input_channels,
    int16_t *output,
    size_t output_capacity_frames
)
{
    size_t output_frames = 0;
    for (size_t i = 0; i < input_frames; i++) {
        int16_t left = input[i * input_channels];
        int16_t right = input_channels > 1 ? input[i * input_channels + 1] : left;
        if (!resampler->have_previous) {
            output[0] = left;
            output[1] = right;
            output_frames = 1;
            resampler->previous_left = left;
            resampler->previous_right = right;
            resampler->phase = resampler->source_rate;
            resampler->have_previous = true;
            continue;
        }
        while (resampler->phase <= 48000 && output_frames < output_capacity_frames) {
            int32_t fraction = (int32_t)resampler->phase;
            output[output_frames * 2] = resampler->previous_left
                + ((int32_t)(left - resampler->previous_left) * fraction / 48000);
            output[output_frames * 2 + 1] = resampler->previous_right
                + ((int32_t)(right - resampler->previous_right) * fraction / 48000);
            output_frames++;
            resampler->phase += resampler->source_rate;
        }
        resampler->phase -= 48000;
        resampler->previous_left = left;
        resampler->previous_right = right;
    }
    return output_frames * 4;
}

static size_t mpeg_frame_size(const uint8_t *data, size_t len)
{
    static const uint16_t sample_rates[] = {44100, 48000, 32000};
    static const uint16_t mpeg1_l1[] = {0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448};
    static const uint16_t mpeg1_l2[] = {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384};
    static const uint16_t mpeg1_l3[] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
    static const uint16_t mpeg2_l1[] = {0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256};
    static const uint16_t mpeg2_l23[] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};

    if (len < 4 || data[0] != 0xff || (data[1] & 0xe0) != 0xe0) {
        return 0;
    }
    unsigned version = (data[1] >> 3) & 0x03;
    unsigned layer = (data[1] >> 1) & 0x03;
    unsigned bitrate_index = (data[2] >> 4) & 0x0f;
    unsigned rate_index = (data[2] >> 2) & 0x03;
    unsigned padding = (data[2] >> 1) & 0x01;
    if (version == 1 || layer == 0 || bitrate_index == 0 || bitrate_index == 15 || rate_index == 3) {
        return 0;
    }

    unsigned sample_rate = sample_rates[rate_index];
    if (version == 2) {
        sample_rate /= 2;
    } else if (version == 0) {
        sample_rate /= 4;
    }
    unsigned bitrate = 0;
    if (version == 3) {
        bitrate = layer == 3 ? mpeg1_l1[bitrate_index]
            : layer == 2 ? mpeg1_l2[bitrate_index] : mpeg1_l3[bitrate_index];
    } else {
        bitrate = layer == 3 ? mpeg2_l1[bitrate_index] : mpeg2_l23[bitrate_index];
    }

    if (bitrate == 0 || sample_rate == 0) {
        return 0;
    }
    if (layer == 3) {
        return ((12 * bitrate * 1000 / sample_rate) + padding) * 4;
    }
    return ((version != 3 && layer == 1 ? 72 : 144) * bitrate * 1000 / sample_rate) + padding;
}

size_t relay_find_mpeg_frame(const uint8_t *data, size_t len)
{
    for (size_t i = 0; i + 4 < len; ++i) {
        size_t frame_size = mpeg_frame_size(data + i, len - i);
        if (frame_size > 0 && frame_size + 4 <= len - i
            && mpeg_frame_size(data + i + frame_size, len - i - frame_size) > 0) {
            return i;
        }
    }
    return len;
}

static void decode_sync_mp3(relay_upstream_t *up)
{
    if (!up->mp3_synced && up->dec_type == ESP_AUDIO_TYPE_MP3 && up->raw_len >= 4) {
        size_t offset = relay_find_mpeg_frame(up->raw, up->raw_len);
        if (offset < up->raw_len) {
            if (offset > 0) {
                ESP_LOGI(TAG, "Skipped %u non-audio bytes before first frame", (unsigned)offset);
                memmove(up->raw, up->raw + offset, up->raw_len - offset);
                up->raw_len -= offset;
            }
            up->mp3_synced = true;
        }
    }
}

typedef enum {
    ADTS_FRAME_OK,
    ADTS_FRAME_SKIP,
    ADTS_FRAME_NEED_MORE,
} adts_frame_result_t;

// Never pass a partial or malformed ADTS frame to the AAC library. In
// particular, channel_config=0 selects a program configuration element parser
// that has crashed on this board with a bad pointer.
static adts_frame_result_t decode_adts_header(relay_upstream_t *up, size_t consumed,
                                              size_t available, size_t *frame_len_out)
{
    const uint8_t *adts = up->raw + consumed;
    if (available < 7) {
        return ADTS_FRAME_NEED_MORE;
    }
    size_t frame_len = ((size_t)(adts[3] & 3) << 11)
        | ((size_t)adts[4] << 3) | (adts[5] >> 5);
    size_t header_len = (adts[1] & 1) ? 7 : 9;
    unsigned channel_config = ((adts[2] & 1) << 2) | (adts[3] >> 6);
    if (adts[0] != 0xff || (adts[1] & 0xf6) != 0xf0
        || (adts[2] & 0x3c) == 0x3c
        || channel_config == 0 || channel_config > 2
        || frame_len < header_len || frame_len > RELAY_RAW_BUFFER_BYTES
        || (adts[6] & 3) != 0) {
        return ADTS_FRAME_SKIP;
    }
    if (available < frame_len) {
        return ADTS_FRAME_NEED_MORE;
    }
    *frame_len_out = frame_len;
    // ADTS fixed header: profile and sampling index live in byte 2
    // (b2[7:6]=profile, b2[5:2]=freq index), NOT byte 1.
    s_fstats.adts_profile = (adts[2] >> 6) & 0x3;
    s_fstats.adts_freq_idx = (adts[2] >> 2) & 0xF;
    return ADTS_FRAME_OK;
}

// Account for one decoded frame and resample it to the 48 kHz stereo output.
// Returns 0 on success, -1 on a fatal decoder format error.
static int decode_apply_output(relay_upstream_t *up, const esp_audio_dec_out_frame_t *frame,
                               uint8_t *pcm, uint8_t *wav, size_t *produced)
{
    s_fstats.frames++;
    s_fstats.session_frames++;
    if (frame->decoded_size > 4096) {
        s_fstats.frames_large++;
    } else {
        s_fstats.frames_small++;
    }
    if (frame->decoded_size > s_fstats.dec_size_max) {
        s_fstats.dec_size_max = frame->decoded_size;
    }
    esp_audio_dec_info_t info = {0};
    if (esp_audio_dec_get_info(up->dec, &info) != ESP_AUDIO_ERR_OK
        || info.sample_rate == 0 || info.channel == 0 || info.channel > 2) {
        ESP_LOGE(TAG, "Decoder did not provide a supported PCM format");
        return -1;
    }
    s_fstats.dec_rate = info.sample_rate;
    s_fstats.dec_bitrate = info.bitrate;
    s_fstats.dec_frame_size = info.frame_size;
    if (up->resampler.source_rate == 0) {
        up->resampler.source_rate = info.sample_rate;
        ESP_LOGI(TAG, "Upstream PCM format: %u Hz, %u ch",
            (unsigned)info.sample_rate, (unsigned)info.channel);
    }
    *produced = resample_to_48k_stereo(&up->resampler,
        (const int16_t *)pcm, frame->decoded_size / (2 * info.channel), info.channel,
        (int16_t *)wav, RELAY_WAV_CHUNK_BYTES / 4);
    return 0;
}

// Decode error: jump to the next frame sync (ADTS/MPEG 0xFFFx) instead of
// crawling one byte per decoder call, which floods the log and stalls the
// feeder on garbage input.
static size_t decode_skip_to_sync(const relay_upstream_t *up, size_t consumed)
{
    size_t skip = consumed + 1;
    while (skip + 1 < up->raw_len &&
           !(up->raw[skip] == 0xFF && (up->raw[skip + 1] & 0xF0) == 0xF0)) {
        skip++;
    }
    return (skip + 1 < up->raw_len) ? skip : up->raw_len;
}

// Decode one chunk of staged audio into 48 kHz stereo PCM.  Returns PCM bytes
// produced (0 = need more input) or -1 on a fatal decoder state.
int relay_upstream_decode_chunk(
    relay_upstream_t *up,
    uint8_t *pcm,
    uint8_t *wav
)
{
    decode_sync_mp3(up);

    size_t consumed = 0;
    size_t produced = 0;
    while (consumed < up->raw_len) {
        size_t input_len = up->raw_len - consumed;
        if (up->dec_type == ESP_AUDIO_TYPE_AAC) {
            size_t frame_len = 0;
            adts_frame_result_t adts = decode_adts_header(up, consumed, input_len, &frame_len);
            if (adts == ADTS_FRAME_SKIP) {
                consumed++;
                continue;
            }
            if (adts == ADTS_FRAME_NEED_MORE) {
                break;
            }
            input_len = frame_len;
        }
        esp_audio_dec_in_raw_t in = {
            .buffer = up->raw + consumed,
            .len = (uint32_t)input_len,
            .consumed = 0,
        };
        esp_audio_dec_out_frame_t frame = {
            .buffer = pcm,
            .len = RELAY_PCM_CHUNK_BYTES,
            .needed_size = 0,
            .decoded_size = 0,
        };
        int64_t dec_t0 = esp_timer_get_time();
        esp_audio_err_t decoded = esp_audio_dec_process(up->dec, &in, &frame);
        int64_t dec_us = esp_timer_get_time() - dec_t0;
        s_fstats.decode_us += (uint32_t)dec_us;
        if ((uint32_t)dec_us > s_fstats.decode_max_us) {
            s_fstats.decode_max_us = (uint32_t)dec_us;
        }
        if (decoded == ESP_AUDIO_ERR_DATA_LACK) {
            if (up->dec_type == ESP_AUDIO_TYPE_AAC) {
                consumed += input_len;
                continue;
            }
            break;
        }
        if (decoded == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
            ESP_LOGE(TAG, "Upstream PCM frame needs %lu bytes (capacity %u)",
                (unsigned long)frame.needed_size, (unsigned)RELAY_PCM_CHUNK_BYTES);
            return -1;
        }
        if (decoded == ESP_AUDIO_ERR_OK) {
            if (frame.decoded_size > 0
                && decode_apply_output(up, &frame, pcm, wav, &produced) != 0) {
                return -1;
            }
            consumed += up->dec_type == ESP_AUDIO_TYPE_AAC
                ? input_len : (in.consumed ? in.consumed : 1);
            if (produced > 0) {
                break;
            }
        } else {
            if (up->dec_type == ESP_AUDIO_TYPE_AAC) {
                consumed += input_len;
                continue;
            }
            consumed = decode_skip_to_sync(up, consumed);
        }
    }
    if (consumed > 0) {
        memmove(up->raw, up->raw + consumed, up->raw_len - consumed);
        up->raw_len -= consumed;
    }
    return (int)produced;
}
