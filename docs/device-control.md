# DC-017 device control

## Security boundary

The paired `device_id` and long-lived `device_secret` are stored in the ESP-IDF default NVS
partition under the `rock_auth` namespace. NVS is intentionally not encrypted: the owner accepted
on 2026-09-08 that physical flash extraction is outside DC-017's threat model. The firmware must
still never log credentials, pairing proofs, Wi-Fi credentials, stream URIs, or access tokens.
Short-lived device-session access tokens live only in RAM and are renewed after every reboot or
authentication failure.

## Network and transport

The P4 uses the on-board C6 through official ESP-Hosted over four-bit SDIO (CLK 18, CMD 19, D0 14,
D1 15, D2 16, D3 17, reset 54). The host and companion are pinned to ESP-Hosted 3.0.7 because
3.0.3 is the first 3.x release carrying the ESP-IDF 6.1 host fix. The owner explicitly approved
updating the companion firmware on 2026-09-08.

The original vendor C6 recovery images remain untouched:

- `D:\work\JC4880P443C_I_W\8-Burn operation\Burn files\JC-C6-slave_v2.3.2.bin`
  (`SHA-256 F9EC1205C5FA1E497032DEDCEE33D2AB9560BD2768FC1EA06ACB6D8E2773F80C`)
- `D:\work\JC4880P443C_I_W\8-Burn operation\Burn files\C6-JC4880P443-2.1.10.bin`
  (`SHA-256 7B68C4CFF6E3CF288896A89B4A09379396F62C6BFBFBDC3984B9E142CFB4DB0C`)

These two files are the recovery backup and must not be moved, renamed, overwritten, or used as
build output. Updating the connected companion is authorized only with an official matching
ESP-Hosted 3.x image after its serial port and target have been positively identified.

Hardware progress and the C6 update safety hold are recorded in `docs/dc-017-progress.md`.

WSS uses the official `esp_websocket_client` component rather than a second Rust TLS stack. The
fixed operating limits are:

| Resource | Limit |
| --- | ---: |
| JSON WebSocket frame | 65,536 bytes |
| JSON payload | 61,440 bytes |
| queued inbound frames | 1 (newest complete frame replaces stale queued data) |
| WebSocket task stack | 8 KiB |
| control task stack | 12 KiB |
| heartbeat | 20 seconds |
| missed heartbeat/offline TTL | 60 seconds |
| reconnect delay | 1–30 seconds, full jitter |
| blocking network operation | 10 seconds |

TLS validation uses the ESP certificate bundle and starts only after Wi-Fi, SNTP synchronization,
and a successful HTTPS readiness request. Automatic reconnect is disabled in the component so the
firmware owns bounded exponential backoff and can reset a silent C6 on GPIO54. Task watchdogs stay
enabled; all waits are bounded and the control loop yields on every iteration.

Firmware version reporting uses only the compile-time Cargo package version after checking the
protocol's 64-byte printable-ASCII bound. It never includes a branch name, build path, environment
variable, credential, or arbitrary Git metadata.

## Dashboard subscription (DASH-03)

After device registration the firmware may send `dashboard.subscribe` (optionally
with the ETag of its last valid snapshot as `if_none_match`) on the same
authenticated control socket; RockServer replies with `dashboard.snapshot` when
content changes, `dashboard.unchanged` when the device ETag already matches, and
resynchronizes subscribed sockets every 60 s. The ESP32 parser is bounded to a
16 KiB snapshot body and 20 KiB dashboard frame, keeps only the last valid
snapshot in RAM, rejects malformed/oversized payloads with a static diagnostic,
and publishes `loading`/`ready`/`stale`/`unavailable`/`offline` state plus the
bounded model to the GUI outside the LVGL task. No direct Home Assistant,
Yandex Smart Home, weather, or PC endpoint is contacted by the device.

Server capability negotiation: the device sends `dashboard.subscribe` only when
the server's `protocol.welcome` payload advertises the optional v1 capability
`capabilities: ["dashboard"]`. A legacy RockServer without the capability
(current production before DASH-02 is deployed) answers unknown message types
with `protocol.error` `invalid_message` and closes the socket with 1007, so the
firmware stays connected and reports the dashboard state
`unavailable_server` (or keeps a cached snapshot visible as `stale`) without
subscribing or reconnecting. If a server that did advertise the capability
rejects the first subscription with `invalid_message`/`unsupported_message`/
`unknown_message`, the firmware stops subscribing for that session as a
fallback; `rate_limited`/`invalid_payload` keep the existing bounded 5/15/30/60 s
retry backoff.

## Remote presentation and voice compatibility (DASH-08)

The advertised remote presentation list remains `text`, `now_playing`,
`sensor_grid` with the same bounds (`max_items: 8`, `max_text_length: 128`) for
backwards compatibility. `display.show_view(view="sensor_grid")` still validates
the bounded title/items payload (any items field stays part of the parsed view
for equality/idempotency), but on this firmware it switches to the native Home
dashboard tab (`ROCK_GUI_TAB_HOME` / `VIEW_HOME`) and renders the DASH-03/07
dashboard model instead of calling the legacy `rock_ui_show_sensor_grid`
overlay. `show_sensors` / «покажи датчики» resolves on RockServer to the same
`display.show_view(sensor_grid)` command.

Replaying an identical presentation does not change `DisplayState` or its
revision and does not publish a new state snapshot. For `sensor_grid` the
transport still calls `presentation::render` on an identical replay (via
`DisplayState::apply_for_presentation`) so a remote/voice "show sensors" request
brings the Home tab back even after the user manually switched to Radio,
Catalog, Weather or PC; `rock_gui_show_home()` skips `gui_switch_tab` entirely
when Home is already active (no redraw), and switches from any other tab.
Identical `text` and `now_playing` replays remain complete no-ops with unchanged
existing render paths. No temporary view is used; tab return is manual as
decided, so closing-view restoration does not apply.

## Station playback display name

`station.play_stream` carries the resolved catalog presentation in the
RockServer contract field `station.name` (`StationPresentation`, RS-9, bounded
1..128 characters). The player parser accepts that nested field and, for older
diagnostics/fixtures only, the legacy flat hints `station_name`, `display_name`
and `title`; every hint is bounded to 1..128 characters and an empty or
oversized hint is ignored instead of rejecting playback. On receipt the
firmware caches the hint by `station_id`, so direct `station_id` playback
(serial `CMD:UI:STATIONID:<id>`, voice/server-initiated `station.play_station`
or a resume without a previously browsed catalog page) shows the human-readable
station name in Now Playing, the mini-player and the ticker. Unknown ids
without a server hint still fall back to the stable station id. Playback state
and `state.full` continue to expose only the stable `station_id`.

## Configuration

`sdkconfig` is ignored by Git. It contains the local Wi-Fi SSID/password, RockServer HTTPS base URL,
and display name. Pairing identity is never supplied through source code, build arguments, or
environment variables.

The tracked partition table (migrated for OTA under task RE-2, 2026-09-09) keeps NVS pinned at
0x9000 so the paired identity survives the migration, and replaces the former 3 MiB factory app
with two equal OTA slots that use the full 16 MB flash:

| Partition | Offset  | Size              | Purpose |
| --------- | ------: | ----------------- | ------- |
| nvs       | 0x9000  | 0x6000 (24 KiB)   | `rock_auth` pairing identity; offset frozen |
| phy_init  | 0xf000  | 0x1000 (4 KiB)    | RF calibration data |
| otadata   | 0x10000 | 0x2000 (8 KiB)    | OTA boot selection, two 4 KiB sectors |
| ota_0     | 0x20000 | 0x7F0000 (8128 KiB) | OTA application slot A |
| ota_1     | 0x810000 | 0x7F0000 (8128 KiB) | OTA application slot B |

Slot sizing, worst case before the player and voice milestones land:

- current application image (LVGL 9.5, esp_lvgl_port, GT911, ESP-Hosted host, WSS transport,
  pairing): 0x1C9840 ≈ 1.79 MiB;
- `esp_audio_codec` with `esp_codec_dev` (MP3 and AAC decoders): bounded at 0.5 MiB;
- `esp-sr` AFE plus one WakeNet model: bounded at 1.5 MiB;
- worst-case image ≈ 3.8 MiB, and the required headroom is at least 2x the current image
  (2 × 1.79 ≈ 3.6 MiB), so a slot must hold ≈ 7.4 MiB.

Each slot provides 0x7F0000 = 7.94 MiB ≥ 7.4 MiB — about 4.4x the current image; the build's own
partition check reports 77% of the slot free today. All offsets and sizes are multiples of 0x1000,
and the app slots are additionally 64 KiB-aligned; the 56 KiB between otadata and ota_0
(0x12000–0x20000) stays unused. A normal `flash` writes the bootloader, partition table, initial
otadata, and the application into ota_0 without erasing NVS, so an already paired identity
survives firmware updates. Until RE-9 delivers `esp_https_ota`, only ota_0 is written; the empty
otadata makes the bootloader fall back to ota_0 because no factory partition exists.

Board verification after the migration flash (2026-09-09): the bootloader prints the new table
(nvs 0x9000, phy_init 0xf000, otadata 0x10000, ota_0/ota_1 0x7f0000) and loads the application
from ota_0 ("Loaded app from partition at offset 0x20000"); the ESP-Hosted 3.0.7 C6 link
renegotiates cleanly and Wi-Fi scanning works. The flash targeted only the bootloader, partition
table, initial otadata, and the ota_0 application, and the factory-era vendor NVS entries
(namespace `storage`) are still intact after the reflash, proving NVS was preserved. Two
environment findings for the control center: no `rock_auth` pairing identity exists on this
board (the namespace is absent from NVS both before and after the reflash, and no progress
document records a physical pairing), and the local sdkconfig currently carries no Wi-Fi
credentials, so the device runs its interactive scanner mode and the WSS path could not be
exercised in this session.

The browser handoff uses the existing RockServer/RockCast form
`/?code=<SHORT>#secret=<APPROVAL_SECRET>`. The approval proof stays in the URL fragment and is not
sent in the browser's HTTP request. Firmware configuration is Kconfig-backed, not process
environment variables; local values are entered in `sdkconfig` through `menuconfig`.

## Scope

DC-017 provides pairing, persistent identity, device-session renewal, bounded WSS transport,
heartbeat/reconnect, manifests/state serialization, and generic command dispatch. It does not add
DC-018 presentation handlers, sensors, voice/audio, playback, catalog browsing, or OTA. The
firmware advertises only the capabilities backed by handlers in this milestone.
