//! Firmware wiring for the DASH-03 dashboard client.
//!
//! The state machine and cache live in `crate::dashboard`; this module binds them to the
//! existing authenticated device-control WebSocket session (no extra HTTP request or provider
//! connection) and publishes bounded fixed-size snapshots to the GUI through the LVGL-locked
//! `rock_gui_update_dashboard` boundary. Everything runs in the session task, never in the LVGL
//! task, and no large state is placed on the small main-task stack.

use super::{message_id, send};
use crate::dashboard::{
    self, DashboardClient, DashboardMessage, SectionStatus, SensorCard, SensorFreshness,
    SensorQuality, SensorSection, SensorSource, WeatherSection,
};
use crate::device_control::Envelope;
use crate::firmware::platform::{
    self, ROCK_GUI_DASHBOARD_MAX_FORECAST, ROCK_GUI_DASHBOARD_MAX_ITEMS, RockGuiDashboardCard,
    RockGuiDashboardModel, RockGuiDashboardSensorSection, RockGuiDashboardWeather,
};
use std::ffi::c_char;
use std::sync::Mutex;

static CLIENT: Mutex<DashboardClient> = Mutex::new(DashboardClient::new());
/// Last UI revision copied to C; `u64::MAX` forces the first publish on boot.
static PUBLISHED_UI_REVISION: Mutex<u64> = Mutex::new(u64::MAX);
/// One reused aligned heap buffer for the C ABI copy (keeps ~22 KiB off the task stack).
static GUI_BUFFER: Mutex<Option<Vec<u64>>> = Mutex::new(None);

fn lock_client() -> std::sync::MutexGuard<'static, DashboardClient> {
    CLIENT.lock().unwrap_or_else(|error| error.into_inner())
}

/// Marks the start of a new authenticated device-control session and publishes GUI state.
pub(super) fn session_started(server_supports_dashboard: bool) {
    let now_ms = platform::uptime_ms();
    {
        let mut client = lock_client();
        client.session_started(now_ms, server_supports_dashboard);
    }
    if !server_supports_dashboard {
        platform::log_msg("dashboard disabled: server lacks dashboard capability");
    }
    publish_if_changed();
}

/// Marks the session/socket offline while preserving the last valid snapshot cache.
pub(super) fn mark_offline() {
    let now_ms = platform::uptime_ms();
    {
        let mut client = lock_client();
        client.session_ended(now_ms);
    }
    publish_if_changed();
}

/// Advances dashboard deadlines and sends a bounded `dashboard.subscribe` frame when due.
pub(super) fn tick() {
    let now_ms = platform::uptime_ms();
    let action = {
        let mut client = lock_client();
        client.tick(now_ms)
    };
    if let Some(subscribe) = action {
        let Ok(sent_at) = platform::now() else {
            let mut client = lock_client();
            client.on_subscribe_send_failed(now_ms);
            drop(client);
            platform::log_msg("dashboard subscribe failed: clock");
            publish_if_changed();
            return;
        };
        let frame = dashboard::subscribe_message(
            &message_id(),
            &sent_at,
            subscribe.if_none_match.as_deref(),
        );
        if send(&frame).is_err() {
            let mut client = lock_client();
            client.on_subscribe_send_failed(now_ms);
            drop(client);
            platform::log_msg("dashboard subscribe failed: send");
        }
    }
    publish_if_changed();
}

/// Parses one dashboard update frame and applies it to the bounded cache/state machine.
pub(super) fn handle_frame(inbound: &Envelope, frame_len: usize) {
    let now_ms = platform::uptime_ms();
    match dashboard::parse_dashboard_message(inbound, frame_len) {
        Ok(DashboardMessage::Snapshot(envelope)) => {
            let mut client = lock_client();
            client.on_snapshot(now_ms, envelope);
        }
        Ok(DashboardMessage::Unchanged { revision, etag }) => {
            let result = {
                let mut client = lock_client();
                client.on_unchanged(now_ms, revision, &etag)
            };
            if let Err(diagnostic) = result {
                platform::log_msg(&format!("dashboard reject: {diagnostic}"));
            }
        }
        Err(error) => {
            let mut client = lock_client();
            client.on_error(now_ms, error);
            drop(client);
            platform::log_msg(&format!("dashboard reject: {}", error.code()));
        }
    }
    publish_if_changed();
}

/// Records a dashboard subscription protocol rejection without disturbing command handling.
pub(super) fn handle_protocol_error(code: &str) {
    let (diagnostic, unsupported): (&'static str, bool) = match code {
        "rate_limited" => ("rate_limited", false),
        "invalid_payload" => ("invalid_payload", false),
        // Legacy RockServer without DASH-02 answers unknown message types with
        // `invalid_message`; stop subscribing for this session instead of reconnecting.
        "invalid_message" | "unsupported_message" | "unknown_message" => {
            ("unsupported_server", true)
        }
        _ => return,
    };
    let now_ms = platform::uptime_ms();
    let handled = {
        let mut client = lock_client();
        if unsupported {
            client.on_subscribe_unsupported(diagnostic)
        } else {
            client.on_subscribe_error(now_ms, diagnostic)
        }
    };
    if handled {
        if unsupported {
            platform::log_msg("dashboard unsupported by server; subscription stopped");
        } else {
            platform::log_msg(&format!("dashboard subscribe rejected: {diagnostic}"));
        }
        publish_if_changed();
    }
}

fn publish_if_changed() {
    let client = lock_client();
    let ui_revision = client.ui_revision();
    let mut published_revision = PUBLISHED_UI_REVISION
        .lock()
        .unwrap_or_else(|error| error.into_inner());
    if ui_revision == *published_revision {
        return;
    }
    let mut buffer_guard = GUI_BUFFER.lock().unwrap_or_else(|error| error.into_inner());
    let words = (core::mem::size_of::<RockGuiDashboardModel>() + 7) / 8;
    if buffer_guard
        .as_ref()
        .is_none_or(|buffer| buffer.len() < words)
    {
        *buffer_guard = Some(vec![0u64; words]);
    }
    let Some(buffer) = buffer_guard.as_mut() else {
        return;
    };
    let raw = buffer.as_mut_ptr().cast::<RockGuiDashboardModel>();
    let applied = unsafe {
        core::ptr::write_bytes(
            raw.cast::<u8>(),
            0,
            core::mem::size_of::<RockGuiDashboardModel>(),
        );
        fill_state(raw, &client);
        platform::gui_update_dashboard(&*raw)
    };
    if applied {
        *published_revision = ui_revision;
    }
}

unsafe fn fill_state(raw: *mut RockGuiDashboardModel, client: &DashboardClient) {
    unsafe {
        (*raw).state = client.state().abi_value();
        write_text(&mut (*raw).diagnostic, client.diagnostic());
        let Some(cached) = client.cache() else {
            return;
        };
        (*raw).has_snapshot = true;
        (*raw).has_etag = !cached.envelope.etag.is_empty();
        (*raw).content_revision = cached.content_revision;
        (*raw).server_revision = cached.envelope.revision;
        write_text(&mut (*raw).etag, &cached.envelope.etag);
        (*raw).snapshot_version = u32::from(cached.envelope.snapshot.version);
        write_text(
            &mut (*raw).generated_at,
            &cached.envelope.snapshot.generated_at,
        );
        (*raw).received_at_ms = cached.received_at_ms;
        (*raw).confirmed_at_ms = cached.confirmed_at_ms;
        fill_weather(&mut (*raw).weather, &cached.envelope.snapshot.weather);
        fill_sensor_section(&mut (*raw).pc, &cached.envelope.snapshot.pc);
        fill_sensor_section(&mut (*raw).home, &cached.envelope.snapshot.home);
    }
}

fn fill_weather(dst: &mut RockGuiDashboardWeather, src: &WeatherSection) {
    dst.status = section_status_int(src.status);
    write_text(&mut dst.updated_at, src.updated_at.as_deref().unwrap_or(""));
    write_text(&mut dst.reason, src.reason.as_deref().unwrap_or(""));
    dst.forecast_status = section_status_int(src.forecast_status);
    write_text(
        &mut dst.units_temperature,
        src.units.temperature.as_deref().unwrap_or(""),
    );
    write_text(
        &mut dst.units_humidity,
        src.units.humidity.as_deref().unwrap_or(""),
    );
    write_text(
        &mut dst.units_wind_speed,
        src.units.wind_speed.as_deref().unwrap_or(""),
    );
    write_text(
        &mut dst.units_precipitation,
        src.units.precipitation.as_deref().unwrap_or(""),
    );
    if let Some(current) = &src.current {
        dst.has_current = true;
        write_text(
            &mut dst.current_condition,
            current.condition.as_deref().unwrap_or(""),
        );
        write_text(&mut dst.current_observed_at, &current.observed_at);
        dst.has_current_temperature = current.temperature.is_some();
        dst.current_temperature = current.temperature.unwrap_or(0.0);
        dst.has_current_humidity = current.humidity.is_some();
        dst.current_humidity = current.humidity.unwrap_or(0.0);
        dst.has_current_wind_speed = current.wind_speed.is_some();
        dst.current_wind_speed = current.wind_speed.unwrap_or(0.0);
    }
    let count = src.forecast.len().min(ROCK_GUI_DASHBOARD_MAX_FORECAST);
    dst.forecast_count = count as u32;
    for (slot, period) in dst.forecast.iter_mut().take(count).zip(src.forecast.iter()) {
        write_text(&mut slot.datetime, &period.datetime);
        write_text(
            &mut slot.condition,
            period.condition.as_deref().unwrap_or(""),
        );
        slot.has_temperature = period.temperature.is_some();
        slot.temperature = period.temperature.unwrap_or(0.0);
        slot.has_templow = period.templow.is_some();
        slot.templow = period.templow.unwrap_or(0.0);
        slot.has_precipitation = period.precipitation.is_some();
        slot.precipitation = period.precipitation.unwrap_or(0.0);
    }
}

fn fill_sensor_section(dst: &mut RockGuiDashboardSensorSection, src: &SensorSection) {
    dst.status = section_status_int(src.status);
    write_text(&mut dst.updated_at, src.updated_at.as_deref().unwrap_or(""));
    write_text(&mut dst.reason, src.reason.as_deref().unwrap_or(""));
    let count = src.items.len().min(ROCK_GUI_DASHBOARD_MAX_ITEMS);
    dst.item_count = count as u32;
    for (slot, card) in dst.items.iter_mut().take(count).zip(src.items.iter()) {
        fill_card(slot, card);
    }
}

fn fill_card(dst: &mut RockGuiDashboardCard, src: &SensorCard) {
    write_text(&mut dst.id, &src.id);
    write_text(&mut dst.label, &src.label);
    write_text(&mut dst.unit, src.unit.as_deref().unwrap_or(""));
    write_text(&mut dst.source_label, &src.source_label);
    write_text(
        &mut dst.group_label,
        src.group_label.as_deref().unwrap_or(""),
    );
    dst.has_value = src.value.is_some();
    dst.value = src.value.unwrap_or(0.0);
    dst.quality = quality_int(src.quality);
    dst.freshness = freshness_int(src.freshness);
    dst.source = source_int(src.source);
}

fn write_text(dst: &mut [c_char], src: &str) {
    let bytes = src.as_bytes();
    let mut len = bytes.len().min(dst.len().saturating_sub(1));
    while !src.is_char_boundary(len) {
        len -= 1;
    }
    for (index, byte) in bytes[..len].iter().enumerate() {
        dst[index] = *byte as c_char;
    }
    dst[len] = 0;
}

fn section_status_int(status: SectionStatus) -> i32 {
    match status {
        SectionStatus::Fresh => 0,
        SectionStatus::Stale => 1,
        SectionStatus::Unavailable => 2,
    }
}

fn quality_int(quality: SensorQuality) -> i32 {
    match quality {
        SensorQuality::Ok => 0,
        SensorQuality::Unknown => 1,
        SensorQuality::Unavailable => 2,
    }
}

fn freshness_int(freshness: SensorFreshness) -> i32 {
    match freshness {
        SensorFreshness::Fresh => 0,
        SensorFreshness::Stale => 1,
        SensorFreshness::Unavailable => 2,
    }
}

fn source_int(source: SensorSource) -> i32 {
    match source {
        SensorSource::HomeAssistant => 0,
        SensorSource::YandexSmartHome => 1,
    }
}
