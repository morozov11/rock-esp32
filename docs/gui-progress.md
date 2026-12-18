# RE-6 Native Station GUI

## Delivered behavior

- The 800x480 native LVGL shell implements Now Playing, bounded catalog browse,
  keyboard search, loading/empty/offline/error states, and touch-sized playback
  and volume controls using the RC-1 palette and geometry.
- Text uses compiled Inter 14/18/24 tables and Hack 16 for the clock and numeric
  volume. Icons are monochrome FontAwesome glyphs; the hidden Voice stub uses
  microphone U+F130. The Voice control remains hidden until RE-7.
- Search has Russian, English, and numeric layouts. All four keyboard rows fit
  on screen and are 52-55 px high. The seven genre chips submit their local text
  as an encoded search query.
- Catalog and search accept at most 20 stations. DeviceStationDto fields, page
  size, response bytes, query length, cursors, tags, and strings are bounded and
  validated before the visible model changes. User query bytes are percent
  encoded as UTF-8.
- A station row emits `station.play_station` with the current device target.
  The UI waits for RockServer's resolved `station.play_stream` command and
  handles terminal `command.result`, failure, timeout, and retry. Touch callbacks
  only enqueue work; HTTP and WebSocket work stays outside the LVGL task.
- The product ticker remains visible. Debug status telemetry is compiled behind
  `CONFIG_ROCK_UI_DEBUG_OVERLAY`, which defaults to `n`. The clock uses the MSK
  timezone after SNTP supplies UTC.
- Bring-up audio/player self-tests are compiled behind
  `CONFIG_ROCK_BRINGUP_TESTS` (default `n`); the verification sequence can be
  enabled explicitly for board acceptance. See `refactoring-audit.md`.

## DASH-04 dashboard shell

- The shell now has four always-visible, touch-sized top-level tabs in the
  bottom bar: `Радио`, `Погода`, `ПК`, `Дом` (48 px high; active tab uses the
  accent fill). Radio is the boot/default tab and owns the existing Now Playing
  and Catalog views; tapping Radio returns to Now Playing in one manual tap and
  there is no idle auto-return. Swipe navigation is still deferred.
- Weather, PC and Home are placeholder pages with an explicit
  `Недоступно` badge and `Ожидание данных` card copy. They reserve the final
  content geometry above the player bar and perform no network I/O.
- The transport bar moved out of Now Playing into the shared shell as the
  persistent player bar. It is visible on Now Playing, Weather, PC and Home,
  shows the station name and playback state, and keeps the existing
  play/pause, stop, volume, Cast, Voice and Catalog controls/events. Catalog
  keeps hiding it to preserve the 236 px list/keyboard area.
- Tab switching only hides/shows existing views under the LVGL lock; it does
  not stop playback, reset catalog/search state, or toggle the keyboard.
  Catalog/favourite responses and queued catalog/favourite events that arrive
  while another tab is active update the hidden Radio view without yanking the
  user back from Weather/PC/Home, and their loading/empty/offline/error overlays
  are radio-gated (`rock_gui_show_radio_overlay`) so they cannot cover the
  active dashboard after a background fetch or tab switch.
- Serial diagnostics: `rock_gui_switch_view()` accepts 0..4 (NP, Catalog,
  Weather, PC, Home), `CMD:VIEW:WEATHER|PC|HOME` mirrors the existing NP/Catalog
  screenshot commands, and `CMD:UI:TAB:WEATHER|PC|HOME|RADIO` triggers tab
  selection. `ui view=` debug lines report `NP|CATALOG|WEATHER|PC|HOME`.
  Mapping `display.show_view(sensor_grid)` to the Home tab remains deferred to
  DASH-08; its existing presentation path is unchanged for now.
- Verification for this step: `cargo test --offline --target x86_64-pc-windows-msvc`
  passed 26 unit tests and 21 device-control contract tests; the ESP-IDF 6.1
  build succeeded (`rock_esp32.bin` `0x2c8970` bytes, 65% app partition free).
  An app-only flash to COM6 was verified, and the golden captures below were
  taken from the ST7701 framebuffer via `CMD:SCREENSHOT` after switching views
  with `CMD:VIEW:*` / `CMD:UI:TAB:*` and opening Catalog and search. Physical
  panel touch verification remains part of DASH-09 hardware acceptance.
- Follow-up review fix: async catalog/favourites overlays use
  `rock_gui_show_radio_overlay()`, which checks the active Radio tab and updates
  under one LVGL lock so background results cannot cover Weather/PC/Home.
  Host tests and the ESP-IDF build were rerun after the fix.

### DASH-04 golden captures

![Radio / Now Playing](dash04-radio.png)

![Catalog with tabs](dash04-catalog.png)

![Catalog search with keyboard and tabs](dash04-catalog-search.png)

![Weather placeholder](dash04-weather.png)

![PC placeholder](dash04-pc.png)

![Home placeholder](dash04-home.png)

## DASH-05 Weather screen

- **Layout and widgets:** `rock_gui_views_weather.c` replaces the Weather placeholder
  with a fixed Weather view inside the DASH-04 shell. Content occupies 768x281 px
  (screen y 52..333), leaving the persistent player bar (y 345..409) and the tab bar
  below untouched. A 40 px header carries the title, subtitle and status badge; the
  231 px body is split into a 344 px current-conditions panel and a 412 px forecast
  panel. Loading, unavailable, not-configured/empty and offline-without-cache states
  use a full-width status card in the same body area. All LVGL objects are created
  once in `gui_weather_build`; refreshes only update labels/styles under the LVGL
  lock, create no objects and perform no network or blocking work.
- **Current conditions:** `rock_gui_weather_apply.c` renders the bounded model from
  `gui_dashboard_state_locked()`: condition label and FontAwesome weather glyph,
  temperature with the server `units_temperature`, humidity (`units_humidity`), wind
  (`units_wind_speed`), and local observation/update times derived from the RFC 3339
  `current_observed_at`/`updated_at` tokens plus a mapped `reason` line. The DASH-01
  contract has no pressure field, so pressure is not invented. Missing values from
  `has_current_*` render as an em dash, never as zero; implausible/non-finite numbers
  also render as an em dash instead of overflowing.
- **Bounded daily forecast:** up to three rows show date, condition glyph/text, high
  and low temperatures (`units_temperature`), and precipitation (`units_precipitation`,
  `Осадки: ...`), using the same `—` placeholder for missing `has_*` fields. The
  current panel and forecast panel carry independent freshness: a fresh current with
  missing/unavailable forecast keeps the current values bright and shows an explicit
  red `Недоступен` / `Прогноз недоступен` state in the forecast panel; a stale
  forecast dims its rows and labels the panel `Устарел` / `Прогноз устарел`. Server
  section status and transport state are combined so a non-`READY` transport or
  `OFFLINE` session forces stale/offline presentation even when the cached section
  still says `fresh`.
- **Status labels and states:** loading (`Загрузка`, amber), fresh (`Актуально`,
  green), stale (`Устарело`, amber), unavailable (`Недоступно`, red), not configured
  (`Не настроено`, amber), empty (`Пусто`, muted) and offline (`Офлайн`, muted).
  Stale/offline current values are dimmed and preceded by an explicit amber banner
  (`Устарело • данные неактуальны` / `Офлайн • показан сохранённый кэш`); the badge,
  banner and muted typography make cached values visibly non-current. Offline with a
  cached snapshot keeps the last values readable; offline without a snapshot shows a
  `Нет связи с RockServer` card. Unavailable cards map server reason/diagnostic codes
  to Russian copy (e.g. `home_assistant_not_connected` → `Home Assistant не подключён`)
  and never show fabricated measurements.
- **Condition/unit mapping:** `rock_gui_weather_format.c` normalizes condition tokens
  (case-insensitive, `-`/`_` ignored) and maps known values: `clear`/`sunny` → `Ясно`,
  `clear-night` → `Ясно, ночь`, `partlycloudy` → `Переменная облачность`, `cloudy`/
  `overcast` → `Облачно`, `fog`/`mist`/`haze` → `Туман`, `rain`/`rainy`/`showers`/
  `drizzle` → `Дождь`/`Морось`, `pouring` → `Сильный дождь`, `lightning`/
  `lightning-rainy`/`thunderstorm` → `Гроза`, `snow`/`snowy`/`hail`/`snowy-rainy` →
  `Снег`/`Град`/`Снег с дождём`, `windy`/`wind` → `Ветер`, `exceptional` →
  `Особые условия`. Unknown non-empty tokens are shown verbatim in a fixed-width
  label with `LV_LABEL_LONG_DOT`, bounded by the 64-char contract limit; empty tokens
  show `Нет данных`. All dynamic labels use fixed widths with dot truncation or
  bounded wrap so maximum condition (64 chars), reason/unit strings and large numbers
  cannot overlap or escape the panels.
- **Fonts/icons:** the Inter 14/18/24 tables were regenerated with the repository's
  existing `lv_font_conv` options plus the degree sign (U+00B0, required for the
  contract `°C`/`°F` temperature units) and nine FontAwesome weather glyphs (sun, moon,
  cloud, cloud-sun, wind, smog, cloud-rain, snowflake, cloud-bolt) merged into
  Inter 18/24; the new macros are in `rock_fonts.h`. Existing icons and text-only PC/
  Home placeholders are unchanged.
- **Diagnostic fixtures and captures:** `CMD:UI:DASH:<STATE>` (`FRESH`, `STALE`,
  `UNAVAILABLE`, `EMPTY`, `OFFLINE`, `LOADING`, `PARTIAL`, `FORECAST_STALE`, `MAX`)
  calls `rock_gui_dashboard_debug.c`, which builds a bounded model in one lazily
  allocated PSRAM block and pins it through a separate diagnostic publish path so a
  live session update cannot race a screenshot; normal firmware never allocates or
  calls this path. Golden captures below were taken from the ST7701 framebuffer via
  `CMD:SCREENSHOT` on COM6 after an app-only flash of the final build. They are
  **fixture-injected UI states, not live RockServer weather delivery**; the header
  connectivity indicators reflect the capture-time link state. Live end-to-end
  weather/HA delivery remains part of DASH-09. Fixture `MAX` uses a 64-char condition
  token, 64-char reason, fractional RFC 3339 timestamps with an offset and large
  bounded numbers to exercise truncation; all stay inside the panels.
- **Verification:** `cargo test --offline --target x86_64-pc-windows-msvc` passed
  37 unit tests and 24 device-control contract tests (no Rust changes in this step).
  ESP-IDF 6.1 build succeeded: `build/rock_esp32.bin` is `0x2d32d0` bytes with
  `0x51cd30` bytes (64%) free in the smallest app slot. The app image was flashed to
  COM6 at `0x20000` with hash verification and used to capture the screenshots.

### DASH-05 golden captures

![Weather fresh: current conditions and 3-day forecast](dash05-weather-fresh.png)

![Weather stale: dimmed values, banner and reason](dash05-weather-stale.png)

![Weather unavailable: mapped Home Assistant reason](dash05-weather-unavailable.png)

![Weather offline: cached snapshot marked offline](dash05-weather-offline.png)

![Weather partial: fresh current with forecast unavailable](dash05-weather-partial.png)

![Weather forecast stale: fresh current with stale forecast rows](dash05-weather-forecast-stale.png)

![Weather empty/not configured](dash05-weather-empty.png)

![Weather max-length text stress](dash05-weather-max.png)

## DASH-03 dashboard data client and cache

- **Transport choice:** the ESP32 subscribes over the existing authenticated
  device-control WebSocket (`dashboard.subscribe`, optional `if_none_match` with
  the last accepted ETag), using the same short-lived device-session bearer token
  already held by the control session (`/api/v1/devices/connect`). RockServer pushes
  `dashboard.snapshot` only when content changes and `dashboard.unchanged`
  otherwise, plus its 60 s periodic resync; snapshot assembly happens off the
  server socket loop. The device does not perform HTTP polling in this step, so
  dashboard refresh adds no blocking REST round trip to the session/offline loops.
  The server's bounded HTTP endpoint (`GET /api/v1/device-control/dashboard` with
  `If-None-Match`/304 and 20 burst / 60 per minute limits) remains available as a
  fallback and is deliberately unused by the firmware.
- **Rust module (`src/dashboard/`):** `model.rs` defines typed snapshot v1 models
  bounded to 8 cards per PC/Home section, 3 forecast periods, 128-char labels,
  64-char condition/reason/timestamp tokens, 16-char units, and 128-char public
  IDs. `parse.rs`/`parse/fields.rs` strictly parse required and nullable fields,
  reject unknown fields, enforce the strong `"sha256:<hex>"` ETag, RFC 3339
  timestamps, finite/range-checked numbers, public card ID patterns (no native
  `sensor.*`/HA/Yandex IDs), unit allowlists, and source-label provenance; every
  rejection is a deterministic `DashboardError` static diagnostic. Limits are
  16 KiB for a snapshot body and 20 KiB for a dashboard frame (oversized bodies are
  rejected before caching). `protocol.rs` builds `dashboard.subscribe` and parses
  `dashboard.snapshot`/`dashboard.unchanged` frames without cloning the payload.
- **Cache, freshness, and states:** one `DashboardClient` state machine keeps only
  the last valid `DeviceDashboardSnapshot` plus local content revision and
  received/confirmed uptime timestamps; each section exposes server
  `status`/`updated_at`/`reason`/`forecast_status` alongside receipt/confirmation
  metadata. A new ETag replaces the cache (old strings are dropped), an unchanged
  ETag or `dashboard.unchanged` only refreshes confirmation, and parse/oversize
  errors preserve the last valid snapshot. GUI-visible states are `loading`,
  `ready`, `stale`, `unavailable`, and `offline`. `ready` becomes `stale`
  after 150 s without a server confirmation; subscription timeout is 30 s;
  rejections/timeouts use bounded resubscribe backoff 5/15/30/60 s and reconnect
  subscribes with the cached ETag. Session loss marks the cache `offline` and
  keeps it for cached display. Starting a new session shows `loading` with no
  cache or `stale` while revalidating an existing cache; `dashboard.unchanged`
  never triggers a content redraw.
- **GUI boundary:** the state machine and conversion run in the Rust device-control
  session task, never the LVGL task. `platform::gui_update_dashboard` calls the new
  additive C API `rock_gui_update_dashboard(const rock_gui_dashboard_model_t *)`;
  the C side copies the fixed-size, explicitly bounded model under the existing
  500 ms LVGL lock into one lazily allocated PSRAM block (one-time allocation,
  no growing history) and maps the state onto the Weather/PC/Home placeholder
  badges (`Загрузка`/`Готово`/`Устарело`/`Недоступно`/`Офлайн`). The publish
  revision advances only on GUI-visible state or content changes, the ABI copy
  uses one reused aligned heap buffer so no ~22 KiB temporary sits on the small
  task stack, and a busy LVGL lock defers the publish to the next tick instead of
  losing the state update. The full stored model and per-section freshness are
  ready for the DASH-05..07 screens without touching network/provider endpoints.
- **Only RockServer:** no ESP32 code calls Home Assistant, Yandex Smart Home,
  weather, or PC endpoints; only the existing authenticated RockServer control
  socket is used. Existing device-control commands, heartbeat/resync, voice,
  catalog/favourites, and playback paths are unchanged.
- **Verification:** `cargo test --offline --target x86_64-pc-windows-msvc`
  passed 37 unit tests (11 new dashboard parse/state tests covering valid,
  malformed, oversized, stale, empty, and reconnect cases) and 24 device-control
  contract tests (3 new dashboard contract tests against canonical RockServer
  fixtures). ESP-IDF 6.1 build succeeded: `build/rock_esp32.bin` is `0x2cdf50`
  bytes with `0x5220b0` bytes (65%) free in the smallest app slot.

## Final audio spectrum

The Now Playing spectrum is the final real-audio implementation. It is not a
placeholder and RE-8 does not replace it.

- The player copies decoded PCM after the ring-buffer read into one of three
  fixed ownership slots. Publishing happens after the ring mutex is released,
  never waits for the analyzer, and allocates no memory.
- A task pinned to Core 0 downsamples stereo to mono, applies a 256-point Hann
  window, and calls the public esp-dsp 1.8.0 APIs `dsps_fft2r_fc32` and
  `dsps_bit_rev_fc32`. There are no handwritten SIMD intrinsics. The existing
  decoder and both player tasks remain on Core 1.
- Sixteen logarithmic FFT bands update at 25 Hz. A mutex protects the amplitude
  array; the LVGL timer uses a zero-wait read. When no fresh PCM is available,
  including pause and stop, amplitudes decay to zero and bars use
  `ROCK_COLOR_BAR_DIM`.
- The frame path uses only static buffers. It performs no heap allocation.
- The decoder remains esp_audio_codec 2.5.0. RE-6 adds no decoder, decoder SIMD,
  or dependency upgrade to 2.6+.

## Golden views

The images below were captured from the ST7701 framebuffer on COM6 after the
final layout fixes. The capture validates the exact 800x480 RGB565 payload and
rejects truncated or interleaved RLE data.

![Now Playing](re6-now-playing.png)

![Catalog](re6-browse.png)

![Search with complete four-row keyboard](re6-search.png)

## Verification record

- Host protocol suite:
  `cargo test --offline --target x86_64-pc-windows-msvc --test device_control_contract`
  passed 14/14. The original 10 tests remain green; added coverage checks
  DeviceStationDto/catalog/search limits, UTF-8 query encoding, and the
  `station.play_station` envelope.
- The standalone C11 snapshot ownership/bounds test passed:
  `PCM snapshot ownership/bounds: PASS`.
- `ninja -C build -j 4` completed with ESP-IDF 6.1. The final application image
  is `0x2369f0` bytes; the smallest app slot has 72% free.
- The application image was written to COM6 at `0x20000` with an app-only flash.
  esptool verified the hash. NVS, OTA data, and the second app slot were not
  erased.
- Boot verified ESP32-P4 revision 1.3, ST7701, GT911, ES8311/I2S, the 256 KiB
  player ring, and `FFT self-check: PASS`. The analyzer reported Core 0,
  256 points, and 25 Hz.
- The final-image RE-5 hardware sequence passed all five sections. Its acceptance
  run reached 52 underruns during the 16 kHz to 44.1 kHz transition, then stayed
  at 52 at every 5-second sample through 30 seconds. Steady-state growth was
  zero, decoder errors were zero, and PSRAM delta was zero.
- During decoded PCM playback, the spectrum task measured 0.355% CPU over the
  sampled interval, with 243 us average cycle time, 1,072 us maximum cycle time,
  3,124 bytes of stack high-water headroom, and a nonzero 0.269 spectrum peak.
  After stop, the measured peak decayed to 0.000 and the bars returned to the dim
  color.
- The host reached `https://alex.vault57.ru/health/ready` with HTTP 200.
  Wi-Fi credential priority was restored to NVS (`Stranger_n5`, 2.4 GHz),
  resolving the 5 GHz association failure on the companion ESP32-C6.
- MbedTLS ECDSA hardware verification was disabled via
  `CONFIG_MBEDTLS_HARDWARE_ECDSA_VERIFY=n`, preventing hardware crypto driver faults
  on the ESP32-P4 v1.3 chip revision and enabling reliable TLS verification of
  Let's Encrypt server certificates.
- SNTP sync wait was bounded to 2 seconds with background synchronization,
  eliminating boot latency stalls.
- Automatic identity invalidation: when RockServer rejects a device session with
  401/403/404 (e.g. after removing the device in the user account), `rock_auth`
  is automatically erased from NVS and a new pairing flow (`provision`) is launched
  immediately on screen.
- Disruptive co-processor hardware reset (`platform::recover` on GPIO54) was
  removed from the network/auth retry path, eliminating spontaneous SDIO bus faults
  and reboot loops.
- Device catalog status (RS-2): verified that server `https://alex.vault57.ru`
  is currently running deployment from 2026-09-07 (`86a695a`); RS-2 endpoints
  (`GET /api/v1/device-control/catalog/stations`) are implemented in `rockserver`
  at commit `4a1612a` and ready for deployment via `deploy/ops-001-d.ps1`. In the
  interim, the device GUI provides pre-seeded offline station fallbacks.
