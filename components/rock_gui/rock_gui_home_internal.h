#pragma once

// Shared helpers and geometry for the DASH-07 Home sensors screen: reason
// mapping, bounded number/timestamp formatting and source-label fallback. All
// helpers are pure and run on the LVGL task (or under the LVGL port lock) with
// no allocation or I/O.

#include "rock_gui_internal.h"

#include <stdbool.h>
#include <stddef.h>

// Content area inside the DASH-04 shell: 768x281 px (screen y 52..333),
// clearing the persistent player bar (ROCK_TRANSPORT_Y) and tab bar.
#define HOME_CONTENT_W       768
#define HOME_CONTENT_H       (ROCK_TRANSPORT_Y - ROCK_HEADER_HEIGHT - 24) // 281 px
#define HOME_HEADER_H        40
#define HOME_HEADER_GAP      10
#define HOME_BODY_H          (HOME_CONTENT_H - HOME_HEADER_H - HOME_HEADER_GAP) // 231 px
#define HOME_BANNER_H        24
#define HOME_BANNER_GAP      6
#define HOME_GRID_H          (HOME_BODY_H - HOME_BANNER_H - HOME_BANNER_GAP)   // 201 px
#define HOME_CARD_H          96
#define HOME_ROW_GAP         8
#define HOME_CARD_PAD_X      8
#define HOME_CARD_PAD_Y      3
#define HOME_CARD_BORDER     1
#define HOME_CARD_INNER_H    (HOME_CARD_H - 2 * (HOME_CARD_PAD_Y + HOME_CARD_BORDER)) // 88 px
#define HOME_CARD_LABEL_H    22
#define HOME_CARD_VALUE_H    28
#define HOME_CARD_STATUS_H   19
#define HOME_CARD_SOURCE_H   19

// Maps a server Home section reason/diagnostic code to Russian copy; unknown
// non-empty codes fall back to the shared reason mapping or the raw code.
// Never returns NULL for non-empty input; returns NULL for empty input.
const char *gui_home_reason_text(const char *reason);

// Reason classifications used to pick state-card titles and the partial badge.
bool gui_home_reason_is_not_configured(const char *reason);
bool gui_home_reason_is_partial(const char *reason);

// Returns the visible provenance label for a card: the server-provided bounded
// source_label when present, otherwise a human-readable fallback derived from
// the approved source enum (never a native provider ID).
const char *gui_home_source_label(const rock_gui_dashboard_card_t *card);

// Formats a finite card value into a bounded, human-readable number with
// adaptive precision (2/1/0 decimals, trailing zeroes trimmed). Returns false
// and writes "—" for non-finite or out-of-range values instead of inventing a
// number or overflowing the card.
bool gui_home_format_number(double value, char *out, size_t out_len);

// Parses an RFC 3339 section updated_at token and formats local "DD.MM HH:MM"
// (or "—" on malformed input). Returns false when the token is malformed.
bool gui_home_format_timestamp(const char *iso, char *out, size_t out_len);
