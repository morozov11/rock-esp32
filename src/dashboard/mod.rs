//! Bounded RockServer dashboard client models, parser, and freshness state.
//!
//! The ESP32 consumes only the device-scoped dashboard contract served by RockServer over the
//! existing authenticated device-control WebSocket. This module stays platform-independent so
//! the typed models, strict bounds validation, and cache/freshness state machine can run as host
//! tests; the firmware transport wires the WebSocket session and GUI publication to it.

/// Bounded, typed snapshot v1 models and contract limits.
pub mod model;
/// Strict parser and deterministic validation diagnostics for snapshot payloads.
pub mod parse;
/// Device-control protocol builders/parsers for dashboard subscription messages.
pub mod protocol;
/// Last-valid-snapshot cache and loading/ready/stale/unavailable/offline state machine.
pub mod state;

pub use model::{
    DASHBOARD_VERSION, DashboardSnapshot, DeviceDashboardSnapshot, ForecastPeriod,
    MAX_CONDITION_CHARS, MAX_FORECAST_PERIODS, MAX_REASON_CHARS, MAX_SECTION_ITEMS, MAX_TEXT_CHARS,
    MAX_UNIT_CHARS, SectionStatus, SensorCard, SensorFreshness, SensorQuality, SensorSection,
    SensorSource, WeatherCurrent, WeatherSection, WeatherUnits,
};
pub use parse::{
    DashboardError, MAX_DASHBOARD_SNAPSHOT_BYTES, parse_device_snapshot, parse_snapshot,
};
pub use protocol::{
    DashboardMessage, MAX_DASHBOARD_FRAME_BYTES, SERVER_CAPABILITY_DASHBOARD,
    parse_dashboard_frame, parse_dashboard_message, server_supports_dashboard, subscribe_message,
};
pub use state::{
    CachedDashboard, DASHBOARD_STALE_AFTER_MS, DASHBOARD_SUBSCRIBE_TIMEOUT_MS, DashboardClient,
    DashboardState, DashboardSubscribe, SectionFreshness,
};

#[cfg(test)]
#[path = "tests.rs"]
mod tests;
