// DASH-06 PC screen text helpers: PC reason mapping and bounded numeric
// formatting. Pure functions, no LVGL objects, allocation or I/O.

#include "rock_gui_pc_internal.h"
#include "rock_gui_weather_internal.h" // shared RFC 3339 timestamp / reason helpers

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define PC_TOKEN_KEY_MAX 65

typedef struct {
    const char *key;
    const char *text;
} pc_reason_entry_t;

// PC-specific overrides; common diagnostics (timeouts, transport errors) fall
// back to the shared weather reason table.
static const pc_reason_entry_t s_pc_reasons[] = {
    { "partialdata", "часть метрик недоступна" },
    { "sensorsunavailable", "датчики ПК недоступны" },
    { "noconfiguredsensors", "датчики ПК не выбраны" },
    { "notconfigured", "датчики ПК не выбраны" },
    { "notconfig", "датчики ПК не выбраны" },
    { "pcnotconfigured", "датчики ПК не выбраны" },
    { "staleobservation", "давно не обновлялось" },
    { "homeassistantnotconnected", "Home Assistant не подключён" },
    { "homeassistantunavailable", "Home Assistant недоступен" },
};

static void normalize_token(const char *src, char *dst, size_t dst_len)
{
    size_t out = 0;
    if (!dst || dst_len == 0) return;
    if (src) {
        for (const unsigned char *p = (const unsigned char *)src; *p && out + 1 < dst_len; p++) {
            if (isalnum(*p)) dst[out++] = (char)tolower(*p);
        }
    }
    dst[out] = '\0';
}

const char *gui_pc_reason_text(const char *reason)
{
    if (!reason || !reason[0]) return NULL;
    char key[PC_TOKEN_KEY_MAX];
    normalize_token(reason, key, sizeof(key));
    for (size_t i = 0; i < sizeof(s_pc_reasons) / sizeof(s_pc_reasons[0]); i++) {
        if (strcmp(key, s_pc_reasons[i].key) == 0) return s_pc_reasons[i].text;
    }
    return gui_weather_reason_text(reason);
}

bool gui_pc_reason_is_not_configured(const char *reason)
{
    if (!reason || !reason[0]) return false;
    char key[PC_TOKEN_KEY_MAX];
    normalize_token(reason, key, sizeof(key));
    return strstr(key, "notconfig") != NULL || strstr(key, "noconfigured") != NULL;
}

bool gui_pc_reason_is_partial(const char *reason)
{
    if (!reason || !reason[0]) return false;
    char key[PC_TOKEN_KEY_MAX];
    normalize_token(reason, key, sizeof(key));
    return strstr(key, "partial") != NULL;
}

bool gui_pc_format_number(double value, char *out, size_t out_len)
{
    if (!out || out_len == 0) return false;
    if (!isfinite(value) || fabs(value) >= 1000000000.0) {
        snprintf(out, out_len, "—");
        return false;
    }
    double magnitude = fabs(value);
    int decimals = 2;
    if (magnitude >= 100000.0) {
        decimals = 0;
    } else if (magnitude >= 10000.0) {
        decimals = 1;
    }
    if (magnitude < 0.0005) value = 0.0; // avoid "-0"
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%.*f", decimals, value);
    if (decimals > 0 && strchr(tmp, '.')) {
        char *end = tmp + strlen(tmp) - 1;
        while (end > tmp && *end == '0') *end-- = '\0';
        if (*end == '.') *end = '\0';
    }
    snprintf(out, out_len, "%s", tmp);
    return true;
}

bool gui_pc_format_timestamp(const char *iso, char *out, size_t out_len)
{
    return gui_weather_format_timestamp(iso, false, out, out_len);
}
