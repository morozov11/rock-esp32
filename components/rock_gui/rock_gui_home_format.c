// DASH-07 Home screen text helpers: reason mapping, source-label fallback and
// bounded numeric formatting. Pure functions, no LVGL objects, allocation or
// I/O.

#include "rock_gui_home_internal.h"
#include "rock_gui_weather_internal.h" // shared RFC 3339 timestamp / reason helpers

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define HOME_TOKEN_KEY_MAX 65

typedef struct {
    const char *key;
    const char *text;
} home_reason_entry_t;

// Home-specific overrides; common diagnostics (timeouts, transport errors) fall
// back to the shared weather reason table.
static const home_reason_entry_t s_home_reasons[] = {
    { "partialdata", "часть датчиков недоступна" },
    { "sensorsunavailable", "датчики дома недоступны" },
    { "nohomesensors", "датчики дома не выбраны" },
    { "notconfigured", "датчики дома не выбраны" },
    { "notconfig", "датчики дома не выбраны" },
    { "noconfigured", "датчики дома не выбраны" },
    { "homeassistantnotconnected", "Home Assistant не подключён" },
    { "homeassistantunavailable", "Home Assistant недоступен" },
    { "yandexreconnectrequired", "требуется переподключить Яндекс Дом" },
    { "yandexstorageunavailable", "хранилище Яндекс Дома недоступно" },
    { "yandexunavailable", "Яндекс Дом недоступен" },
    { "yandexnotconnected", "Яндекс Дом не подключён" },
    { "yandexnotconfigured", "Яндекс Дом не настроен" },
    { "staleobservation", "давно не обновлялось" },
    { "empty", "нет датчиков дома" },
    { "nodata", "нет датчиков дома" },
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

const char *gui_home_reason_text(const char *reason)
{
    if (!reason || !reason[0]) return NULL;
    char key[HOME_TOKEN_KEY_MAX];
    normalize_token(reason, key, sizeof(key));
    for (size_t i = 0; i < sizeof(s_home_reasons) / sizeof(s_home_reasons[0]); i++) {
        if (strcmp(key, s_home_reasons[i].key) == 0) return s_home_reasons[i].text;
    }
    return gui_weather_reason_text(reason);
}

bool gui_home_reason_is_not_configured(const char *reason)
{
    if (!reason || !reason[0]) return false;
    char key[HOME_TOKEN_KEY_MAX];
    normalize_token(reason, key, sizeof(key));
    return strstr(key, "notconfig") != NULL || strstr(key, "noconfigured") != NULL ||
           strstr(key, "nohomesensors") != NULL;
}

bool gui_home_reason_is_partial(const char *reason)
{
    if (!reason || !reason[0]) return false;
    char key[HOME_TOKEN_KEY_MAX];
    normalize_token(reason, key, sizeof(key));
    return strstr(key, "partial") != NULL;
}

const char *gui_home_source_label(const rock_gui_dashboard_card_t *card)
{
    if (!card) return "Источник";
    if (card->source_label[0]) return card->source_label;
    switch (card->source) {
        case ROCK_GUI_DASHBOARD_SOURCE_HOME_ASSISTANT:
            return "Home Assistant";
        case ROCK_GUI_DASHBOARD_SOURCE_YANDEX_SMART_HOME:
            return "Яндекс Дом";
        default:
            return "Источник";
    }
}

bool gui_home_format_number(double value, char *out, size_t out_len)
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

bool gui_home_format_timestamp(const char *iso, char *out, size_t out_len)
{
    return gui_weather_format_timestamp(iso, false, out, out_len);
}
