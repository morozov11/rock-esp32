# ESP32 dashboard screens: Weather, PC, Home - implementation plan

Status: DASH-00..DASH-09 implemented and verified; production now runs the DASH-01/02/08 server commit `52fc5160e9f94cf4b5f5fee893b43ce3c45be9cc` (`readiness=passed`) with HA normalization/allowlist updated. Post-deploy live verification on 2026-12-19 confirmed capability-gated subscription, live Weather/PC/Home delivery and the persistent player on COM6 (new `dash09-postdeploy-*.png` captures; see "Post-deploy live verification" below). Follow-up 2026-12-19 (uncommitted): Home now shows only actual `has_value && ok && fresh` cards (stale/unavailable/unknown hidden, no slot holes, explicit empty/status states) and the paired server change in `rockserver` keeps live-read numeric Yandex cards `fresh`/`ok` regardless of old `updated_at`; final board build `0x2d9bf0` bytes / SHA-256 `73404D4F0A7682AFD33DE343A6C9144DCBF978516437E12E32BA70A3B57416AF` was app-flashed and Home fixtures/live capture were refreshed (see "Home actual-only filtering" below). Physical touch, network-cut/offline, server-restart/reconnect, live voice/remote `display.show_view(sensor_grid)` and audible >0 % volume remain manual/host-fixture-only; the pre-deploy history below is retained as recorded.
Date: 2026-12-19 (first prepared 2026-12-18).
Repositories: `rock-esp32` (device GUI/data/transport) and `rockserver` (aggregation, permissions, device data API).
Related roadmap items: DC-018 (implemented display surface), DC-020/DC-022 (sensor end-to-end and HA entities), DC-030 (weather provider/presentation), DC-036 (async timer/weather E2E).

## Goal

Add four user-visible tabs on the ESP32 display:

1. **Radio** - existing Now Playing and Catalog flows; default screen and main scenario.
2. **Weather** - current conditions and a short forecast.
3. **PC** - key metrics of the owner's computer (CPU, memory, temperature, disks and similar).
4. **Home** - selected smart-home sensors from Home Assistant and/or Yandex Smart Home as available on RockServer.

A persistent compact player stays available on every tab. Switching tabs must not interrupt audio playback.

Hard constraint: the ESP32 talks only to RockServer. It never connects to Home Assistant, Yandex Smart Home, weather APIs, or a PC monitor service directly and never stores their credentials.

## Current baseline

- `rock-esp32/components/rock_gui/rock_gui.c` has a screen registry with only two main views: Now Playing and Catalog. Transport controls currently belong to the Now Playing view.
- `rock-esp32/src/device_control/display.rs` supports `text`, `now_playing`, and `sensor_grid`. `sensor_grid` is bounded to eight cards and is flattened into display strings, so it is not sufficient as a rich multi-screen data model.
- `rock-esp32/components/rock_gui/rock_ui_screens.c` renders `sensor_grid` as an overlay/legacy view rather than a full tab.
- `rockserver` already has the Home Assistant outbound bridge with an explicit allowlist of `sensor.*` entities and one `weather.*` entity, owner scoping, freshness, and browser overview/weather endpoints.
- There is no device-scoped dashboard snapshot API or final typed contract for multi-section weather/PC/home data yet.

## Confirmed decisions (2026-12-18)

1. **Weather source:** use the weather entity that already exists in Home Assistant (`weather.forecast_home_assistant`) and is expected to be broadcast to RockServer by the HA bridge. Do not add a separate weather provider for the first version.
2. **Existing HA inventory:** use the sensors already present in HA, in particular the Glances integration for PC metrics. Exact inventory is recorded below.
3. **Home tab data:** combine HA and Yandex Smart Home sensors, but every item must carry its source so the user can see what came from where. Do not silently merge values without source attribution.
4. **Return to Radio:** manual only. Do not automatically return to Radio after idle; the user returns to the Radio tab explicitly.
5. **Order of work:** implement the tab bar/shell first, then connect data and fill the Weather/PC/Home screens.
6. **Remote/voice sensor presentation (DASH-08):** `display.show_view(sensor_grid)` and the typed voice intent `show_sensors` / “покажи датчики” switch the device to the existing **Home** tab (`ROCK_GUI_TAB_HOME` / `VIEW_HOME`) and use the same DASH-03/07 dashboard snapshot and Home screen. No separate temporary view or legacy sensor-grid overlay is maintained. Because tabs are persistent and returning to Radio is manual, “closing a temporary view restores the previous tab/player state” is not applicable; the user returns to another tab manually.

## Home Assistant inventory on alex-center (observed 2026-12-18)

Home Assistant runs in the `homeassistant` Docker container on `alex-center`; config is under `/var/lib/homeassistant`. It has 56 entities across 8 integrations. Relevant findings:

- **Weather:** `weather.forecast_home_assistant` from the `met` integration (Met.no, device "Forecast"). Current state at inspection: `cloudy`, temperature 1.9 °C, humidity 95 %, pressure 1021 hPa, wind 20.2 km/h, cloud cover 100 %, dew point 1.1 °C, UV 0.4. Daily forecast is available through HA `weather.get_forecasts`.
- **PC:** Glances integration at `192.168.31.77:61208` provides 37 entities. Recommended default PC cards (up to six, configurable):
  - CPU usage: `sensor.192_168_31_77_cpu_usage` (%)
  - CPU temperature: `sensor.192_168_31_77_tctl_temperature` or `_composite_temperature` (°C)
  - GPU temperature: `sensor.192_168_31_77_amd_gpu_gpu_amd0_temperature` (°C)
  - GPU load: `sensor.192_168_31_77_amd_gpu_gpu_amd0_processor_usage` (%)
  - Memory usage: `sensor.192_168_31_77_memory_usage` (%)
  - Root disk usage: `sensor.192_168_31_77_disk_usage` (%)
  Additional available values include `_disk_used` (GiB), `_disk_free` (GiB), `_memory_use` (MiB), `_swap_usage` (%), GPU memory usage, CPU load average, and `wlo1` RX/TX. Some Glances entities are currently `unavailable` (`amn0_rx/tx`, `iwlwifi` temperature, GPU fan speed) and must render as unavailable, not zero.
- **Home / smart-home sensors:** HA currently contains no ordinary room/smart-home sensors. Its non-PC entities are Sun, backup, Met.no weather, person, zone, shopping list, and Google Translate TTS. Yandex Smart Home sensors are not in HA; they exist on the RockServer side and must be combined there.
- **HA → RockServer bridge state:** the `rockserver_bridge` custom component is installed and points to `wss://rockplatform.win/api/v1/integrations/home-assistant/connect`. RockServer recognizes `weather_entity = weather.forecast_home_assistant`, but the current allowlist returns `allowed_sensors = []`. The HA log shows repeated `RockServer bridge disconnected; retrying` messages; earlier logs also recorded `forecast refresh failed`. A direct WSS `integration.hello` probe succeeds and receives `integration.welcome`, so network/auth reach the server, but the live bridge does not currently stay connected long enough to confirm weather delivery. Restoring and live-verifying this bridge is a prerequisite (DASH-00A), not ESP32 work.

## Product defaults and confirmed decisions

- Tab order: `Radio`, `Weather`, `PC`, `Home`. **Tabs/shell are implemented first** (DASH-04) with placeholder screens, before data wiring and final screen content.
- Boot screen: `Radio`. Staying on the active tab is allowed indefinitely; returning to Radio is always a manual one-tap action. No idle auto-return.
- Weather source: the existing HA entity `weather.forecast_home_assistant` via the RockServer HA bridge; includes current conditions and a bounded daily forecast. If the bridge or forecast is unavailable, show stale/unavailable rather than hiding the condition.
- PC data: the existing HA Glances entities listed above, with up to six curated cards per screen; the exact subset is server configurable.
- Home data: a bounded combined list of approved HA sensors and RockServer-side Yandex Smart Home sensors. Each item must expose an explicit source (`home_assistant` or `yandex_smart_home`) plus a human-readable source label; preserve source attribution after merging and deduplication.
- Card limits: at most 8 cards per tab, 128 characters per title/label, bounded numeric formatting and units. Larger lists require scrolling or server-side selection, not an unbounded payload.
- Refresh: server-pushed snapshot updates over the existing authenticated device channel when available, plus a periodic resync (for example every 60 seconds) and explicit `updated_at`/freshness per section. A plain bounded polling endpoint is an acceptable fallback for the first integration.
- Remote presentation: existing `display.show_view(sensor_grid)` and the voice command `покажи датчики` (`show_sensors`) switch to the `Home` tab and use the same Home dashboard data/presentation flow; no separate temporary view or divergent dashboard implementation is maintained.
- Swipe navigation is deferred; the first version must be fully usable through visible tabs.

## Work breakdown

Estimates are rough engineering estimates for one developer.

| ID | Task | Repository | Estimate | Depends on |
| --- | --- | --- | --- | --- |
| DASH-00 | Confirm defaults and freeze the dashboard DTO/transport contract | both | 0.5-1 d | - |
| DASH-04 | Refactor GUI shell first: four tabs, shared navigation, persistent mini-player, placeholder screens | `rock-esp32` | 2-3 d | DASH-00 |
| DASH-00A | Restore and live-verify HA → RockServer weather/sensor bridge delivery | HA on `alex-center`, `rockserver` | 0.5-1 d | DASH-00 |
| DASH-01 | Implement shared read model for weather, PC, and Home sections with source attribution | `rockserver` | 1.5-2 d | DASH-00, DASH-00A |
| DASH-02 | Expose authenticated device-scoped dashboard snapshot and update delivery | `rockserver` | 1 d | DASH-01 |
| DASH-03 | Add ESP32 dashboard data client, validation, cache, and freshness states | `rock-esp32` | 1-2 d | DASH-00, DASH-02 |
| DASH-05 | Implement Weather screen | `rock-esp32` | 0.5-1 d | DASH-03, DASH-04 |
| DASH-06 | Implement PC screen | `rock-esp32` | 0.5-1 d | DASH-03, DASH-04 |
| DASH-07 | Implement Home sensors screen with per-item source labels | `rock-esp32` | 0.5-1 d | DASH-03, DASH-04 |
| DASH-08 | Unify `display.show_view(sensor_grid)` and voice-driven sensor presentation | both | 0.5-1 d | DASH-07 |
| DASH-09 | Verification, hardware acceptance, soak, docs, and release | both | 1-2 d | DASH-02, DASH-05..DASH-08 |

Implementation order: `DASH-00` → `DASH-04` (tabs/shell first, with placeholders) → `DASH-00A` → `DASH-01` → `DASH-02` → `DASH-03` → `DASH-05`/`DASH-06`/`DASH-07` → `DASH-08` → `DASH-09`. DASH-00A and DASH-01 can run in parallel with DASH-04 after the contract is frozen. Total calendar time is roughly 1.5-2 weeks.

## Task details

### DASH-00 - Confirm defaults and freeze the contract

Deliverables:

- Record final answers for the open decisions below in this document or a linked contract note.
- Define a versioned JSON contract for a dashboard snapshot:
  - top-level sections `weather`, `pc`, `home`;
  - per-section `status` (`fresh`, `stale`, `unavailable`), `updated_at`, and optional `reason`;
  - weather current conditions plus bounded forecast periods with explicit units;
  - bounded sensor card items with stable public ID, label, value, unit, `quality`, `freshness`, required `source` (`home_assistant` or `yandex_smart_home`), human-readable `source_label`, and optional `group_label` (for example `PC` or room);
  - no native HA entity IDs, tokens, internal URLs, or secrets in device payloads.
- Define DTO limits and state transitions (`loading`, `ready`, `stale`, `offline`, `empty`).
- Add canonical fixtures shared by both repositories.

Acceptance:

- Contract can represent all four tabs and the existing `sensor_grid` compatibility case.
- Every item carries an explicit source sufficient to distinguish HA, Yandex, and PC/HA-derived data in the UI.
- Every string, array, numeric value, and timestamp has a bound or validation rule.
- No direct provider credentials or native external IDs are required by the device.

### DASH-00A - Restore and live-verify HA → RockServer bridge

Deliverables:

- Diagnose the repeated `RockServer bridge disconnected; retrying` loop and the earlier `forecast refresh failed` warnings on `alex-center`.
- Verify that RockServer receives fresh current weather and daily forecast for `weather.forecast_home_assistant`, and that the owner's allowed `sensor.*` selection (initially the chosen Glances PC entities and any HA home sensors) is stored and visible through the server read path.
- Fix only bridge/selection issues; do not add a second weather provider or direct ESP32 integration.

Acceptance:

- The bridge stays connected through at least one forecast refresh interval and a reconnect test.
- RockServer has fresh weather (current + forecast) and fresh values for the selected HA sensors.
- The live check records which values are fresh versus stale/unavailable; no secrets or credentials are logged.

### DASH-01 - Shared RockServer read model

Deliverables:

- Extract shared server-side reads for weather and allowlisted HA sensors from the existing browser account endpoints instead of duplicating logic in a new handler.
- Build a normalized dashboard snapshot for the owner:
  - weather section from `weather.forecast_home_assistant` delivered by the HA bridge (current conditions and bounded daily forecast; reuse existing freshness/TTL rules);
  - PC section from the configured subset of HA Glances entities (default six listed above);
  - Home section from approved HA sensors and available normalized Yandex Smart Home sensors, with a bounded limit and explicit unavailable/stale states;
  - every returned sensor/item includes its source (`home_assistant` / `yandex_smart_home`) and human-readable source label so merged data never loses provenance.
- Keep account/owner isolation, HA integration allowlist, revocation behavior, and existing stale-cache rules.
- Do not invent zero values for unavailable/unknown measurements.

Acceptance:

- Snapshot is deterministic for a fixed fixture set and contains only approved entities for the requesting owner.
- Mixed HA + Yandex fixtures retain distinct source fields/labels; duplicates are resolved explicitly without erasing the source of the winning value.
- Revoked/disconnected HA integration and missing sensors produce explicit `unavailable`/`stale` states, not fabricated values.
- Unit and contract tests cover fresh, stale, unavailable, partial, empty, foreign-owner, over-limit, and mixed-source cases.
- Response size is bounded and independent of the total number of entities in HA.

### DASH-02 - Device-scoped delivery

Deliverables:

- Add an authenticated device-facing dashboard read/subscribe path on the existing device-control transport (or a tightly bounded fallback endpoint using device-session authentication).
- Include a monotonically increasing revision or ETag so the ESP32 can skip identical snapshots.
- Push updates when an allowed section changes if the transport supports it; otherwise expose bounded polling with explicit cache headers.
- Publish OpenAPI/contract updates and server tests.

Acceptance:

- A valid device session for the owner receives the snapshot; another account, revoked device, or missing device auth is rejected.
- Identical snapshots are idempotent and do not cause needless redraws on the device.
- No secrets, tokens, or native HA/Yandex identifiers appear in payloads or logs.
- Server contract tests cover auth, revision behavior, limits, and error responses.

### DASH-03 - ESP32 dashboard data client and cache

Deliverables:

- Add a Rust dashboard module on the ESP32 side that fetches/subscribes to the snapshot using the existing device session and runs outside the LVGL task.
- Parse the snapshot into typed, bounded Rust models; reject oversized or malformed payloads with a deterministic diagnostic.
- Keep the last valid snapshot in RAM with per-section freshness metadata; handle reconnect, backoff, timeout, and server-unavailable states.
- Publish state changes to the GUI through the existing event queue/thread-safe boundary.
- Add host tests for valid, malformed, oversized, stale, empty, and reconnect cases.

Acceptance:

- Network or server loss never blocks touch input, playback, or LVGL rendering.
- The UI receives explicit states for loading, ready, stale, unavailable, and offline.
- Heap usage is bounded and does not grow across repeated refreshes or failed requests.
- No ESP32 code directly references Home Assistant or Yandex endpoints.

### DASH-04 - GUI shell, tabs, and persistent mini-player

This task is implemented first after DASH-00, before data client and screen content.

Deliverables:

- Extend `rock_gui_view_mode_t`/the screen registry from the existing two views to the four top-level tabs: Radio, Weather, PC, Home. Keep Now Playing and Catalog as part of the Radio flow.
- Add a touch-friendly tab bar with visible tab targets; swipes are deferred until after tabs work and are never the only navigation path.
- Add placeholder Weather, PC, and Home pages with explicit loading/unavailable states so tab navigation, layout, and player persistence can be tested before server integration.
- Move or replicate the compact playback controls into a shared shell/mini-player so station name, playback state, and play/pause remain reachable on every tab.
- Preserve search, keyboard layouts, catalog fetching, favorites, volume controls, and current error/overlay behavior.
- Capture golden screenshots for the new shell and updated Now Playing/Catalog screens.

Acceptance:

- A user can switch all four tabs by touch and return to Radio in one action; no automatic return to Radio occurs after idle.
- Play/pause and current station remain usable on Weather, PC, and Home placeholders.
- Switching tabs does not stop or restart audio, reset the catalog, or open/close the keyboard unexpectedly.
- Existing Now Playing and Catalog acceptance tests remain green; memory/frame measurements stay within the project budget.
- No UI callback performs network I/O or blocking work on the LVGL task.

### DASH-05 - Weather screen

Deliverables:

- Render current conditions from the HA weather entity `weather.forecast_home_assistant` via RockServer (temperature, condition/icon, humidity/pressure/wind if included, update time) and a compact bounded daily forecast (for example 2-3 periods).
- Display section status: loading, fresh, stale, unavailable, empty/not configured, offline.
- Match the existing RockCast palette, fonts, and 800x480 layout constraints.

Acceptance:

- Golden screenshots exist for fresh, stale, unavailable, and offline states.
- Values and units match the server contract; stale or unavailable data is visibly labeled and never shown as current.
- If the current condition is available but the forecast is missing or stale, show the current condition with an explicit partial/forecast-unavailable state.
- Text does not overflow or overlap at maximum allowed lengths.

### DASH-06 - PC screen

Deliverables:

- Render up to six key PC metric cards from the `pc` section (CPU, memory, temperature, disk, etc. as configured).
- Show per-card value/unit/freshness and an overall section status.
- Handle partial data where only some PC sensors are available.

Acceptance:

- Golden screenshots cover full, partial, stale, unavailable, and offline states.
- Large values and long labels remain readable within the bounded card layout.
- No zero/invented value is displayed when a metric is missing or unknown.

### DASH-07 - Home sensors screen

Deliverables:

- Render a bounded grid/list of approved smart-home sensors with label, value, unit, freshness, and a visible source label on every card or explicit source group.
- Combine HA and Yandex sensors in the same view while keeping each item's source distinguishable (`Home Assistant` / `Яндекс Дом`), without exposing provider-native IDs or credentials.
- Handle empty allowlist, partial availability, stale readings, and offline server.

Acceptance:

- Golden screenshots cover populated, empty, stale, unavailable, offline and filtered states.
- When both HA and Yandex sources are present, the user can tell which source each value came from; a merged list does not hide provenance.
- The screen fits the bounded card limit without clipping touch targets or text.

Implementation note (2026-12-19, uncommitted): Home renders only actual cards with `has_value == true && quality == OK && freshness == FRESH`; stale/unavailable/unknown cards are hidden and do not occupy grid slots, and the layout columns are computed from the visible card count (1-3 one row, 4-6 3-column, 7-8 4x2). Visible cards keep label, value+unit, per-card freshness status, source pill and `group_label`. Ready with visible fresh cards shows `Актуально` (no `Частично`); offline cached fresh cards stay dimmed `Офлайн` with the cache banner; transport-stale cached fresh cards stay dimmed `Устарело`. Zero visible cards show explicit status cards: stale section/transport -> `Устарело` / `Нет актуальных датчиков дома` / mapped reason; offline cache without fresh cards -> `Офлайн` / `Нет актуальных датчиков дома`; Ready snapshot with only filtered cards -> `Недоступно` / `Нет актуальных датчиков дома`; loading/unavailable/not-configured/empty/offline-without-cache copy is preserved. Fixtures: `HOME_PARTIAL` (2 fresh of 6), new `HOME_FILTERED` (6 fresh of 8 in a full 3x2 grid), `HOME_STALE` (all stale -> empty stale state), new `HOME_OFFLINE_STALE`, and `HOME_MAX` (8 fresh mixed 4x2 stress). Golden captures `dash07-home-*` and `dash09-home-*` were recaptured on the final build; `dash09-postdeploy-home.png` is the final-build live capture against current production (which at capture time returned four fresh Yandex cards, updated 15:40 local, so only actual readings rendered). Paired server freshness fix: `rockserver` `yandex_entries` keeps live-read finite numeric Yandex properties `fresh`/`ok` regardless of `updated_at` age, keeping valid `updated_at` only as observation metadata so ETags stay stable; not deployed.

### DASH-08 - Remote presentation and voice compatibility

Status: implemented in the working tree (2026-12-18; uncommitted), verification below.

Decision: `display.show_view(view="sensor_grid")` and `show_sensors` / “покажи датчики” switch to the existing Home tab (`ROCK_GUI_TAB_HOME` / `VIEW_HOME`) and render the dashboard-model Home screen from DASH-07. The legacy overlay `rock_ui_show_sensor_grid` is retained only for ABI/legacy callers and is not used by this scenario. The temporary-view option was rejected: tabs are persistent, return to Radio is manual, and there is no temporary view to close, so restoring a previous tab on close is not applicable.

Deliverables:

- Map `display.show_view(sensor_grid)` and the voice intent `show_sensors` / “покажи датчики” to the same Home data/presentation flow.
- Decide and document whether the remote request switches to the Home tab or opens an explicit temporary view that returns to the previous tab.
- Verify `display.show_view` for `text`, `now_playing`, and `sensor_grid` remains idempotent and backwards compatible.
- Update device capability/contract docs if the presentation list or semantics change.

Acceptance:

- A voice/remote “show sensors” request produces visible sensor data regardless of the currently open tab.
- Replaying the same presentation does not redraw or advance state.
- `text` and `now_playing` behavior is unchanged. There is no temporary view under the chosen Home-tab design, so closing-view restoration is not applicable and tab return stays manual.

Implementation notes:

- Device: `DisplayView::SensorGrid` still validates the bounded compatibility payload (title, ≤8 cards, 128-char strings, freshness/quality enums) and keeps it in `DisplayState` for equality/idempotency, but `presentation::render` now calls `rock_gui_show_home()` instead of `rock_ui_show_sensor_grid`. `DisplayState::apply_for_presentation` separates state change from render decision: a changed view updates `DisplayState`/revision and publishes a snapshot; an identical `sensor_grid` replay leaves `DisplayState`/revision untouched and publishes nothing, yet still calls the idempotent `presentation::render` so Home becomes visible again from any manually selected tab (Radio/Catalog/Weather/PC). `rock_gui_show_home()` checks `gui_active_view() != VIEW_HOME` before calling `gui_switch_tab(ROCK_GUI_TAB_HOME)`, so active Home is a no-op without redraw. Identical `text` (`display.show_text`) and `now_playing` replays stay pure no-ops and their render paths are unchanged. The C tab switch is covered by the ESP-IDF build and left for DASH-09 hardware/serial verification; the Rust render-decision logic is covered by host tests.
- Device capability list remains `["text","now_playing","sensor_grid"]` with the same `max_items: 8` and `max_text_length: 128`; only the UI semantics of `sensor_grid` change, preserving existing clients and fixtures.
- Server: `UserIntent::ShowSensors` still resolves to the bounded `display.show_view(view="sensor_grid")` compatibility presentation (bounded cards from local readable sensors when present). Dashboard-capable devices that advertise `display.presentation`/`sensor_grid` without local manifest sensor entities also resolve, producing a valid empty `items` list; the ESP32 then opens Home and renders the authoritative dashboard snapshot. `show_sensors` was added to the structured voice command vocabulary (`VoiceCommandPayload`/result/voice-device result), deterministic Russian/English phrase recognition (`покажи датчики`/`show sensors`), device voice intent mapping, and the LLM interpreter's deterministic safety path; `display.show_view` for existing scenarios is unchanged.

### DASH-09 - Verification, hardware acceptance, and release

Deliverables:

- Rust host tests/contract fixtures in both repositories; run format, Clippy, and test suites.
- Build the ESP-IDF firmware and flash the target board.
- Hardware acceptance on 800x480: touch tab targets, optional swipe behavior, readability, playback while changing tabs, reconnect, stale timeout, server restart.
- Soak test (at least 30 minutes): playback continues, no unbounded heap/PSRAM growth, no new audio underruns, no watchdog resets.
- Update `rock-esp32/docs/gui-progress.md`, `rock-esp32/docs/dc-018-progress.md`, `rockserver/docs/status.md`, and relevant roadmap/task docs.

Acceptance:

- All automated checks pass.
- Physical acceptance is recorded with screenshots/logs and the exact firmware build identifier.
- A device without network still shows cached data with stale/offline labels and keeps local playback/navigation usable.
- Documentation states what is live-verified versus fixture-only.

Implementation/verification notes (2026-12-18):

- Status: completed in the working tree (uncommitted) for what can be verified without deploying the server; live dashboard/weather/PC/Home/voice delivery against the new server is pending deployment.
- Final firmware build identifier: ESP-IDF 6.1 `build/rock_esp32.bin` `0x2d98d0` bytes (2,988,240), SHA-256 `EF487A00932E1200D2E219B4758BE6106D840D15E6938FD762857DA22951B394`, `0x516730` bytes (5,334,832; 64%) free in the smallest app slot (`0x7f0000`). App-only flash to COM6 at `0x20000` verified the hash and preserved NVS/OTA; boot verified 32 MB PSRAM, GT911, ES8311/I2S, 2 MiB PSRAM ring, FFT self-check PASS, `WSS connected`, and the capability gate (`dashboard disabled: server lacks dashboard capability` against production E10 `6d6cd06`).
- Automated checks: `rock-esp32` host tests 44 unit + 25 device-control contract pass; `git diff --check` clean; `cargo fmt --check` still reports pre-existing drift in untouched Rust files and was left unchanged. `rockserver` fmt/strict Clippy/full `cargo test` (356 lib + suites; 31 PostgreSQL + 5 eval ignored), Python `unittest` 6/6, `git diff --check` clean.
- Live hardware acceptance (COM6, 800x480): tab/view callbacks for all four tabs verified via `CMD:UI:TAB:*` + `CMD:METRICS` `ui view=...` and `CMD:VIEW:*` (all 800x480; tab targets 92x48/104x48/72x48/84x48 px). Live station playback against production continued across Weather/PC/Home/Radio switches (`playback=2`, no new underruns during plain switches, `decode_errors=0`, `reconnects=0`, byte counters advancing). Live Weather/PC/Home render explicit `Недоступно`/`unsupported_server` because production lacks DASH-02; the header `RockServer: OK` stayed stable with one connected session and heartbeat ACKs. One underrun was first observed after the heavy 13-screenshot capture sequence (0 before, 1 after); plain tab switching added none.
- Fixture-only evidence: final-build captures for Weather fresh/offline/max, PC full/offline/max, and Home mixed/offline/max via `CMD:UI:DASH:*` confirm readability and no overflow; these are fixture-injected UI states, not live server delivery. Offline/stale UI states and device-without-network behavior are fixture/host-tested only; there is no safe serial command to cut Wi-Fi/control socket without touching network/production, and physical panel touch cannot be automated from the remote serial session.
- Soak (32 minutes, 32 samples at 60 s): live playback stayed active (`playback=2`, `ui view=NP` all samples) with zero resets/panics/watchdog, `decode_errors=0`, `reconnects=0`, tasks=26, heap 27,528,471 -> 27,525,195 B (-3,276 B), internal free 148,615–152,219 B, PSRAM free ~27,376,532 B stable (one transient recovered dip), FPS timer 21–24, spectrum CPU 1.15–1.38%, `stack_free=3132` B, one boot WSS session with 124 heartbeat ACKs and 0 closes/protocol errors. Residual: `underruns` 1 -> 3 at uptime 667.5 s and 1819.2 s after slow ring drains on the live stream/network path; hysteresis refilled 262,144 bytes and playback continued (~1.1 s), plain tab switching added none. Strict no-new-underrun soak criterion is not met; pre-existing audio/stream-pacing follow-up recommended.
- Remote/voice compatibility: no serial trigger exists for `display.show_view`/`show_text`/`now_playing`/voice; canonical dispatch, idempotency, `sensor_grid` Home focus, and `text`/`now_playing` no-regression are covered by host/contract tests. Live sensor-grid/voice acceptance requires the DASH-01/02/08 server plus capability field deployed through OPS-001-D.
- Remaining: deploy committed DASH-01/02/08 server (after user approval, clean commit + OPS-001-D); sync updated HA `normalization.py` to `alex-center` and configure the six Glances PC sensors in the production allowlist (currently only weather + three temperature sensors); then run live weather/PC/Home/voice acceptance and physical touch/offline checks.

DASH-09 follow-up (2026-12-19, uncommitted, docs/hardware evidence):

- Station-name bug: `station.play_stream` from RockServer carries `station.name` (`StationPresentation`, production since RS-9), but the ESP32 parser only checked legacy flat `station_name`/`display_name`/`title` fields and ignored `station.name`, so a direct `CMD:UI:STATIONID` (no catalog page cached) displayed the station id in Now Playing/mini-player. Parser now reads bounded `station.name` (1..128 chars) with bounded flat aliases, caches the name and displays `RadCap - Black Death Metal` on COM6 at volume 0% (screenshot `dash09-followup-radio-name.png`). No server/OpenAPI change required.
- Audio underruns: the DASH-09 soak's 1 -> 3 underruns were reproduced/root-caused to the PCM speaker-tap token bucket integer truncation in `components/rock_source/rock_source.c` (`~264 B/s` measured PCM ring drain while feeder delivered realtime 43.06 fps / ~192 KB/s and sink consumed ~192 KB/s). Fixed with fixed-point `bytes * 1e6` budget accumulation; repeat hardware soak (`60` samples at 30 s, 1,775.8 s span, uptime 76.8-1,852.8 s) stayed `playback=2`/`NP`/volume 0%, `underruns 1 -> 1` (single pre-soak counter from the initial screenshot capture, no new underrun), `decode_errors=0`, `reconnects=0`, tasks 26, RSSI -43 dBm, heap 27,556,343 -> 27,557,543 B, internal 152.1-153.8 KB; PCM ring 242,536-244,840 B with slope -0.45 B/s vs -264 B/s baseline, PCM 192,012.5 B/s matching feeder 192,012.3 B/s (355 windows, 43.069 fps avg, no slow window), 117 heartbeat ACKs, no reset/panic/watchdog/protocol error.
- Follow-up build/checks: `build/rock_esp32.bin` `0x2d9ab0` bytes (2,988,720), SHA-256 `4DB1353175ED09686B0D7246214E73E66C8576E2B405FF83D739F99193140724`, `0x516550` (64%) free; app-only COM6 flash at `0x20000` preserved NVS/OTA; host tests 45 unit + 25 contract; docs include `dash09-followup-radio-name.png` and `docs/device-control.md` station-name contract note.

Post-deploy live verification (2026-12-19, production `52fc5160e9f94cf4b5f5fee893b43ce3c45be9cc`):

- **Server/HA:** production deployed `52fc516` (`status=succeeded`, `readiness=passed`, image `sha256:40061ef4...`, catalog `2026.08.2-mobile.1` 16,825); `GET /health/ready` 200. HA `normalization.py` synced and SHA-256 verified `7ba385a4...`; owner allowlist updated without key rotation via authenticated selection endpoint (HTTP 204) to weather + six Glances PC sensors; bridge reconnected 12:07:25 UTC and stayed fresh (`connected=true`, `online=true`, six sensors fresh, weather cloudy 1.8 °C / 96 % / 15.1 km/h / 6 forecast periods fresh; one expected reconnect warning on epoch change, no repeated errors >19 min including 15-minute forecast refresh).
- **Live board capture (COM6, HEAD `2877460`, build `0x2d9ab0` bytes / 2,988,720 B, SHA-256 `4DB1353175ED09686B0D7246214E73E66C8576E2B405FF83D739F99193140724`, already flashed):** clean esptool watchdog-reset capture 12:19:52-12:23:30 UTC (~3.4 min) showed one `WSS start`/`WSS connected`, zero closes/reconnects, zero `protocol.error`, no capability-disabled log, five boot frames sent (including `dashboard.subscribe`), four `dashboard.snapshot` deliveries (no `dashboard.unchanged` because content changed), ten heartbeat ACKs, `RockServer: OK` stable. Volume stayed 0 % (<= 5 %, no `VOL+`); playback stayed `playback=2` in all samples and final Weather/PC/Home/Radio checks, `decode_errors=0`, `reconnects=0`, station name `RadCap - Black Death Metal` correct. One PCM ring underrun counter increment (0 -> 1 at ~134 s) was absorbed by hysteresis refill; playback continued.
- **Live vs fixture-only:** live on the board: capability-gated subscribe, snapshot push, Weather fresh (1.8 °C cloudy, 96 %, 15.1 km/h, 3-day forecast), PC fresh six cards (CPU 2.1 %, CPU temp 45 °C, GPU temp 45 °C, GPU load 0 %, memory 10.9 %, disk 20.1 %), Home stale (`stale_observation`, eight Yandex Smart Home cards with `Яндекс Дом` source labels and room groups), persistent player/tab switching and station name — screenshots `docs/dash09-postdeploy-weather.png`, `docs/dash09-postdeploy-pc.png`, `docs/dash09-postdeploy-home.png`, `docs/dash09-postdeploy-radio.png` at 15:20 local. The server `/api/v1/browser/dashboard` at 12:24 UTC matched: weather fresh (3 forecast periods, units °C/%/km/h/mm), PC fresh six cards with Home Assistant source/PC group, Home stale (`updated_at=11:34:12Z`, `stale_observation`) with eight Yandex items; earlier 12:07 UTC Home was `fresh`/`partial_data` with mixed fresh/stale cards. Pre-deploy `dash09-*-live.png` captures remain as historical `unsupported_server` evidence.
- **Not live-verified / follow-ups:** physical GT911 touch, network-cut/offline navigation, live server-restart/reconnect, live voice/remote `display.show_view(sensor_grid)`, audible playback > 0 % (volume kept 0 %), Yandex Home refresh. One earlier pre-verification reboot produced a device-state revision collision (`device.resync_requested` + close 1008, automatic reconnect ~2 s); the clean-boot capture above had zero closes/reconnects/protocol errors, and this pre-existing device-state revision-reset/projection corner case is a non-dashboard follow-up. HA logs one reconnect warning on selection-epoch change only.

Home actual-only filtering follow-up (2026-12-19, uncommitted):

- **Firmware behavior/files:** `components/rock_gui/rock_gui_home_apply.c` now filters Home cards by `has_value == true && quality == OK && freshness == FRESH` before layout/rendering; stale/unavailable/unknown cards are hidden and leave no grid holes, with layout computed from visible count. Empty states: stale/transport with no fresh cards -> `Устарело` / `Нет актуальных датчиков дома` / mapped reason; offline without cached fresh cards -> `Офлайн` / `Нет актуальных датчиков дома`; Ready with all cards degraded -> `Недоступно` / `Нет актуальных датчиков дома`; existing loading/unavailable/not-configured/plain-empty/offline-no-cache copy is unchanged. Ready with visible fresh cards uses `Актуально` (degraded hidden cards no longer force `Частично`); global Stale/Offline keep `Устарело`/`Офлайн`; offline cached fresh cards keep dimmed cards + `Офлайн • показан сохранённый кэш`, transport-stale cached fresh cards keep dimmed `Устарело`. `components/rock_gui/rock_gui_dashboard_debug_home.c` adds `HOME_FILTERED` and `HOME_OFFLINE_STALE`; `HOME_PARTIAL` demonstrates 2-of-6 fresh filtering, `HOME_STALE` the stale empty status card, `HOME_MAX` the 8-fresh 4x2 stress; Weather/PC/Radio/player paths untouched.
- **Screenshots/fixtures (final build on COM6, volume 0 %, no `VOL+`):** recaptured `docs/dash07-home-{mixed,ha-only,yandex-only,partial,stale,unavailable,reconnect,empty,offline,loading,max}.png`, added `docs/dash07-home-filtered.png` and `docs/dash07-home-offline-stale.png`, refreshed `docs/dash09-home-{mixed,offline,max}.png`, and replaced `docs/dash09-postdeploy-home.png` with the final-build live capture (four fresh Yandex cards, updated 15:40 local, shown as `Актуально`; the earlier 15:20 stale eight-card description remains historical record). Live stale-to-empty rendering was not observed on production at capture time because its Yandex snapshot was recent; the stale empty state is covered by `HOME_STALE`/`HOME_OFFLINE_STALE` fixtures and will be re-checked live after the paired server freshness fix is deployed.
- **Paired server change (`C:\repos\rockserver`, uncommitted, not deployed):** Yandex Smart Home cards in the dashboard snapshot stay `fresh`/`ok` for finite numeric properties returned by the live server read regardless of old `property.updated_at`; `updated_at` is retained only as observation metadata so ETags remain stable; missing/invalid timestamps leave metadata empty instead of substituting server time. Stale coverage remains through stale HA home sensors/section and the stale fixture now uses a stale Home Assistant home card.
- **Checks/build:** ESP-IDF 6.1 `build/rock_esp32.bin` `0x2d9bf0` bytes (2,989,040 B), SHA-256 `73404D4F0A7682AFD33DE343A6C9144DCBF978516437E12E32BA70A3B57416AF`, smallest app slot `0x516410` bytes (64 %) free; app-only COM6 flash at `0x20000` verified hash and preserved NVS/OTA; volume stayed 0 %, no `VOL+`. `cargo test --offline --target x86_64-pc-windows-msvc` 45 unit + 25 device-control contract tests pass; `git diff --check` clean. Server side: `cargo fmt --check`, strict clippy, full `cargo test` (359 lib + suites; 31 PostgreSQL and 5 eval ignored), OpenAPI contract tests, `git diff --check` pass. No commits/pushes/deployments or production/HA/allowlist changes were performed at that step.

Post-deploy live verification of the Yandex freshness fix (2026-12-19, production `53e533b74228544c0c1f42f296919405a86afba0`, `status=succeeded`/`readiness=passed`, image `sha256:6333e66183b7ed34f88074bc69fbb2688d60a41988897c02b2ef8ec4412a7fb2`):

- **Server:** owner `GET /api/v1/browser/dashboard` returned `home status=fresh`, no reason, `updated_at=2026-12-19T12:40:30Z`, all eight `Яндекс Дом` cards `fresh`/`ok` (Кухня: Влажность 30 %, Заряд батареи 100 %, Мощность 8.7 Вт, Напряжение 220 В, Сила тока 0.07 А, Температура 24.7 °C, Уровень сигнала 91 %; Спальня: Влажность 54 %); provider sensors included old `updated_at=2022-12-20T01:14:27Z` and `2024-10-28T09:03:25Z` and no-timestamp socket values, all still `fresh`/`ok`. Weather fresh (cloudy 1.9 °C, 96 %, 15.1 km/h, 3-day forecast); PC fresh/`partial_data` (CPU 1.7-2.4 %, CPU temp 45 °C, GPU temp 45 °C, Memory 10.9-11.0 % fresh; GPU load 0 % and Disk 20.1 % stale from 12:04:52Z HA observations). Temporary browser/native sessions deleted immediately; device endpoint ETag `"sha256:6d567e6b..."`/revision 6 stable across 1.5 s with `If-None-Match` -> 304, `?owner=1` -> 400, unauth -> 401.
- **Board (COM6, HEAD `e489ac8`, already-flashed build `0x2d9bf0`, no re-flash):** cleared a leftover `CMD:UI:DASH:*` fixture pin (`s_debug_hold`, synthetic `99999.9` values) via standard esptool watchdog-reset reboot (no erase, NVS preserved). Clean-boot capture (uptime 0-302 s) showed one `WSS start`/`WSS connected`, zero closes/reconnects/protocol errors, no `dashboard disabled`, initial + 60-second resync `dashboard.snapshot` frames, 6 heartbeat ACKs in the final 65 s window, `RockServer: OK` stable, volume 0 % (no `VOL+`). New screenshot `docs/dash09-postdeploy-home-fresh.png` shows Home `Актуально`, `Обновлено: 19.12 16:22 • датчиков: 8`, all eight `Яндекс Дом` cards `Актуально` with Кухня/Спальня groups (Влажность 29 %, Заряд 100 %, Мощность 8.7 Вт, Напряжение 220 В, Сила тока 0.07 А, Температура 24.6 °C, Сигнал 91 %, Влажность 54 %); Weather fresh; PC partial with GPU load/Disk `Устарело` matching server; Radio/catalog/player smoke `181.FM — Classic Buzz` playing (`Garbage - Special (Pop Mix)`, `playback=2`, counters advancing, `decode_errors=0`, `reconnects=0`, one startup pre-roll underrun 0->1 absorbed by hysteresis) then STOP restored stopped state (`playback=4`) at volume 0 %. Previous `dash09-postdeploy-{weather,pc,home,radio}.png` and other screenshots were preserved.
- **Residual:** PC GPU load/Disk remain stale until HA refreshes those observations; diagnostic fixture pin blocks live dashboard updates until reboot (expected fixture behavior); physical touch, network-cut/offline, live server restart/reconnect, live voice/remote presentation and audible >0 % volume remain unverified; docs only, no commits/pushes; `git diff --check` clean; no secrets in docs/logs.

## Global acceptance criteria

- Four tabs are reachable by touch; Radio remains the default and primary flow. Return to Radio is manual only.
- The persistent player works on every tab; changing tabs never interrupts audio.
- All displayed data comes from RockServer; no ESP32-to-HA/Yandex/weather/PC direct traffic exists.
- Home data can combine HA and Yandex sensors while every item still shows its source.
- Fresh, stale, unavailable, empty, and offline states are distinguishable for every section.
- No direct provider credentials, native HA entity IDs, or uncontrolled payloads are transmitted to the device or written to logs.
- Existing Now Playing, Catalog, search, keyboard, voice, and `display.show_view` behavior has no regressions.
- Memory, CPU, frame rate, and audio stability stay within the existing project budgets over a soak run.

## Out of scope for this phase

- Direct Home Assistant or Yandex integration on ESP32.
- Controlling switches/lights/actuators from the dashboard (read-only sensors only).
- A user-facing dashboard editor or arbitrary widget layout.
- Arbitrary number of sensor cards or unbounded lists.
- Adding a separate weather provider: MVP uses the existing `weather.forecast_home_assistant` from Home Assistant.
- Swipe-based navigation in the first version (visible tabs first).

## Decisions closed in DASH-00

- [x] Layout/order/default: four tabs `Radio`, `Weather`, `PC`, `Home`; boot on `Radio`.
- [x] Return after idle: manual only; no auto-return.
- [x] Weather source: existing HA entity `weather.forecast_home_assistant` via the HA → RockServer bridge.
- [x] PC metrics: existing HA Glances sensors; default six cards listed above, configurable.
- [x] Home tab: combines HA and Yandex sensors with required per-item source attribution.
- [x] Order: tabs/shell first (DASH-04), then data and screen content.
- [x] Swipe navigation: deferred; tabs first.
- [x] Refresh transport: push over the existing device channel via `dashboard.subscribe` with `if_none_match`, plus the server's 60 s periodic resync; the bounded HTTP `If-None-Match`/304 endpoint remains a server fallback (DASH-03 subscribes over the existing authenticated control WebSocket only when `protocol.welcome` advertises server capability `dashboard`, so legacy servers are never sent an unknown message that closes the socket).
- [x] Confirm whether `display.show_view(sensor_grid)` switches to the Home tab or opens a temporary view: it switches to the Home tab (`ROCK_GUI_TAB_HOME` / `VIEW_HOME`) and uses the DASH-07 Home flow; no temporary view is used, so closing-view restoration is not applicable and returning to Radio remains manual (DASH-08).

## Risks and mitigations

- **Legacy server without DASH-02 (live finding 2026-12-18; resolved 2026-12-19):** the old production (`rockplatform.win`, E10 `6d6cd06`) did not know `dashboard.subscribe` and closed the control socket with `protocol.error` `invalid_message` / close 1007, which made DASH-03 firmware reconnect in a ~2-3 s loop and blink `RockServer` in the header. Fixed by advertising `capabilities: ["dashboard"]` in `protocol.welcome` on the dashboard-capable RockServer and subscribing only when that capability is present; without it the ESP32 stays connected with dashboard state `unavailable_server` (or `stale` for cached data). Production now runs `52fc516` with the capability and live post-deploy verification passed (one `WSS connected`, accepted subscription, pushed snapshots, zero closes/protocol errors).
- **HA bridge delivery is currently unhealthy (resolved 2026-12-18/19):** the bridge repeatedly logged `disconnected; retrying` and the allowlist reported zero sensors; earlier logs had forecast refresh failures. DASH-00A fixed the bridge heartbeat/ping handling and post-deploy `normalization.py` + allowlist rollout restored fresh six-sensor + weather/forecast delivery (`connected=true`, `online=true`); keep stale/unavailable states visible for genuinely stale sources (e.g. aged Yandex Home data).
- **GUI refactor regressions:** transport controls move out of Now Playing. Mitigation: land DASH-04 (tabs first) behind a clean view registry, keep golden screenshots and run existing Now Playing/Catalog checks after every step.
- **Server data model churn:** browser endpoints may not be shaped for devices. Mitigation: freeze DTO in DASH-00 and reuse shared server services instead of copying endpoint logic.
- **Source ambiguity in merged Home data:** HA and Yandex values could look alike. Mitigation: required `source`/`source_label` per item, visible source grouping/labels, and mixed-source contract fixtures.
- **Missing or unavailable PC metrics:** some Glances entities are already `unavailable`. Mitigation: validate selected entities in DASH-00A/DASH-01 and render unavailable states rather than zero.
- **Stale data shown as live:** risk of misleading values. Mitigation: contract-level freshness per section and mandatory UI labels for stale/unavailable states; the Home tab hides non-fresh/unavailable/unknown cards and shows explicit no-current-sensors status cards when nothing actual remains (while preserving dimmed offline/stale cached fresh cards and source attribution).
- **Memory pressure on ESP32:** large JSON or LVGL objects. Mitigation: bounded payload/card limits, PSRAM budget check, stream/parse without allocations on the LVGL task, soak test.
