#pragma once

// Shared helpers for the DASH-05 Weather screen: condition/reason mapping,
// bounded numeric/timestamp formatting and the internal view entry point.
// Callers are on the LVGL task (or hold the LVGL port lock) unless noted.

#include "rock_gui_internal.h"

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    WEATHER_ICON_UNKNOWN = 0,
    WEATHER_ICON_SUNNY,
    WEATHER_ICON_NIGHT,
    WEATHER_ICON_PARTLY,
    WEATHER_ICON_CLOUDY,
    WEATHER_ICON_FOG,
    WEATHER_ICON_RAIN,
    WEATHER_ICON_SNOW,
    WEATHER_ICON_THUNDER,
    WEATHER_ICON_WIND,
} weather_icon_kind_t;

// Maps a server condition token (any case, '-'/'_' ignored) to an icon kind
// and human-readable label. Never returns a NULL label: empty tokens become
// "Нет данных" and unknown tokens are returned verbatim (bounded by the
// contract to 64 chars, rendered with LV_LABEL_LONG_DOT).
weather_icon_kind_t gui_weather_condition_lookup(const char *token, const char **out_label);

// Returns a human-readable reason for a known server reason/diagnostic code;
// returns the raw code for unknown non-empty input, or NULL for empty input.
const char *gui_weather_reason_text(const char *reason);

// Reason classification used to pick state-card titles (empty/not configured).
bool gui_weather_reason_is_not_configured(const char *reason);
bool gui_weather_reason_is_empty(const char *reason);

// Formats a finite bounded number without trailing zeroes ("1.9", "95", "0").
// Non-finite or implausibly large values render as an em dash instead of
// overflowing or inventing a value.
void gui_weather_format_number(double value, int decimals, char *out, size_t out_len);

// Formats "<number> <unit>" (or just the number when unit is empty) into a
// bounded buffer. Used for every temperature/humidity/wind/precipitation value.
void gui_weather_format_measure(double value, const char *unit, int decimals,
                                char *out, size_t out_len);

// Parses an RFC 3339 timestamp and formats it in local time as "DD.MM HH:MM"
// or, with date_only, "DD.MM". Returns false when the token is malformed.
bool gui_weather_format_timestamp(const char *iso, bool date_only, char *out, size_t out_len);
