# DC-018 display surface

## Implemented

- The firmware registers the sole v1 surface, `display.main`, with the
  `display.presentation` capability.  It advertises only `text`,
  `now_playing`, and `sensor_grid`, with eight cards and 128 display-text
  characters as its hardware limits.
- Rust validates and bounds incoming display commands before forwarding plain
  strings to the C/LVGL facade.  It rejects a different surface or unknown
  view as `capability_not_supported`, reports the visible view state, emits
  accepted/succeeded lifecycle messages, and does not redraw or advance state
  for an identical presentation.
- DASH-08 update: the advertised view list and bounds are unchanged, but
  `sensor_grid` now switches to the native Home dashboard tab backed by the
  DASH-03/07 model (`rock_gui_show_home`) instead of the legacy
  `rock_ui_show_sensor_grid` overlay; the compatibility payload is still
  validated and used for state idempotency. Identical state is not re-published
  or re-revisioned; an identical `sensor_grid` replay still calls the
  idempotent Home focus so it works from any manually selected tab, while
  `rock_gui_show_home()` is a no-op when Home is already active. `text` and
  `now_playing` replays keep their existing no-op behavior.
- `main/display_bsp.c` renders the three views through LVGL v9 and registers a
  GT911 on I2C1 (GPIO7 SDA, GPIO8 SCL) with `esp_lvgl_port`.  Touch is solely a
  local LVGL pointer input: no browse, search, station, or audio protocol was
  added.

## Verification record

- Host contract tests cover the display manifest and command parsing,
  including idempotent replay and unsupported surface/view rejection.
- The ESP-IDF build validates the GT911 component and the C/Rust FFI boundary.
- On 2026-09-09 the P4 image was flashed to USB Serial/JTAG `COM6` without
  erasing flash. The boot log confirmed ESP32-P4 v1.3, ST7701/LVGL startup,
  and GT911 identity `0x39,0x31,0x31`; the C6 remained on matching
  ESP-Hosted 3.0.7 and Wi-Fi scan found access points.
- Physical acceptance was completed with RE-6 on 2026-09-16: golden views were
  captured on the product screens, touch was checked after power cycle, and
  reconnect/offline transitions were accepted by the owner. The combined
  firmware and hardware evidence is recorded in `plan-control.md` and
  `gui-progress.md`.
- DASH-09 verification on 2026-12-18: final ESP-IDF 6.1 build
  `rock_esp32.bin` `0x2d98d0` bytes (2,988,240 bytes), SHA-256
  `EF487A00932E1200D2E219B4758BE6106D840D15E6938FD762857DA22951B394`,
  `0x516730` bytes (64%) free in the smallest app slot, was app-only flashed to
  COM6 at `0x20000` (hash verified, NVS/OTA preserved). Boot verified ESP32-P4,
  32 MB PSRAM, GT911, ES8311/I2S, the 2 MiB PSRAM player ring, FFT self-check
  PASS, `WSS connected`, and the dashboard capability gate (`dashboard disabled:
  server lacks dashboard capability` against production E10 `6d6cd06`). Tab
  selection/view callbacks (`CMD:UI:TAB:*`, `CMD:VIEW:*`) were verified on all
  four 800x480 views; live playback continued across Weather/PC/Home/Radio
  switches (`playback=2`, no new underruns, decode errors or reconnects).
  Live Weather/PC/Home show the explicit `Недоступно`/`unsupported_server`
  state; offline/fresh/max fixture captures on the final build show readable,
  non-overflowing layouts (fixture-only, not live delivery). Physical panel
  touch, live network-loss/offline navigation, live reconnect/server restart,
  and live remote/voice `display.show_view` delivery were not automated on the
  board and remain host/contract + fixture-covered limitations pending the
  server deploy. Soak test (32 minutes, 32 samples at 60 s) ran live
  playback against production with `playback=2`/`ui view=NP` throughout, zero
  resets/panics/watchdog, `decode_errors=0`, `reconnects=0`, heap ~27.53 MB
  (-3,276 B), internal free 148.6–152.2 KB, PSRAM free ~27.38 MB stable, FPS
  21–24, spectrum CPU 1.15–1.38% and stack_free 3132 B, one WSS session on its
  boot connection with 124 heartbeat ACKs and 0 closes/protocol errors.
  Residual: two PCM-ring underruns occurred (counter 1 -> 3 at uptime 667.5 s
  and 1819.2 s) after long ring drains on the live delivery path; hysteresis
  refilled 262,144 bytes and playback resumed within ~1.1 s; tab switching
  added none. Strict no-new-underrun soak criterion is therefore not met and
  needs an audio/stream-pacing follow-up.
  Host checks: 44 unit + 25 device-control contract tests passed;
  `git diff --check` clean; `cargo fmt --check` keeps pre-existing drift in
  untouched Rust files.
- DASH-09 follow-up on 2026-12-19 (uncommitted): fixed two issues found by the
  DASH-09 review/hardware run. (1) Now Playing/mini-player showed the
  Radio Browser `station_id` (`rb-71e6...`) instead of the station name because
  `station.play_stream` parsing looked only at legacy flat hint fields and
  ignored the actual RockServer `station.name` presentation object; direct
  `CMD:UI:STATIONID` also had no catalog page in the station-name cache. The
  parser now accepts bounded nested `station.name` (and bounded legacy flat
  hints), caches it and displays `RadCap - Black Death Metal` on the board at
  volume 0% (screenshot `dash09-followup-radio-name.png`). (2) The DASH-09
  soak's 1 -> 3 PCM-ring underruns were traced to the PCM speaker tap token
  bucket in `rock_source.c`: per-call integer byte truncation lost ~0.15% of
  realtime (measured PCM ring drain ~264 B/s at steady state while feeder
  delivery was 43.06 fps / ~192 KB/s realtime and I2S consumption was
  ~191.97 KB/s). The tap now accumulates credit in fixed point (`bytes * 1e6`);
  board measurement after the fix and the repeat soak are recorded in
  `gui-progress.md` and `plan-esp32-dashboards.md` (fixed build ring slope
  -0.45 B/s over 29.6 min vs -264 B/s baseline, no new underruns, PCM rate
  192,012.5 B/s matching feeder 192,012.3 B/s). No server/contract change
  was needed for either fix.
- Post-deploy live verification on 2026-12-19 (production server
  `52fc5160e9f94cf4b5f5fee893b43ce3c45be9cc`, `readiness=passed`; board COM6
  already on final build `0x2d9ab0` / SHA-256 `4DB1353175ED...`, HEAD
  `2877460`): clean-boot 3.4-minute capture showed one `WSS start`/`WSS
  connected`, zero closes/reconnects/protocol errors, capability present (no
  `dashboard disabled` log), `dashboard.subscribe` accepted and four
  `dashboard.snapshot` frames received, ten heartbeat ACKs, volume 0 %,
  `playback=2` across Weather/PC/Home/Radio switches, `RockServer: OK` and
  station name `RadCap - Black Death Metal`. Live Weather (fresh 1.8 °C
  cloudy, 96 %, 15.1 km/h, 3-day forecast), PC (fresh six cards: 2.1 % CPU,
  45 °C CPU/GPU, 0 % GPU load, 10.9 % memory, 20.1 % disk) and Home (stale
  `stale_observation` with eight `Яндекс Дом` cards and room/source labels)
  screenshots are `dash09-postdeploy-{weather,pc,home,radio}.png`; the older
  `dash09-*-live.png` captures remain pre-deploy unavailable-server history.
  One PCM ring underrun counter 0 -> 1 at ~134 s was absorbed by hysteresis;
  physical touch, network-cut/offline, server-restart/reconnect, live
  remote/voice presentation and audible >0 % volume remain unverified (volume
  kept at 0 %). Full details in `gui-progress.md` and
  `plan-esp32-dashboards.md`.
- Post-deploy Yandex-freshness verification on 2026-12-19 (production server
  `53e533b74228544c0c1f42f296919405a86afba0`, `readiness=passed`, image
  `sha256:6333e66183b7ed34f88074bc69fbb2688d60a41988897c02b2ef8ec4412a7fb2`;
  board COM6 already on HEAD `e489ac8`, build `0x2d9bf0` / 2,989,040 B,
  SHA-256 `73404D4F0A7682AFD33DE343A6C9144DCBF978516437E12E32BA70A3B57416AF`,
  no re-flash): `GET /api/v1/browser/dashboard` returned `home status=fresh`
  with all eight `Яндекс Дом` cards `fresh`/`ok` including the Спальня
  Влажность 54 % card with old provider `updated_at=2022-12-20T01:14:27Z`
  (also 2024-10-28/2022-12-20 provider sensors), no reason, section
  `updated_at=2026-12-19T12:40:30Z`; weather fresh; PC fresh/`partial_data`
  (GPU load/Disk stale from 12:04:52Z HA observations, four fresh cards);
  temporary browser/native sessions removed (0 rows), device endpoint ETag
  `"sha256:6d567e6b..."` / revision 6 stable and `If-None-Match` -> 304.
  A prior `CMD:UI:DASH:*` fixture pin (`s_debug_hold`) was cleared by a
  standard esptool watchdog-reset reboot (no erase, NVS preserved);
  clean-boot capture showed one `WSS connected`, no closes/reconnects/protocol
  errors, no `dashboard disabled`, initial + 60-second resync
  `dashboard.snapshot`, heartbeat ACKs 6 in final 65 s, `RockServer: OK`
  stable, volume 0 % (no `VOL+`), RSSI -44..-46 dBm. New live screenshot
  `docs/dash09-postdeploy-home-fresh.png` shows Home `Актуально`,
  `Обновлено: 19.12 16:22 • датчиков: 8`, all eight cards `Актуально` with
  `Яндекс Дом` source and Кухня/Спальня groups (Влажность 29 %, Заряд 100 %,
  Мощность 8.7 Вт, Напряжение 220 В, Сила тока 0.07 А, Температура 24.6 °C,
  Сигнал 91 %, Влажность 54 %); Weather fresh (1.9 °C cloudy, 96 %,
  15.1 km/h, 3-day forecast); PC partial matching server; Radio/catalog/
  player smoke `181.FM — Classic Buzz` playing (`Garbage - Special (Pop Mix)`,
  `playback=2`, counters advancing, `decode_errors=0`, `reconnects=0`, one
  startup pre-roll underrun 0->1 absorbed) then STOP restored stopped state
  at 0 % volume. Residual: PC GPU load/Disk stale until HA updates; fixture
  pin blocks live updates until reboot; physical touch/offline/server-restart/
  voice/audible >0 % still unverified. No commits/pushes (docs only);
  `git diff --check` clean; no secrets in docs/logs.
