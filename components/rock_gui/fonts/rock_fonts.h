#pragma once

#include "lvgl.h"

extern const lv_font_t font_inter_14;
extern const lv_font_t font_inter_18;
extern const lv_font_t font_inter_24;
extern const lv_font_t font_hack_16;

// FontAwesome icons merged into Inter font (UTF-8 strings)
#define ROCK_ICON_PLAY       "\xEF\x81\x8B" // U+F04B
#define ROCK_ICON_PAUSE      "\xEF\x81\x8C" // U+F04C
#define ROCK_ICON_STOP       "\xEF\x81\x8D" // U+F04D
#define ROCK_ICON_SEARCH     "\xEF\x80\x82" // U+F002
#define ROCK_ICON_MIC        "\xEF\x84\xB0" // U+F130 (microphone per center directive)
#define ROCK_ICON_CROSS      "\xEF\x80\x8D" // U+F00D
#define ROCK_ICON_BOLT       "\xEF\x83\xA7" // U+F0E7
#define ROCK_ICON_WIFI       "\xEF\x87\xAB" // U+F1EB
#define ROCK_ICON_ARROW_LEFT "\xEF\x81\xA0" // U+F060
// Weather glyphs (DASH-05), merged into the Inter 18/24 tables.
#define ROCK_ICON_WEATHER_SUN        "\xEF\x86\x85" // U+F185
#define ROCK_ICON_WEATHER_MOON       "\xEF\x86\x86" // U+F186
#define ROCK_ICON_WEATHER_CLOUD      "\xEF\x83\x82" // U+F0C2
#define ROCK_ICON_WEATHER_CLOUD_SUN  "\xEF\x9B\x84" // U+F6C4
#define ROCK_ICON_WEATHER_WIND       "\xEF\x9C\xAE" // U+F72E
#define ROCK_ICON_WEATHER_FOG        "\xEF\x9D\x9F" // U+F75F
#define ROCK_ICON_WEATHER_RAIN       "\xEF\x9C\xBD" // U+F73D
#define ROCK_ICON_WEATHER_SNOW       "\xEF\x8B\x9C" // U+F2DC
#define ROCK_ICON_WEATHER_THUNDER    "\xEF\x9D\xAC" // U+F76C
