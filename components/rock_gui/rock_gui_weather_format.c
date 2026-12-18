// DASH-05 Weather screen text helpers: condition/reason mapping and bounded
// number/timestamp formatting. Pure functions, no LVGL objects or I/O.

#include "rock_gui_weather_internal.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define WEATHER_TOKEN_KEY_MAX 65

typedef struct {
    const char *key;
    const char *label;
    weather_icon_kind_t kind;
} weather_condition_entry_t;

// Keys are normalized (lowercase ASCII letters/digits only), so "partly-cloudy",
// "partly_cloudy" and "partlyCloudy" all match "partlycloudy".
static const weather_condition_entry_t s_conditions[] = {
    { "sunny", "Ясно", WEATHER_ICON_SUNNY },
    { "clear", "Ясно", WEATHER_ICON_SUNNY },
    { "bright", "Ясно", WEATHER_ICON_SUNNY },
    { "clearnight", "Ясно, ночь", WEATHER_ICON_NIGHT },
    { "night", "Ясно, ночь", WEATHER_ICON_NIGHT },
    { "partlycloudy", "Переменная облачность", WEATHER_ICON_PARTLY },
    { "partly", "Переменная облачность", WEATHER_ICON_PARTLY },
    { "cloudy", "Облачно", WEATHER_ICON_CLOUDY },
    { "overcast", "Облачно", WEATHER_ICON_CLOUDY },
    { "mostlycloudy", "Облачно", WEATHER_ICON_CLOUDY },
    { "fog", "Туман", WEATHER_ICON_FOG },
    { "mist", "Туман", WEATHER_ICON_FOG },
    { "haze", "Туман", WEATHER_ICON_FOG },
    { "rain", "Дождь", WEATHER_ICON_RAIN },
    { "rainy", "Дождь", WEATHER_ICON_RAIN },
    { "shower", "Дождь", WEATHER_ICON_RAIN },
    { "showers", "Дождь", WEATHER_ICON_RAIN },
    { "drizzle", "Морось", WEATHER_ICON_RAIN },
    { "pouring", "Сильный дождь", WEATHER_ICON_RAIN },
    { "lightningrainy", "Гроза с дождём", WEATHER_ICON_THUNDER },
    { "lightning", "Гроза", WEATHER_ICON_THUNDER },
    { "thunderstorm", "Гроза", WEATHER_ICON_THUNDER },
    { "snowyrainy", "Снег с дождём", WEATHER_ICON_SNOW },
    { "snowy", "Снег", WEATHER_ICON_SNOW },
    { "snow", "Снег", WEATHER_ICON_SNOW },
    { "hail", "Град", WEATHER_ICON_SNOW },
    { "sleet", "Снег с дождём", WEATHER_ICON_SNOW },
    { "windy", "Ветер", WEATHER_ICON_WIND },
    { "windyvariant", "Ветер", WEATHER_ICON_WIND },
    { "wind", "Ветер", WEATHER_ICON_WIND },
    { "exceptional", "Особые условия", WEATHER_ICON_UNKNOWN },
};

typedef struct {
    const char *key;
    const char *text;
} weather_reason_entry_t;

static const weather_reason_entry_t s_reasons[] = {
    { "staleobservation", "давно не обновлялось" },
    { "homeassistantnotconnected", "Home Assistant не подключён" },
    { "homeassistantunavailable", "Home Assistant недоступен" },
    { "weathernotconfigured", "погода не настроена" },
    { "notconfigured", "погода не настроена" },
    { "notconfig", "погода не настроена" },
    { "empty", "нет данных о погоде" },
    { "nodata", "нет данных о погоде" },
    { "weatherunavailable", "погода недоступна" },
    { "forecastunavailable", "прогноз недоступен" },
    { "forecaststale", "прогноз устарел" },
    { "subscribetimeout", "сервер не ответил вовремя" },
    { "staletimeout", "давно нет подтверждения сервера" },
    { "ratelimited", "слишком много запросов" },
    { "invalidpayload", "некорректный ответ сервера" },
    { "unchangedmismatch", "рассинхрон данных" },
    { "subscribesendfailed", "не удалось отправить запрос" },
    { "offline", "нет связи с RockServer" },
    { "networkerror", "нет связи с сервером" },
    { "neterror", "нет связи с сервером" },
    { "timeout", "истекло время ожидания" },
    { "httperror", "ошибка сервера" },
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

weather_icon_kind_t gui_weather_condition_lookup(const char *token, const char **out_label)
{
    static const char *s_empty_label = "Нет данных";
    if (!token || !token[0]) {
        if (out_label) *out_label = s_empty_label;
        return WEATHER_ICON_UNKNOWN;
    }
    char key[WEATHER_TOKEN_KEY_MAX];
    normalize_token(token, key, sizeof(key));
    if (!key[0]) {
        if (out_label) *out_label = s_empty_label;
        return WEATHER_ICON_UNKNOWN;
    }
    for (size_t i = 0; i < sizeof(s_conditions) / sizeof(s_conditions[0]); i++) {
        if (strcmp(key, s_conditions[i].key) == 0) {
            if (out_label) *out_label = s_conditions[i].label;
            return s_conditions[i].kind;
        }
    }
    if (out_label) *out_label = token;
    return WEATHER_ICON_UNKNOWN;
}

const char *gui_weather_reason_text(const char *reason)
{
    if (!reason || !reason[0]) return NULL;
    char key[WEATHER_TOKEN_KEY_MAX];
    normalize_token(reason, key, sizeof(key));
    for (size_t i = 0; i < sizeof(s_reasons) / sizeof(s_reasons[0]); i++) {
        if (strcmp(key, s_reasons[i].key) == 0) return s_reasons[i].text;
    }
    return reason;
}

bool gui_weather_reason_is_not_configured(const char *reason)
{
    if (!reason || !reason[0]) return false;
    char key[WEATHER_TOKEN_KEY_MAX];
    normalize_token(reason, key, sizeof(key));
    return strstr(key, "notconfig") != NULL;
}

bool gui_weather_reason_is_empty(const char *reason)
{
    if (!reason || !reason[0]) return false;
    char key[WEATHER_TOKEN_KEY_MAX];
    normalize_token(reason, key, sizeof(key));
    return strstr(key, "empty") != NULL || strstr(key, "nodata") != NULL;
}

void gui_weather_format_number(double value, int decimals, char *out, size_t out_len)
{
    if (!out || out_len == 0) return;
    if (decimals < 0) decimals = 0;
    if (decimals > 2) decimals = 2;
    if (!isfinite(value) || fabs(value) > 99999.9) {
        snprintf(out, out_len, "—");
        return;
    }
    if (fabs(value) < 0.0005) value = 0.0; // avoid "-0"
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%.*f", decimals, value);
    if (decimals > 0 && strchr(tmp, '.')) {
        char *end = tmp + strlen(tmp) - 1;
        while (end > tmp && *end == '0') *end-- = '\0';
        if (*end == '.') *end = '\0';
    }
    snprintf(out, out_len, "%s", tmp);
}

void gui_weather_format_measure(double value, const char *unit, int decimals,
                                char *out, size_t out_len)
{
    if (!out || out_len == 0) return;
    char number[32];
    gui_weather_format_number(value, decimals, number, sizeof(number));
    if (unit && unit[0]) {
        snprintf(out, out_len, "%s %s", number, unit);
    } else {
        snprintf(out, out_len, "%s", number);
    }
}

static bool parse_digits(const char *s, int count, int *out)
{
    int value = 0;
    for (int i = 0; i < count; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        value = value * 10 + (s[i] - '0');
    }
    *out = value;
    return true;
}

static bool parse_rfc3339_epoch(const char *iso, int64_t *out_epoch)
{
    if (!iso) return false;
    int year, month, day, hour, minute, second;
    if (!parse_digits(iso + 0, 4, &year) || iso[4] != '-' ||
        !parse_digits(iso + 5, 2, &month) || iso[7] != '-' ||
        !parse_digits(iso + 8, 2, &day) || (iso[10] != 'T' && iso[10] != 't' && iso[10] != ' ') ||
        !parse_digits(iso + 11, 2, &hour) || iso[13] != ':' ||
        !parse_digits(iso + 14, 2, &minute) || iso[16] != ':' ||
        !parse_digits(iso + 17, 2, &second)) {
        return false;
    }
    if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60) {
        return false;
    }
    const char *p = iso + 19;
    if (*p == '.') {
        p++;
        if (*p < '0' || *p > '9') return false;
        while (*p >= '0' && *p <= '9') p++;
    }
    int offset_minutes = 0;
    if (*p == 'Z' || *p == 'z') {
        p++;
    } else if (*p == '+' || *p == '-') {
        int sign = (*p == '-') ? -1 : 1;
        p++;
        int off_h = 0, off_m = 0;
        if (!parse_digits(p, 2, &off_h) || p[2] != ':' || !parse_digits(p + 3, 2, &off_m)) {
            return false;
        }
        if (off_h > 23 || off_m > 59) return false;
        offset_minutes = sign * (off_h * 60 + off_m);
        p += 5;
    } else {
        return false;
    }
    if (*p != '\0') return false;

    // Howard Hinnant's civil-from-days inverse: days since 1970-01-01.
    int64_t y = year - (month <= 2 ? 1 : 0);
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = era * 146097 + doe - 719468;
    int64_t epoch = days * 86400 + hour * 3600 + minute * 60 + second - offset_minutes * 60;
    *out_epoch = epoch;
    return true;
}

bool gui_weather_format_timestamp(const char *iso, bool date_only, char *out, size_t out_len)
{
    if (!out || out_len == 0) return false;
    int64_t epoch = 0;
    if (!parse_rfc3339_epoch(iso, &epoch)) {
        snprintf(out, out_len, "—");
        return false;
    }
    time_t t = (time_t)epoch;
    struct tm local;
    if (!localtime_r(&t, &local)) {
        snprintf(out, out_len, "—");
        return false;
    }
    if (date_only) {
        snprintf(out, out_len, "%02d.%02d", local.tm_mday, local.tm_mon + 1);
    } else {
        snprintf(out, out_len, "%02d.%02d %02d:%02d",
                 local.tm_mday, local.tm_mon + 1, local.tm_hour, local.tm_min);
    }
    return true;
}
