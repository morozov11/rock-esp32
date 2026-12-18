#pragma once

// Shared helpers and geometry for the DASH-06 PC screen: reason mapping,
// bounded number/timestamp formatting. All helpers are pure and run on the
// LVGL task (or under the LVGL port lock) with no allocation or I/O.

#include "rock_gui_internal.h"

#include <stdbool.h>
#include <stddef.h>

// Content area inside the DASH-04 shell: 768x281 px (screen y 52..333),
// clearing the persistent player bar (ROCK_TRANSPORT_Y) and tab bar.
#define PC_CONTENT_W       768
#define PC_CONTENT_H       (ROCK_TRANSPORT_Y - ROCK_HEADER_HEIGHT - 24) // 281 px
#define PC_HEADER_H        40
#define PC_HEADER_GAP      10
#define PC_BODY_H          (PC_CONTENT_H - PC_HEADER_H - PC_HEADER_GAP)  // 231 px
#define PC_BANNER_H        24
#define PC_BANNER_GAP      6
#define PC_GRID_H          (PC_BODY_H - PC_BANNER_H - PC_BANNER_GAP)     // 201 px
#define PC_CARD_H          96
#define PC_ROW_GAP         8

// Maps a server PC section reason/diagnostic code to Russian copy; unknown
// non-empty codes fall back to the shared reason mapping or the raw code.
// Never returns NULL for non-empty input; returns NULL for empty input.
const char *gui_pc_reason_text(const char *reason);

// Reason classifications used to pick state-card titles and the partial badge.
bool gui_pc_reason_is_not_configured(const char *reason);
bool gui_pc_reason_is_partial(const char *reason);

// Formats a finite card value into a bounded, human-readable number with
// adaptive precision (2/1/0 decimals, trailing zeroes trimmed). Returns false
// and writes "—" for non-finite or out-of-range values instead of inventing a
// number or overflowing the card.
bool gui_pc_format_number(double value, char *out, size_t out_len);

// Parses an RFC 3339 section updated_at token and formats local "DD.MM HH:MM"
// (or "—" on malformed input). Returns false when the token is malformed.
bool gui_pc_format_timestamp(const char *iso, char *out, size_t out_len);
