# ESP32 dashboard screens: Weather, PC, Home - implementation plan

Status: planned, not started.
Date: 2026-12-18.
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

## Proposed product defaults

These are defaults for implementation; confirm them in DASH-00 if any should change.

- Tab order: `Radio`, `Weather`, `PC`, `Home`.
- Boot screen: `Radio`. After idle, stay on the active tab; the user can always return to Radio with one tap.
- Weather source for MVP: the selected `weather.*` entity from the existing Home Assistant bridge, including current conditions and a bounded daily forecast. No additional public weather API key is required for the first version.
- PC data: a curated list of up to six `sensor.*` entities exposed by Home Assistant (for example CPU load, CPU temperature, memory usage, root disk usage). If those entities do not exist in HA, exposing them in HA via Glances/system monitoring is a prerequisite, not ESP32 work.
- Home data: a bounded combined list of approved HA sensors and already normalized Yandex Smart Home sensors, deduplicated and labeled by source. Start with read-only sensors only.
- Card limits: at most 8 cards per tab, 128 characters per title/label, bounded numeric formatting and units. Larger lists require scrolling or server-side selection, not an unbounded payload.
- Refresh: server-pushed snapshot updates over the existing authenticated device channel when available, plus a periodic resync (for example every 60 seconds) and explicit `updated_at`/freshness per section. A plain bounded polling endpoint is an acceptable fallback for the first integration.
- Remote presentation: existing `display.show_view(sensor_grid)` and the voice command `покажи датчики` switch to the `Home` tab or show the same Home data as an explicit temporary view; do not maintain a second divergent dashboard implementation.

## Work breakdown

Estimates are rough engineering estimates for one developer.

| ID | Task | Repository | Estimate | Depends on |
| --- | --- | --- | --- | --- |
| DASH-00 | Confirm product defaults and freeze the dashboard DTO/transport contract | both | 0.5-1 d | - |
| DASH-01 | Implement shared read model for weather, PC, and Home sections | `rockserver` | 1.5-2 d | DASH-00 |
| DASH-02 | Expose authenticated device-scoped dashboard snapshot and update delivery | `rockserver` | 1 d | DASH-01 |
| DASH-03 | Add ESP32 dashboard data client, validation, cache, and freshness states | `rock-esp32` | 1-2 d | DASH-00, DASH-02 |
| DASH-04 | Refactor GUI shell: four tabs, shared navigation, persistent mini-player | `rock-esp32` | 2-3 d | DASH-00 |
| DASH-05 | Implement Weather screen | `rock-esp32` | 0.5-1 d | DASH-03, DASH-04 |
| DASH-06 | Implement PC screen | `rock-esp32` | 0.5-1 d | DASH-03, DASH-04 |
| DASH-07 | Implement Home sensors screen | `rock-esp32` | 0.5-1 d | DASH-03, DASH-04 |
| DASH-08 | Unify `display.show_view(sensor_grid)` and voice-driven sensor presentation | both | 0.5-1 d | DASH-07 |
| DASH-09 | Verification, hardware acceptance, soak, docs, and release | both | 1-2 d | DASH-02, DASH-05..DASH-08 |

Suggested parallel execution: server work DASH-01/02 can run alongside firmware shell refactor DASH-04. Total calendar time is roughly 1.5-2 weeks.

## Task details

### DASH-00 - Confirm defaults and freeze the contract

Deliverables:

- Record final answers for the open decisions below in this document or a linked contract note.
- Define a versioned JSON contract for a dashboard snapshot:
  - top-level sections `weather`, `pc`, `home`;
  - per-section `status` (`fresh`, `stale`, `unavailable`), `updated_at`, and optional `reason`;
  - weather current conditions plus bounded forecast periods with explicit units;
  - bounded sensor card items with stable public ID, label, value, unit, `quality`, `freshness`, and optional source label;
  - no native HA entity IDs, tokens, internal URLs, or secrets in device payloads.
- Define DTO limits and state transitions (`loading`, `ready`, `stale`, `offline`, `empty`).
- Add canonical fixtures shared by both repositories.

Acceptance:

- Contract can represent all four tabs and the existing `sensor_grid` compatibility case.
- Every string, array, numeric value, and timestamp has a bound or validation rule.
- No direct provider credentials or native external IDs are required by the device.

### DASH-01 - Shared RockServer read model

Deliverables:

- Extract shared server-side reads for weather and allowlisted HA sensors from the existing browser account endpoints instead of duplicating logic in a new handler.
- Build a normalized dashboard snapshot for the owner:
  - weather section from the configured HA weather entity (current conditions and bounded daily forecast; reuse existing freshness/TTL rules);
  - PC section from a configured subset of approved HA `sensor.*` entities;
  - Home section from approved HA sensors and available normalized Yandex Smart Home sensors, with a bounded limit and explicit unavailable/stale states.
- Keep account/owner isolation, HA integration allowlist, revocation behavior, and existing stale-cache rules.
- Do not invent zero values for unavailable/unknown measurements.

Acceptance:

- Snapshot is deterministic for a fixed fixture set and contains only approved entities for the requesting owner.
- Revoked/disconnected HA integration and missing sensors produce explicit `unavailable`/`stale` states, not fabricated values.
- Unit and contract tests cover fresh, stale, unavailable, partial, empty, foreign-owner, and over-limit cases.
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

Deliverables:

- Extend `rock_gui_view_mode_t`/the screen registry from the existing two views to the four top-level tabs: Radio, Weather, PC, Home. Keep Now Playing and Catalog as part of the Radio flow.
- Add a touch-friendly tab bar (and optional swipe navigation as a second step, not the only navigation path).
- Move or replicate the compact playback controls into a shared shell/mini-player so station name, playback state, and play/pause remain reachable on every tab.
- Preserve search, keyboard layouts, catalog fetching, favorites, volume controls, and current error/overlay behavior.
- Capture golden screenshots for the new shell and updated Now Playing/Catalog screens.

Acceptance:

- A user can switch all four tabs by touch and return to Radio in one action.
- Play/pause and current station remain usable on Weather, PC, and Home.
- Switching tabs does not stop or restart audio, reset the catalog, or open/close the keyboard unexpectedly.
- Existing Now Playing and Catalog acceptance tests remain green; memory/frame measurements stay within the project budget.
- No UI callback performs network I/O or blocking work on the LVGL task.

### DASH-05 - Weather screen

Deliverables:

- Render current conditions (location/city if provided, temperature, condition/icon, update time) and a compact bounded forecast (for example 2-3 periods).
- Display section status: loading, fresh, stale, unavailable, empty/not configured, offline.
- Match the existing RockCast palette, fonts, and 800x480 layout constraints.

Acceptance:

- Golden screenshots exist for fresh, stale, unavailable, and offline states.
- Values and units match the server contract; stale or unavailable data is visibly labeled and never shown as current.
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

- Render a bounded grid/list of approved smart-home sensors with label, value, unit, and freshness.
- Support mixed HA and Yandex sources if enabled, without exposing provider-native IDs or credentials.
- Handle empty allowlist, partial availability, stale readings, and offline server.

Acceptance:

- Golden screenshots cover populated, empty, stale, unavailable, and offline states.
- Existing HA sensors and Yandex sensors can be distinguished by source label if both are included.
- The screen fits the bounded card limit without clipping touch targets or text.

### DASH-08 - Remote presentation and voice compatibility

Deliverables:

- Map `display.show_view(sensor_grid)` and the voice intent `show_sensors` / “покажи датчики” to the same Home data/presentation flow.
- Decide and document whether the remote request switches to the Home tab or opens an explicit temporary view that returns to the previous tab.
- Verify `display.show_view` for `text`, `now_playing`, and `sensor_grid` remains idempotent and backwards compatible.
- Update device capability/contract docs if the presentation list or semantics change.

Acceptance:

- A voice/remote “show sensors” request produces visible sensor data regardless of the currently open tab.
- Replaying the same presentation does not redraw or advance state.
- `text` and `now_playing` behavior is unchanged; closing a temporary view restores the previous tab and player state.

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

## Global acceptance criteria

- Four tabs are reachable by touch; Radio remains the default and primary flow.
- The persistent player works on every tab; changing tabs never interrupts audio.
- All displayed data comes from RockServer; no ESP32-to-HA/Yandex/weather/PC direct traffic exists.
- Fresh, stale, unavailable, empty, and offline states are distinguishable for every section.
- No direct provider credentials, native HA entity IDs, or uncontrolled payloads are transmitted to the device or written to logs.
- Existing Now Playing, Catalog, search, keyboard, voice, and `display.show_view` behavior has no regressions.
- Memory, CPU, frame rate, and audio stability stay within the existing project budgets over a soak run.

## Out of scope for this phase

- Direct Home Assistant or Yandex integration on ESP32.
- Controlling switches/lights/actuators from the dashboard (read-only sensors only).
- A user-facing dashboard editor or arbitrary widget layout.
- Arbitrary number of sensor cards or unbounded lists.
- New public weather API integration unless the HA weather source is rejected in DASH-00.

## Open decisions to close in DASH-00

- [ ] Confirm the four-tab layout, order, default tab, and idle behavior.
- [ ] Confirm the weather source: existing HA weather entity for MVP or a dedicated RockServer weather provider.
- [ ] Confirm the exact PC metrics and verify each is available as an HA `sensor.*` entity; otherwise record the HA monitoring prerequisite.
- [ ] Confirm whether the Home tab combines HA and Yandex sensors immediately or ships with HA only first.
- [ ] Confirm refresh transport: push over the existing device channel versus bounded polling fallback.
- [ ] Confirm whether `display.show_view(sensor_grid)` switches to the Home tab or opens a temporary view.
- [ ] Confirm whether swipe navigation is required in the first release or deferred.

## Risks and mitigations

- **GUI refactor regressions:** transport controls move out of Now Playing. Mitigation: land DASH-04 behind a clean view registry, keep golden screenshots and run existing Now Playing/Catalog checks after every step.
- **Server data model churn:** browser endpoints may not be shaped for devices. Mitigation: freeze DTO in DASH-00 and reuse shared server services instead of copying endpoint logic.
- **Missing PC metrics in HA:** this blocks meaningful PC cards. Mitigation: verify entity availability during DASH-00; add HA-side monitoring as an explicit prerequisite if missing.
- **Stale data shown as live:** risk of misleading values. Mitigation: contract-level freshness per section and mandatory UI labels for stale/unavailable states.
- **Memory pressure on ESP32:** large JSON or LVGL objects. Mitigation: bounded payload/card limits, PSRAM budget check, stream/parse without allocations on the LVGL task, soak test.
