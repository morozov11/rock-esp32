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
  Mapping `display.show_view(sensor_grid)` to the Home tab was deferred here and
  is implemented in DASH-08 below (legacy overlay path replaced by Home tab).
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

## DASH-06 PC screen

- **Layout and widgets:** `rock_gui_views_pc.c` replaces the PC placeholder with
  a fixed screen inside the DASH-04 shell. Content occupies 768x281 px (screen
  y 52..333), leaving the persistent player bar (y 345..409) and tab bar untouched.
  A 40 px header carries the `ПК` title, `Метрики компьютера` subtitle and the
  section status badge; the 231 px body is a 24 px freshness/info banner, a 6 px
  gap and a 201 px card grid. Six cards (the default server configuration) use a
  3x2 grid at 249x96 px with 10 px column gap; 7-8 cards switch to a 4x2 grid at
  186x96 px with 8 px column gap, so up to `ROCK_GUI_DASHBOARD_MAX_ITEMS` fit
  without clipping or overflow. Larger `item_count` values are clamped to 8.
  All eight card widgets and the state card are created once in `gui_pc_build`;
  refreshes only update text/styles/geometry under the LVGL lock, create no
  objects and perform no network or blocking work.
- **Card content and formatting:** every card shows its server `label` (Inter 18,
  dot-truncated single line), value (Inter 24, switching to Inter 18 for numbers
  longer than 6 characters), `unit` (Inter 14, measured and bounded to half the
  card width with dot truncation) and an explicit per-card freshness/quality
  status line. `rock_gui_pc_format.c` formats finite values with adaptive
  precision (2 decimals below 10000, 1 decimal below 100000, no decimals above,
  trailing zeroes trimmed) so fractional readings like `17.4` and large bounded
  readings like `99999.9` / `999999999` fit the card; non-finite or
  out-of-range (>=1e9) values and missing `has_value` fields render as `—`, never
  as zero. Units come from the server contract (`%`, `°C`, or configured unit),
  and the section `updated_at` RFC 3339 token (including fractional seconds and
  offsets) is formatted as local `DD.MM HH:MM`.
- **Per-card states:** fresh cards show a green dot and `Актуально`; stale cards
  are dimmed (muted label/value) with an amber border, amber dot and `Устарело`;
  unavailable cards hide the unit and show `—` / red `Недоступно`; unknown
  quality shows `—` / amber `Неизвестно`; cached cards while offline are dimmed
  and labeled `Офлайн` (their real unavailable/unknown status is preserved).
  Cards with missing/unknown/unavailable values never display a number or zero.
- **Section states and partial data:** the header badge mirrors the Weather
  style: `Актуально` (green), `Частично` (amber), `Устарело` (amber), `Офлайн`
  (muted), `Загрузка` (amber), `Не настроено` (amber) and `Недоступно` (red).
  The info banner shows `Обновлено: <time> • карточек: N` when fresh,
  `Частично • <reason>` for partial data, `Устарело • <reason>` for stale
  sections/transport state, and `Офлайн • показан сохранённый кэш` offline.
  Partial data is detected from the server `partial_data` reason or any degraded
  card in a fresh section; each card keeps its own real status (fresh/stale/
  unavailable/unknown) while the section is explicitly marked `Частично`. A
  non-`READY` transport or `STALE` section forces the stale presentation even if
  cached cards still say fresh. Loading, unavailable, not configured/empty
  (`no_configured_sensors`/`not_configured`) and offline-without-cache use a
  full-width status card with mapped Russian reason copy (e.g.
  `home_assistant_not_connected` → `Home Assistant не подключён`) and no fake
  measurements; offline with a cached snapshot keeps the cards readable with
  the explicit offline banner and dimming.
- **Shell integration and icons:** only the Home placeholder remains in
  `rock_gui_views_dashboards.c`; `gui_dashboard_views_apply_state` calls
  `gui_pc_apply_state(state)` on every publish (no early-return on the coarse
  state), alongside Weather and the Home badge, so content updates with an
  unchanged global state redraw correctly. The Weather screen, persistent player
  bar, tabs and Home placeholder are unchanged. No new font glyphs were needed:
  state cards reuse the existing Bolt/Wi-Fi/Cross glyphs and cards use colored
  status dots.
- **Diagnostic fixtures and captures:** PC fixtures live in
  `rock_gui_dashboard_debug_pc.c` and are selected through the existing serial
  command `CMD:UI:DASH:<STATE>`: `PC_FULL`/`PC_FRESH`, `PC_PARTIAL`, `PC_STALE`,
  `PC_UNAVAILABLE`, `PC_OFFLINE`, `PC_EMPTY`, `PC_LOADING` and `PC_MAX`.
  Existing Weather fixture names and behavior are untouched. `PC_MAX` exercises
  eight cards, 64+ character Latin/Cyrillic labels, a 15-character unit, large
  and negative values, and a fractional offset timestamp to prove dot-truncation
  and bounded value/unit layout. Golden captures below were taken from the
  ST7701 framebuffer via `CMD:SCREENSHOT` on COM6 after an app-only flash of the
  final build, switching with `CMD:UI:TAB:PC` and injecting each fixture with
  `CMD:UI:DASH:PC_*`. They are **fixture-injected UI states, not live RockServer
  PC delivery**; live Glances/HA verification remains part of DASH-09.
- **Verification:** `cargo test --offline --target x86_64-pc-windows-msvc`
  passed 37 unit tests and 24 device-control contract tests (no Rust changes in
  this step). ESP-IDF 6.1 build succeeded: `build/rock_esp32.bin` is `0x2d6120`
  bytes with `0x519ee0` bytes (64%) free in the smallest app slot. The app image
  was flashed to COM6 at `0x20000` with hash verification and used to capture the
  screenshots.

### DASH-06 golden captures

![PC full/fresh: six default metric cards](dash06-pc-full.png)

![PC partial: fresh, stale, unknown and unavailable cards](dash06-pc-partial.png)

![PC stale: dimmed cached metrics with stale banner](dash06-pc-stale.png)

![PC unavailable: mapped Home Assistant reason](dash06-pc-unavailable.png)

![PC offline: cached metrics marked offline](dash06-pc-offline.png)

![PC empty/not configured](dash06-pc-empty.png)

![PC loading](dash06-pc-loading.png)

![PC max-length text stress: eight cards and large values](dash06-pc-max.png)

## DASH-07 Home sensors screen

- **Layout and widgets:** `rock_gui_views_home.c` replaces the Home placeholder
  with the real smart-home screen inside the DASH-04 shell (the placeholder
  code in `rock_gui_views_dashboards.c` is now only the Weather/PC/Home apply
  dispatcher). Content occupies 768x281 px (screen y 52..333), leaving the
  persistent player bar (y 345..409) and tab bar untouched. A 40 px header
  carries the `Дом` title, `Датчики умного дома` subtitle and section status
  badge; the 231 px body is a 24 px freshness/info banner, a 6 px gap and a
  201 px card grid. Up to six cards (the mixed default) use a 3x2 grid at
  249x96 px with 10 px column gap; 7-8 cards switch to a 4x2 grid at 186x96 px
  with 8 px gap, so all `ROCK_GUI_DASHBOARD_MAX_ITEMS` (8) cards fit above the
  player bar without clipping; larger `item_count` values are clamped to 8.
  Each card has four fixed bounded rows inside 88 px of inner height: server
  `label` (Inter 18, dot-truncated), `value` + `unit` (Inter 24, switching to
  Inter 18 for numbers longer than 6 characters; measured unit capped and
  dot-truncated, with the numeric value given width priority), per-card
  freshness/quality status (colored dot + Inter 14 text) and the source row
  (colored provenance pill + optional `group_label` room/name, dot-truncated).
  All eight card widgets and the state card are created once in
  `gui_home_build`; updates only touch labels/styles/geometry under the LVGL
  lock, create no objects and perform no network or blocking work.
- **Source provenance (HA vs Yandex):** every card always renders its source
  badge, including stale, offline, unknown and unavailable cards. The visible
  text comes from the server `source_label` (`Home Assistant` / `Яндекс Дом`)
  and falls back to the approved source enum (`home_assistant` /
  `yandex_smart_home`) when the label is empty; no native provider IDs, tokens
  or credentials are displayed. Home Assistant cards use a green dot/pill
  accent, Yandex Smart Home cards use the orange accent, and Yandex room/name
  `group_label` is shown next to the pill, so merged lists never hide which
  source produced a value. Mixed, HA-only and Yandex-only fixtures cover both
  sources and the enum fallback.
- **Card content, formatting and missing values:** `rock_gui_home_format.c`
  formats finite values with adaptive precision (2 decimals below 10000,
  1 decimal below 100000, no decimals above, trailing zeroes trimmed) and
  maps reason codes to Russian copy: `no_home_sensors` → датчики дома не
  выбраны, `home_assistant_not_connected` → Home Assistant не подключён,
  `yandex_reconnect_required` → требуется переподключить Яндекс Дом,
  `yandex_storage_unavailable` / `yandex_unavailable` / `partial_data` /
  `stale_observation` / `sensors_unavailable`, plus shared timeout/transport
  diagnostics. Missing `has_value`, non-finite/out-of-range numbers, unknown
  quality and unavailable freshness render as `—` with an explicit
  `Неизвестно`/`Недоступно` status and hide the unit — never as zero or an
  invented value. The section `updated_at` RFC 3339 token is formatted as
  local `DD.MM HH:MM`.
- **Per-card and section states:** fresh cards show a green dot and
  `Актуально`; stale cards are dimmed with an amber border/dot and `Устарело`;
  unavailable cards show `—` / red `Недоступно`; unknown quality shows `—` /
  amber `Неизвестно`; cached cards while offline are dimmed and labeled
  `Офлайн` (real unavailable/unknown statuses are preserved). The header badge
  follows the Weather/PC style: `Актуально`, `Частично`, `Устарело`,
  `Офлайн`, `Загрузка`, `Не настроено`, `Пусто`, `Недоступно`. The banner
  shows `Обновлено: <time> • датчиков: N`, `Частично • <reason>`,
  `Устарело • <reason>`, or `Офлайн • показан сохранённый кэш`. Partial data
  (server `partial_data` or any degraded card in a fresh section) marks the
  section `Частично` while each card keeps its real status. Loading,
  unavailable, empty allowlist/not configured (`no_home_sensors`) and
  offline-without-cache use the full-width status card with mapped copy;
  offline with a cached snapshot keeps the cards readable with explicit
  offline dimming/banner.
- **Shell integration:** `gui_dashboard_views_apply_state` calls
  `gui_weather_apply_state`, `gui_pc_apply_state` and
  `gui_home_apply_state` on every publish (no early-return on the coarse
  state), so Home content updates even when the global state stays READY.
  Weather, PC, the persistent player bar, tab registry/tabs and the existing
  Home fixture-free behavior are unchanged; no new font glyphs were needed
  (state cards reuse Bolt/Wi-Fi/Cross and cards use colored dots/pills).
- **Diagnostic fixtures and captures:** Home fixtures live in
  `rock_gui_dashboard_debug_home.c` and are selected through the existing
  serial command `CMD:UI:DASH:<STATE>`: `HOME_MIXED`/`HOME_POPULATED`/
  `HOME_FULL`, `HOME_HA_ONLY`, `HOME_YANDEX_ONLY`, `HOME_PARTIAL`,
  `HOME_STALE`, `HOME_UNAVAILABLE`, `HOME_RECONNECT`, `HOME_EMPTY`,
  `HOME_EMPTY_PLAIN`, `HOME_OFFLINE`, `HOME_OFFLINE_EMPTY`, `HOME_LOADING` and
  `HOME_MAX`. Existing Weather/PC fixture names and behavior are untouched.
  `HOME_MAX` exercises eight mixed-source cards, long Latin/Cyrillic labels,
  long room/group names and units, large/negative/fractional values and a
  fractional offset timestamp to prove dot-truncation and bounded layout.
  Golden captures below were taken from the ST7701 framebuffer via
  `CMD:SCREENSHOT` on COM6 after an app-only flash of the final build,
  switching with `CMD:UI:TAB:HOME` and injecting each fixture with
  `CMD:UI:DASH:HOME_*`. They are **fixture-injected UI states, not live
  RockServer Home delivery** (HA bridge / Yandex live verification remains
  DASH-09).
- **Verification:** `cargo test --offline --target x86_64-pc-windows-msvc`
  passed 37 unit tests and 24 device-control contract tests (no Rust changes
  in this step). ESP-IDF 6.1 build succeeded: `build/rock_esp32.bin` is
  `0x2d9a20` bytes with `0x5165e0` bytes (64%) free in the smallest app slot.
  The app image was flashed to COM6 at `0x20000` with hash verification and
  used to capture the screenshots.

### DASH-07 golden captures

![Home mixed HA and Yandex populated sensors](dash07-home-mixed.png)

![Home Home Assistant only sensors with enum source fallback](dash07-home-ha-only.png)

![Home Yandex Smart Home only sensors with room groups](dash07-home-yandex-only.png)

![Home partial: fresh, stale, unknown and unavailable cards](dash07-home-partial.png)

![Home stale: dimmed cached readings with stale banner](dash07-home-stale.png)

![Home unavailable: mapped Home Assistant reason](dash07-home-unavailable.png)

![Home unavailable: mapped Yandex reconnect reason](dash07-home-reconnect.png)

![Home empty allowlist/not configured](dash07-home-empty.png)

![Home offline: cached sensors marked offline](dash07-home-offline.png)

![Home loading](dash07-home-loading.png)

![Home max-length text stress: eight mixed-source cards](dash07-home-max.png)

## DASH-08 Remote presentation and voice compatibility

- **Decision (documented in `plan-esp32-dashboards.md`):** `display.show_view(sensor_grid)` and the voice intent `show_sensors` / «покажи датчики» switch the device to the existing persistent Home tab (`ROCK_GUI_TAB_HOME` / `VIEW_HOME`) and render the DASH-07 Home screen from the DASH-03 dashboard snapshot model. No temporary view and no separate legacy overlay are used. Because tabs stay visible/manual-return, “closing a temporary view restores the previous tab/player state” is not applicable; returning to Radio remains a manual tap.
- **Device mapping:** the advertised presentation list and bounds remain `text`, `now_playing`, `sensor_grid` (`max_items: 8`, `max_text_length: 128`) for backwards compatibility. `DisplayView::SensorGrid` still validates the bounded compatibility payload (title, ≤8 cards, 128-char strings, freshness/quality enums) and stores it in `DisplayState` for exact replay equality. `presentation::render` now calls the new `rock_gui_show_home()` instead of the legacy `rock_ui_show_sensor_grid()`. `rock_gui_show_home()` takes the LVGL lock, ensures the shell screen, and calls `gui_switch_tab(ROCK_GUI_TAB_HOME)`, which is a no-op when Home is already active; the legacy `rock_ui_show_sensor_grid` function remains for ABI/legacy callers only.
- **Transport fix found in self-review:** inbound display dispatch checked the obsolete `display.set_view` body name, so canonical `display.show_view`/`display.show_text` commands from RockServer never reached the display parser. Dispatch now uses `device_control::is_display_command_name()` next to the parser and covers both canonical names, restoring `text`, `now_playing` and `sensor_grid` remote commands.
- **Idempotency and replay focus:** `DisplayState::apply_for_presentation` separates state change from render decision. An identical presentation never changes `DisplayState`/revision and never publishes a new state snapshot. For `sensor_grid` an identical replay still invokes the idempotent `presentation::render` → `rock_gui_show_home()` so «покажи датчики» brings Home back even after manual navigation to Radio, Catalog, Weather or PC; `rock_gui_show_home()` checks `gui_active_view() != VIEW_HOME` before calling `gui_switch_tab(ROCK_GUI_TAB_HOME)`, so already-active Home is a no-op without redraw. Identical `text`/`now_playing` replays remain pure no-ops with their previous render paths. Tests cover the decision in `DisplayState`, `text`/`now_playing`/`sensor_grid` idempotency, and the canonical `display-sensor-grid-command-server.json` fixture; the C tab switch itself is verified by the ESP-IDF build (host tests cover the Rust decision logic).
- **Server side (rockserver):** `UserIntent::ShowSensors` still emits the bounded compatibility `display.show_view(view="sensor_grid")` command; dashboard-capable devices with no local manifest sensor entities also resolve (empty compatible `items`), `show_sensors` was added to the structured/deterministic/LLM-safe voice path, and device voice no longer passes `voice.main` as the display context surface. OpenAPI/fixtures/tests were updated without changing the three-view frozen list.
- **Verification:** `cargo test --offline --target x86_64-pc-windows-msvc` passed 42 unit tests and 25 device-control contract tests; ESP-IDF 6.1 build succeeded with `build/rock_esp32.bin` `0x2d96e0` bytes and `0x516920` bytes (64%) free in the smallest app slot. `git diff --check` clean. No hardware flash/live DASH-08 acceptance was performed in this step; live/board verification remains part of DASH-09.

## DASH-03/09 compatibility fix: legacy RockServer and link-indicator blink

- **Symptom (2026-12-18, board on COM6):** the `RockServer` header indicator toggled ON/OFF continuously (about every 2.5 s). A sanitized 30 s serial capture showed 12 `WSS start` / 12 `WSS closed type=0 close=1007` cycles, each session receiving `protocol.error` (`invalid_message` on the server side) and reconnecting after the 200 ms quick retry. The firmware sent a 149-byte `dashboard.subscribe` frame on every session against production `rockplatform.win`, whose deployed revision is E10 `6d6cd06` (pre-DASH-02: it has no `dashboard.subscribe` handler and its unknown-message branch calls `protocol_close(..., "invalid_message", 1007)`). This was a regression introduced by DASH-03 firmware subscribing unconditionally to a server change that was not deployed, not a Wi-Fi/heartbeat/UI-redraw fault: Wi-Fi and heartbeat were healthy and `rock_gui_update_connectivity` was called with `server_connected=false` only after the real socket close.
- **Fix (firmware):** `protocol.welcome` now carries an optional v1 server capability array (`capabilities: ["dashboard"]` on dashboard-capable RockServer). The ESP32 parses it before starting the session (`src/dashboard/protocol.rs::server_supports_dashboard`, `src/firmware/transport/{mod,session}.rs`) and only subscribes when `dashboard` is advertised. Without it the control session stays up with dashboard state `unavailable_server` (or `stale` for a cached snapshot) and sends no subscription; `DashboardClient::tick` never schedules retries for that session. As a fallback, a protocol rejection `invalid_message`/`unsupported_message`/`unknown_message` while the first subscription response is outstanding also disables dashboard delivery for that session (`on_subscribe_unsupported`); `rate_limited`/`invalid_payload` keep the existing bounded retry backoff. On reconnect to a future server that advertises the capability, subscription resumes and reuses the cached ETag. Fixture `welcome-server.json` now includes the capability, and `canonical_hello_and_welcome` asserts that the firmware recognizes it.
- **Fix (rockserver):** added optional `capabilities: ["dashboard"]` to `protocol.welcome` (`src/http/control/protocol.rs`, `src/http/control.rs`), documented it in OpenAPI `ProtocolWelcomePayload` (backward-compatible optional v1 extension) and updated the canonical fixture/README. Old firmware ignores the extra field; the new server still accepts `dashboard.subscribe`. **Deployment remains required:** production is still pre-DASH-02, so dashboard data will stay `unavailable_server` until the committed DASH-01/02/08 server plus this capability field is deployed; the fixed firmware is safe with the current production server meanwhile.
- **Verification:** `cargo test --offline --target x86_64-pc-windows-msvc` passed 44 unit + 25 contract tests in `rock-esp32` (including new capability-gating and legacy-no-subscribe tests) and the full `rockserver` suite (356 lib + 4 cleanup + 9 deploy + 12 device catalog + 4 device dashboard + 1 log guard + 21 OpenAPI + 9 personal sync + 12 search + 8 search eval + 6 voice command + 22 voice stream + 15 STT proxy; 31 PostgreSQL and 5 eval tests ignored) plus strict Clippy; ESP-IDF 6.1 build succeeded with `build/rock_esp32.bin` `0x2d98d0` bytes and `0x516730` bytes (64%) free. After app-only flash to COM6 (NVS/OTA preserved), the final build was observed through `serial` captures spanning uptime 3.4 s to 340.6 s (~5 min 25 s): one `WSS start` (uptime 13.9 s) and `WSS connected` (15.9 s), zero closes/reconnects, 17 `device.heartbeat_ack` frames, one `dashboard disabled: server lacks dashboard capability` log, zero `protocol.error`, zero `dashboard.subscribe` frames, and no reset/panic/watchdog lines. The `RockServer` header stayed stable and the dashboard screens reported `unavailable_server` (legacy server without DASH-02), with playback/catalog/heartbeat paths unaffected.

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
