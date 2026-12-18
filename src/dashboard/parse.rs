//! Strict parser for bounded dashboard snapshot v1 payloads.
//!
//! Parsing is deterministic: every rejection carries a fixed static diagnostic, required fields
//! must be present, unknown fields are rejected, and all text, collection, numeric, timestamp,
//! ETag, public ID, and provenance bounds are enforced before a snapshot reaches the cache.

#[path = "parse/fields.rs"]
mod fields;

use fields::*;
use serde_json::Value;

use crate::dashboard::model::{
    DASHBOARD_VERSION, DashboardSnapshot, DeviceDashboardSnapshot, ForecastPeriod,
    MAX_CONDITION_CHARS, MAX_FORECAST_PERIODS, MAX_SECTION_ITEMS, MAX_TEXT_CHARS, MAX_UNIT_CHARS,
    SensorCard, SensorFreshness, SensorQuality, SensorSection, WeatherCurrent, WeatherSection,
    WeatherUnits,
};

/// Hard upper bound of one serialized dashboard snapshot v1 document.
pub const MAX_DASHBOARD_SNAPSHOT_BYTES: usize = 16_384;
/// Hard upper bound of a device-envelope document parsed directly from bytes.
const MAX_DEVICE_SNAPSHOT_DOCUMENT_BYTES: usize = 20_480;

/// Deterministic rejection reason for an oversized, malformed, or unsupported payload.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum DashboardError {
    /// Payload or frame exceeded the explicit firmware byte limit.
    Oversized,
    /// Structural, type, bound, or contract validation failure with a static field diagnostic.
    Malformed(&'static str),
    /// Snapshot `version` is not the supported contract version.
    UnsupportedVersion,
}

impl DashboardError {
    /// Stable static diagnostic code suitable for logs and the GUI error detail.
    pub fn code(self) -> &'static str {
        match self {
            Self::Oversized => "oversized",
            Self::Malformed(detail) => detail,
            Self::UnsupportedVersion => "unsupported_version",
        }
    }
}

impl core::fmt::Display for DashboardError {
    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {
        f.write_str(self.code())
    }
}

/// Parses and validates a single [`DashboardSnapshot`] JSON document.
pub fn parse_snapshot(bytes: &[u8]) -> Result<DashboardSnapshot, DashboardError> {
    if bytes.len() > MAX_DASHBOARD_SNAPSHOT_BYTES {
        return Err(DashboardError::Oversized);
    }
    let value: Value =
        serde_json::from_slice(bytes).map_err(|_| DashboardError::Malformed("snapshot"))?;
    parse_snapshot_value(&value)
}

/// Parses and validates one [`DeviceDashboardSnapshot`] JSON document (revision + ETag + snapshot).
pub fn parse_device_snapshot(bytes: &[u8]) -> Result<DeviceDashboardSnapshot, DashboardError> {
    if bytes.len() > MAX_DEVICE_SNAPSHOT_DOCUMENT_BYTES {
        return Err(DashboardError::Oversized);
    }
    let value: Value =
        serde_json::from_slice(bytes).map_err(|_| DashboardError::Malformed("device_snapshot"))?;
    parse_device_snapshot_value(&value)
}

pub(crate) fn parse_snapshot_value(value: &Value) -> Result<DashboardSnapshot, DashboardError> {
    let map = object(value, "snapshot")?;
    check_keys(
        map,
        &["version", "generated_at", "weather", "pc", "home"],
        "snapshot",
    )?;
    let version = required(map, "version", "version")?
        .as_u64()
        .filter(|version| *version <= u64::from(u8::MAX))
        .ok_or(DashboardError::Malformed("version"))?;
    if version != u64::from(DASHBOARD_VERSION) {
        return Err(DashboardError::UnsupportedVersion);
    }
    Ok(DashboardSnapshot {
        version: DASHBOARD_VERSION,
        generated_at: timestamp_field(map, "generated_at", "generated_at")?,
        weather: parse_weather(required(map, "weather", "weather")?)?,
        pc: parse_sensor_section(required(map, "pc", "pc")?, "pc")?,
        home: parse_sensor_section(required(map, "home", "home")?, "home")?,
    })
}

pub(crate) fn parse_device_snapshot_value(
    value: &Value,
) -> Result<DeviceDashboardSnapshot, DashboardError> {
    let map = object(value, "device_snapshot")?;
    check_keys(map, &["revision", "etag", "snapshot"], "device_snapshot")?;
    let revision = required(map, "revision", "revision")?
        .as_u64()
        .filter(|revision| *revision >= 1)
        .ok_or(DashboardError::Malformed("revision"))?;
    let etag_value = required(map, "etag", "etag")?;
    let etag = etag_value
        .as_str()
        .ok_or(DashboardError::Malformed("etag"))?;
    if !valid_etag(etag) {
        return Err(DashboardError::Malformed("etag"));
    }
    Ok(DeviceDashboardSnapshot {
        revision,
        etag: etag.to_owned(),
        snapshot: parse_snapshot_value(required(map, "snapshot", "snapshot")?)?,
    })
}

pub(crate) fn parse_unchanged_value(value: &Value) -> Result<(u64, String), DashboardError> {
    let map = object(value, "unchanged")?;
    check_keys(map, &["revision", "etag"], "unchanged")?;
    let revision = required(map, "revision", "revision")?
        .as_u64()
        .filter(|revision| *revision >= 1)
        .ok_or(DashboardError::Malformed("revision"))?;
    let etag_value = required(map, "etag", "etag")?;
    let etag = etag_value
        .as_str()
        .ok_or(DashboardError::Malformed("etag"))?;
    if !valid_etag(etag) {
        return Err(DashboardError::Malformed("etag"));
    }
    Ok((revision, etag.to_owned()))
}

/// Checks the strong `"sha256:<64 lowercase hex>"` content ETag shape.
pub(crate) fn valid_etag(etag: &str) -> bool {
    let bytes = etag.as_bytes();
    bytes.len() == 73
        && bytes.starts_with(b"\"sha256:")
        && bytes.last() == Some(&b'"')
        && bytes[8..72]
            .iter()
            .all(|byte| matches!(byte, b'0'..=b'9' | b'a'..=b'f'))
}

fn parse_weather(value: &Value) -> Result<WeatherSection, DashboardError> {
    let map = object(value, "weather")?;
    check_keys(
        map,
        &[
            "status",
            "updated_at",
            "reason",
            "forecast_status",
            "units",
            "current",
            "forecast",
        ],
        "weather",
    )?;
    let units = parse_weather_units(required(map, "units", "weather.units")?)?;
    let forecast = parse_forecast(required(map, "forecast", "weather.forecast")?)?;
    let current = match required(map, "current", "weather.current")? {
        Value::Null => None,
        value => Some(parse_weather_current(value)?),
    };
    Ok(WeatherSection {
        status: section_status(map, "status", "weather.status")?,
        updated_at: nullable_timestamp(map, "updated_at", "weather.updated_at")?,
        reason: optional_reason(map, "reason", "weather.reason")?,
        forecast_status: section_status(map, "forecast_status", "weather.forecast_status")?,
        units,
        current,
        forecast,
    })
}

fn parse_weather_units(value: &Value) -> Result<WeatherUnits, DashboardError> {
    let map = object(value, "weather.units")?;
    check_keys(
        map,
        &["temperature", "humidity", "wind_speed", "precipitation"],
        "weather.units",
    )?;
    Ok(WeatherUnits {
        temperature: nullable_unit(
            map,
            "temperature",
            "weather.units.temperature",
            &["°C", "°F"],
        )?,
        humidity: nullable_unit(map, "humidity", "weather.units.humidity", &["%"])?,
        wind_speed: nullable_unit(
            map,
            "wind_speed",
            "weather.units.wind_speed",
            &["km/h", "m/s", "mph"],
        )?,
        precipitation: nullable_unit(
            map,
            "precipitation",
            "weather.units.precipitation",
            &["mm", "in"],
        )?,
    })
}

fn parse_weather_current(value: &Value) -> Result<WeatherCurrent, DashboardError> {
    let map = object(value, "weather.current")?;
    check_keys(
        map,
        &[
            "condition",
            "temperature",
            "humidity",
            "wind_speed",
            "observed_at",
        ],
        "weather.current",
    )?;
    let humidity = nullable_number(map, "humidity", "weather.current.humidity")?;
    if humidity.is_some_and(|value| !(0.0..=100.0).contains(&value)) {
        return Err(DashboardError::Malformed("weather.current.humidity"));
    }
    let wind_speed = nullable_number(map, "wind_speed", "weather.current.wind_speed")?;
    if wind_speed.is_some_and(|value| value < 0.0) {
        return Err(DashboardError::Malformed("weather.current.wind_speed"));
    }
    Ok(WeatherCurrent {
        condition: nullable_string(
            map,
            "condition",
            "weather.current.condition",
            0,
            MAX_CONDITION_CHARS,
        )?,
        temperature: nullable_number(map, "temperature", "weather.current.temperature")?,
        humidity,
        wind_speed,
        observed_at: timestamp_field(map, "observed_at", "weather.current.observed_at")?,
    })
}

fn parse_forecast(value: &Value) -> Result<Vec<ForecastPeriod>, DashboardError> {
    let items = value
        .as_array()
        .ok_or(DashboardError::Malformed("weather.forecast"))?;
    if items.len() > MAX_FORECAST_PERIODS {
        return Err(DashboardError::Malformed("weather.forecast"));
    }
    let mut forecast = Vec::with_capacity(items.len());
    for item in items {
        let map = object(item, "weather.forecast")?;
        check_keys(
            map,
            &[
                "datetime",
                "condition",
                "temperature",
                "templow",
                "precipitation",
            ],
            "weather.forecast",
        )?;
        let precipitation =
            nullable_number(map, "precipitation", "weather.forecast.precipitation")?;
        if precipitation.is_some_and(|value| value < 0.0) {
            return Err(DashboardError::Malformed("weather.forecast.precipitation"));
        }
        forecast.push(ForecastPeriod {
            datetime: timestamp_field(map, "datetime", "weather.forecast.datetime")?,
            condition: nullable_string(
                map,
                "condition",
                "weather.forecast.condition",
                0,
                MAX_CONDITION_CHARS,
            )?,
            temperature: nullable_number(map, "temperature", "weather.forecast.temperature")?,
            templow: nullable_number(map, "templow", "weather.forecast.templow")?,
            precipitation,
        });
    }
    Ok(forecast)
}

fn parse_sensor_section(
    value: &Value,
    prefix: &'static str,
) -> Result<SensorSection, DashboardError> {
    let map = object(value, prefix)?;
    check_keys(map, &["status", "updated_at", "reason", "items"], prefix)?;
    let items_field = if prefix == "pc" {
        "pc.items"
    } else {
        "home.items"
    };
    let items = required(map, "items", items_field)?
        .as_array()
        .ok_or(DashboardError::Malformed(items_field))?;
    if items.len() > MAX_SECTION_ITEMS {
        return Err(DashboardError::Malformed(items_field));
    }
    let mut cards = Vec::with_capacity(items.len());
    for item in items {
        cards.push(parse_card(item)?);
    }
    let updated_field = if prefix == "pc" {
        "pc.updated_at"
    } else {
        "home.updated_at"
    };
    let reason_field = if prefix == "pc" {
        "pc.reason"
    } else {
        "home.reason"
    };
    let status_field = if prefix == "pc" {
        "pc.status"
    } else {
        "home.status"
    };
    Ok(SensorSection {
        status: section_status(map, "status", status_field)?,
        updated_at: nullable_timestamp(map, "updated_at", updated_field)?,
        reason: optional_reason(map, "reason", reason_field)?,
        items: cards,
    })
}

fn parse_card(value: &Value) -> Result<SensorCard, DashboardError> {
    let map = object(value, "card")?;
    check_keys(
        map,
        &[
            "id",
            "label",
            "value",
            "unit",
            "quality",
            "freshness",
            "source",
            "source_label",
            "group_label",
        ],
        "card",
    )?;
    let id = required_string(map, "id", "card.id", 1, MAX_TEXT_CHARS)?;
    if !valid_card_id(&id) {
        return Err(DashboardError::Malformed("card.id"));
    }
    let label = required_string(map, "label", "card.label", 1, MAX_TEXT_CHARS)?;
    if label.trim().is_empty() {
        return Err(DashboardError::Malformed("card.label"));
    }
    let value = nullable_number(map, "value", "card.value")?;
    let unit = nullable_string(map, "unit", "card.unit", 1, MAX_UNIT_CHARS)?;
    let quality = quality_field(map, "quality")?;
    let freshness = freshness_field(map, "freshness")?;
    let source = source_field(map, "source")?;
    let source_label =
        required_string(map, "source_label", "card.source_label", 1, MAX_TEXT_CHARS)?;
    if source_label != source.label() {
        return Err(DashboardError::Malformed("card.source_label"));
    }
    let group_label = optional_string(map, "group_label", "card.group_label", 1, MAX_TEXT_CHARS)?;
    if value.is_some()
        && (quality != SensorQuality::Ok || freshness == SensorFreshness::Unavailable)
    {
        return Err(DashboardError::Malformed("card.value"));
    }
    Ok(SensorCard {
        id,
        label,
        value,
        unit,
        quality,
        freshness,
        source,
        source_label,
        group_label,
    })
}
