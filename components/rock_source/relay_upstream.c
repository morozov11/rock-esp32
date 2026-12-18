// Upstream HTTP/TLS session for the unified stream source: connect/reuse,
// headers, ICY pump and decoder open (split out of rock_source.c).

#include "relay_source_internal.h"
#include "control_platform.h"

#include "esp_aac_dec.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "http_parser.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char *TAG = "rock_relay";

static esp_http_client_handle_t s_http_client = NULL;
static char s_http_url[sizeof(s_upstream_uri)] = {0};

esp_err_t relay_on_upstream_http_event(esp_http_client_event_t *event)
{
    if (event->event_id != HTTP_EVENT_ON_HEADER || !event->user_data
        || !event->header_key || !event->header_value) {
        return ESP_OK;
    }

    upstream_headers_t *headers = event->user_data;
    if (strcasecmp(event->header_key, "Content-Type") == 0) {
        snprintf(headers->content_type, sizeof(headers->content_type), "%s", event->header_value);
    } else if (strcasecmp(event->header_key, "icy-metaint") == 0
        || strcasecmp(event->header_key, "ice-metaint") == 0) {
        headers->icy_metaint = strtoul(event->header_value, NULL, 10);
    }
    return ESP_OK;
}

static bool upstream_origin(const char *url, struct http_parser_url *parsed, unsigned *port)
{
    http_parser_url_init(parsed);
    if (http_parser_parse_url(url, strlen(url), 0, parsed) != 0
        || !(parsed->field_set & (1 << UF_SCHEMA))
        || !(parsed->field_set & (1 << UF_HOST))
        || (parsed->field_set & (1 << UF_USERINFO))) {
        return false;
    }
    const size_t len = parsed->field_data[UF_SCHEMA].len;
    if (len == 5 && strncasecmp(url + parsed->field_data[UF_SCHEMA].off, "https", 5) == 0) {
        *port = 443;
    } else if (len == 4 && strncasecmp(url + parsed->field_data[UF_SCHEMA].off, "http", 4) == 0) {
        *port = 80;
    } else {
        return false;
    }
    if (parsed->field_set & (1 << UF_PORT)) {
        if (parsed->port == 0) {
            return false;
        }
        *port = parsed->port;
    }
    return true;
}

static bool upstream_same_origin(const char *a, const char *b)
{
    struct http_parser_url x, y;
    unsigned x_port, y_port;
    return upstream_origin(a, &x, &x_port) && upstream_origin(b, &y, &y_port)
        && x.field_data[UF_SCHEMA].len == y.field_data[UF_SCHEMA].len
        && strncasecmp(a + x.field_data[UF_SCHEMA].off, b + y.field_data[UF_SCHEMA].off,
            x.field_data[UF_SCHEMA].len) == 0
        && x.field_data[UF_HOST].len == y.field_data[UF_HOST].len
        && strncasecmp(a + x.field_data[UF_HOST].off, b + y.field_data[UF_HOST].off,
            x.field_data[UF_HOST].len) == 0
        && x_port == y_port;
}

void relay_upstream_discard_http(relay_upstream_t *up)
{
    if (s_http_client) {
        esp_http_client_cleanup(s_http_client);
        s_http_client = NULL;
    }
    s_http_url[0] = '\0';
    up->http = NULL;
}

void relay_upstream_teardown(relay_upstream_t *up)
{
    if (up->http && esp_http_client_close(up->http) != ESP_OK) {
        relay_upstream_discard_http(up);
    }
    if (up->dec) {
        esp_audio_dec_close(up->dec);
        up->dec = NULL;
    }
    free(up->raw);
    up->raw = NULL;
    up->raw_len = 0;
    memset(up, 0, sizeof(*up));
}

static void upstream_reset_headers(relay_upstream_t *up)
{
    memset(&up->headers, 0, sizeof(up->headers));
    up->icy.metadata_interval = 0;
    up->icy.until_metadata = 0;
    up->icy.metadata_remaining = 0;
    up->icy.meta_len = 0;
    up->icy.meta_buf[0] = '\0';
}

static void upstream_snapshot_config(char *uri, size_t uri_cap,
                                     char *bearer, size_t bearer_cap)
{
    // Snapshot the upstream URL/bearer under the config lock: the session
    // task may refresh the bearer while the feeder reconnects.  The URL
    // copy only lives across set_url/init, which parse it synchronously.
    xSemaphoreTake(s_config_lock, portMAX_DELAY);
    memcpy(uri, s_upstream_uri, uri_cap);
    memcpy(bearer, s_upstream_bearer, bearer_cap);
    xSemaphoreGive(s_config_lock);
}

// Prepare the persistent HTTP handle for `uri`. Returns false when the
// handle could not be initialized (fatal), and sets *retry for a recoverable
// URL reset failure.
static esp_http_client_handle_t upstream_acquire_http(relay_upstream_t *up, const char *uri,
                                                      int attempt, bool *reused_out, bool *retry)
{
    // A transport ticket is scoped to scheme, host and port.  IDF keeps
    // it in the handle even when set_url changes the host, so discard first.
    bool reused = s_http_client && upstream_same_origin(s_http_url, uri);
    *reused_out = reused;
    *retry = false;
    if (s_http_client && !reused) {
        relay_upstream_discard_http(up);
    }
    if (!s_http_client) {
        esp_http_client_config_t http_cfg = up->http_cfg;
        http_cfg.url = uri;
        s_http_client = esp_http_client_init(&http_cfg);
        if (s_http_client) {
            memcpy(s_http_url, uri, sizeof(s_http_url));
        }
    } else if (esp_http_client_clear_response_buffer(s_http_client) != ESP_OK
        || esp_http_client_set_url(s_http_client, uri) != ESP_OK) {
        relay_upstream_discard_http(up);
        ESP_LOGW(TAG, "Failed to set upstream URL (attempt %d/2)", attempt + 1);
        *retry = true;
    } else {
        memcpy(s_http_url, uri, sizeof(s_http_url));
    }
    return s_http_client;
}

static bool upstream_apply_headers(esp_http_client_handle_t http, const char *bearer, int attempt)
{
    esp_err_t auth_clear = esp_http_client_delete_header(http, "Authorization");
    bool headers_ok = (auth_clear == ESP_OK || auth_clear == ESP_ERR_NOT_FOUND)
        && esp_http_client_set_header(http, "User-Agent", "RockCast/0.1") == ESP_OK
        && esp_http_client_set_header(http, "Accept", "*/*") == ESP_OK
        && esp_http_client_set_header(http, "Icy-MetaData", "1") == ESP_OK;
    if (bearer[0]) {
        char authorization[sizeof(s_upstream_bearer) + 16];
        snprintf(authorization, sizeof(authorization), "Bearer %s", bearer);
        headers_ok = headers_ok
            && esp_http_client_set_header(http, "Authorization", authorization) == ESP_OK;
    }
    if (!headers_ok) {
        ESP_LOGW(TAG, "Failed to set upstream headers (attempt %d/2)", attempt + 1);
    }
    return headers_ok;
}

static bool upstream_open_and_fetch(esp_http_client_handle_t http, bool reused, int attempt)
{
    int64_t connect_start_us = esp_timer_get_time();
    esp_err_t open_err = esp_http_client_open(http, 0);
    int64_t connect_ms = (esp_timer_get_time() - connect_start_us) / 1000;
    ESP_LOGI(TAG, "Upstream connect: %lld ms, reused_handle=%d, result=%s",
        (long long)connect_ms, reused, esp_err_to_name(open_err));
    if (open_err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to open upstream connection (attempt %d/2)", attempt + 1);
        return false;
    }
    int64_t header_result = esp_http_client_fetch_headers(http);
    int status = esp_http_client_get_status_code(http);
    if (header_result < 0 || status < 200 || status >= 300) {
        ESP_LOGW(TAG, "Upstream returned HTTP status %d (attempt %d/2)", status, attempt + 1);
        return false;
    }
    return true;
}

static void upstream_retry_delay(int attempt)
{
    if (attempt + 1 < 2 && !relay_stopped()) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

bool relay_upstream_connect(relay_upstream_t *up)
{
    for (int retry = 0; retry < 2; retry++) {
        if (relay_stopped()) {
            return false;
        }
        upstream_reset_headers(up);

        char uri[sizeof(s_upstream_uri)];
        char bearer[sizeof(s_upstream_bearer)] = {0};
        upstream_snapshot_config(uri, sizeof(uri), bearer, sizeof(bearer));

        bool reused = false;
        bool url_retry = false;
        esp_http_client_handle_t http = upstream_acquire_http(up, uri, retry, &reused, &url_retry);
        if (url_retry) {
            continue;
        }
        if (!http) {
            ESP_LOGE(TAG, "Failed to initialize upstream HTTP client");
            return false;
        }
        if (!upstream_apply_headers(http, bearer, retry)) {
            relay_upstream_discard_http(up);
            continue;
        }
        if (esp_http_client_set_timeout_ms(http, up->http_cfg.timeout_ms) != ESP_OK) {
            relay_upstream_discard_http(up);
            continue;
        }
        if (!upstream_open_and_fetch(http, reused, retry)) {
            relay_upstream_discard_http(up);
            upstream_retry_delay(retry);
            continue;
        }
        int status = esp_http_client_get_status_code(http);
        up->http = http;
        up->icy.metadata_interval = up->headers.icy_metaint;
        up->icy.until_metadata = up->headers.icy_metaint;
        esp_http_client_set_timeout_ms(http, 5000);
        ESP_LOGI(TAG, "Upstream HTTP status %d OK (length=%lld chunked=%d type=%s icy-metaint=%u)",
            status,
            (long long)esp_http_client_get_content_length(http),
            esp_http_client_is_chunked_response(http),
            up->headers.content_type[0] ? up->headers.content_type : "?",
            (unsigned)up->headers.icy_metaint);
        return true;
    }
    ESP_LOGE(TAG, "Failed to open upstream connection after retries");
    return false;
}

bool relay_upstream_open_decoder(relay_upstream_t *up)
{
    if (up->dec) {
        return true;
    }
    esp_aac_dec_cfg_t aac_cfg = ESP_AAC_DEC_CONFIG_DEFAULT();
    esp_audio_dec_cfg_t dec_cfg = {
        .type = ESP_AUDIO_TYPE_MP3,
        .cfg = NULL,
        .cfg_sz = 0,
    };
    if (strcasestr(up->headers.content_type, "aac")) {
        // Radio "audio/aac" may contain HE-AAC (aacPlus).
        aac_cfg.aac_plus_enable = true;
        dec_cfg.type = ESP_AUDIO_TYPE_AAC;
        dec_cfg.cfg = &aac_cfg;
        dec_cfg.cfg_sz = sizeof(aac_cfg);
    }
    if (esp_audio_dec_open(&dec_cfg, &up->dec) != ESP_AUDIO_ERR_OK) {
        ESP_LOGE(TAG, "Failed to open upstream audio decoder (type=%d)", dec_cfg.type);
        return false;
    }
    up->dec_type = dec_cfg.type;
    return true;
}

// Pull more compressed audio from the live upstream into the staging buffer.
// Returns bytes appended (0 = nothing available right now) or -1 when the
// session cannot continue.
int relay_upstream_pump(relay_upstream_t *up, uint8_t *scratch, uint8_t *filtered)
{
    size_t room = RELAY_RAW_BUFFER_BYTES - up->raw_len;
    if (room == 0) {
        if (!up->mp3_synced && up->dec_type == ESP_AUDIO_TYPE_MP3) {
            // Staging full of non-audio bytes: slide one byte to keep searching.
            memmove(up->raw, up->raw + 1, --up->raw_len);
            room = 1;
        } else {
            return 0;
        }
    }
    size_t cap = room < RELAY_READ_CHUNK_BYTES ? room : RELAY_READ_CHUNK_BYTES;
    int64_t read_t0 = esp_timer_get_time();
    int rlen = esp_http_client_read(up->http, (char *)scratch, (int)cap);
    s_fstats.read_us += (uint32_t)(esp_timer_get_time() - read_t0);
    if (rlen > 0) {
        size_t audio_len = relay_filter_icy_audio(&up->icy, scratch, (size_t)rlen, filtered, cap);
        memcpy(up->raw + up->raw_len, filtered, audio_len);
        up->raw_len += audio_len;
        s_fstats.in_bytes += audio_len;
        return (int)audio_len;
    }
    if ((rlen == 0 && esp_http_client_is_complete_data_received(up->http)) ||
        (rlen < 0 && rlen != -ESP_ERR_HTTP_EAGAIN && rlen != -ESP_ERR_HTTP_READ_TIMEOUT)) {
        ESP_LOGW(TAG, "Upstream stream ended or read error %d; reconnecting", rlen);
        if (rlen < 0 || esp_http_client_close(up->http) != ESP_OK) {
            relay_upstream_discard_http(up);
        }
        for (int retry = 0; retry < 3 && !relay_stopped(); retry++) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            if (relay_upstream_connect(up)) {
                atomic_fetch_add(&s_upstream_reconnects, 1);
                up->mp3_synced = false;
                ESP_LOGI(TAG, "Upstream stream reconnected");
                return 0;
            }
        }
        return -1;
    }
    if (rlen == 0 || rlen == -ESP_ERR_HTTP_EAGAIN || rlen == -ESP_ERR_HTTP_READ_TIMEOUT) {
        return 0;
    }
    return -1;
}
