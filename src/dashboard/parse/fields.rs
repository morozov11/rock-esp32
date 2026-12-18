//! Low-level bounded field parsers shared by the dashboard snapshot validator.

use serde_json::{Map, Value};

use crate::dashboard::model::{
    MAX_CONDITION_CHARS, MAX_REASON_CHARS, MAX_TEXT_CHARS, MAX_UNIT_CHARS, SectionStatus,
    SensorFreshness, SensorQuality, SensorSource,
};
use crate::dashboard::parse::DashboardError;

pub(super) fn object<'a>(
    value: &'a Value,
    field: &'static str,
) -> Result<&'a Map<String, Value>, DashboardError> {
    value.as_object().ok_or(DashboardError::Malformed(field))
}

pub(super) fn check_keys(
    map: &Map<String, Value>,
    allowed: &[&str],
    field: &'static str,
) -> Result<(), DashboardError> {
    if map.keys().all(|key| allowed.contains(&key.as_str())) {
        Ok(())
    } else {
        Err(DashboardError::Malformed(field))
    }
}

pub(super) fn required<'a>(
    map: &'a Map<String, Value>,
    key: &str,
    field: &'static str,
) -> Result<&'a Value, DashboardError> {
    map.get(key).ok_or(DashboardError::Malformed(field))
}

fn bounded_string(
    value: &Value,
    field: &'static str,
    min: usize,
    max: usize,
) -> Result<String, DashboardError> {
    let text = value.as_str().ok_or(DashboardError::Malformed(field))?;
    let chars = text.chars().count();
    if chars < min || chars > max || text.chars().any(char::is_control) {
        return Err(DashboardError::Malformed(field));
    }
    Ok(text.to_owned())
}

pub(super) fn required_string(
    map: &Map<String, Value>,
    key: &str,
    field: &'static str,
    min: usize,
    max: usize,
) -> Result<String, DashboardError> {
    bounded_string(required(map, key, field)?, field, min, max)
}

pub(super) fn nullable_string(
    map: &Map<String, Value>,
    key: &str,
    field: &'static str,
    min: usize,
    max: usize,
) -> Result<Option<String>, DashboardError> {
    let value = required(map, key, field)?;
    if value.is_null() {
        Ok(None)
    } else {
        bounded_string(value, field, min, max).map(Some)
    }
}

pub(super) fn optional_string(
    map: &Map<String, Value>,
    key: &str,
    field: &'static str,
    min: usize,
    max: usize,
) -> Result<Option<String>, DashboardError> {
    match map.get(key) {
        None | Some(Value::Null) => Ok(None),
        Some(value) => bounded_string(value, field, min, max).map(Some),
    }
}

fn timestamp_text(text: &str, field: &'static str) -> Result<String, DashboardError> {
    if text.is_empty()
        || text.chars().count() > MAX_CONDITION_CHARS
        || text.chars().any(char::is_control)
        || text.trim() != text
        || crate::device_control::parse_rfc3339_to_ms(text).is_none()
    {
        return Err(DashboardError::Malformed(field));
    }
    Ok(text.to_owned())
}

pub(super) fn timestamp_field(
    map: &Map<String, Value>,
    key: &str,
    field: &'static str,
) -> Result<String, DashboardError> {
    let value = required(map, key, field)?;
    let text = value.as_str().ok_or(DashboardError::Malformed(field))?;
    timestamp_text(text, field)
}

pub(super) fn nullable_timestamp(
    map: &Map<String, Value>,
    key: &str,
    field: &'static str,
) -> Result<Option<String>, DashboardError> {
    let value = required(map, key, field)?;
    if value.is_null() {
        Ok(None)
    } else {
        let text = value.as_str().ok_or(DashboardError::Malformed(field))?;
        timestamp_text(text, field).map(Some)
    }
}

pub(super) fn nullable_number(
    map: &Map<String, Value>,
    key: &str,
    field: &'static str,
) -> Result<Option<f64>, DashboardError> {
    let value = required(map, key, field)?;
    if value.is_null() {
        return Ok(None);
    }
    let number = value.as_f64().ok_or(DashboardError::Malformed(field))?;
    if !number.is_finite() {
        return Err(DashboardError::Malformed(field));
    }
    Ok(Some(number))
}

pub(super) fn nullable_unit(
    map: &Map<String, Value>,
    key: &str,
    field: &'static str,
    allowed: &[&str],
) -> Result<Option<String>, DashboardError> {
    match nullable_string(map, key, field, 1, MAX_UNIT_CHARS)? {
        Some(unit) if allowed.contains(&unit.as_str()) => Ok(Some(unit)),
        Some(_) => Err(DashboardError::Malformed(field)),
        None => Ok(None),
    }
}

pub(super) fn optional_reason(
    map: &Map<String, Value>,
    key: &str,
    field: &'static str,
) -> Result<Option<String>, DashboardError> {
    optional_string(map, key, field, 1, MAX_REASON_CHARS)
}

pub(super) fn section_status(
    map: &Map<String, Value>,
    key: &str,
    field: &'static str,
) -> Result<SectionStatus, DashboardError> {
    match required(map, key, field)?.as_str() {
        Some("fresh") => Ok(SectionStatus::Fresh),
        Some("stale") => Ok(SectionStatus::Stale),
        Some("unavailable") => Ok(SectionStatus::Unavailable),
        _ => Err(DashboardError::Malformed(field)),
    }
}

pub(super) fn quality_field(
    map: &Map<String, Value>,
    key: &str,
) -> Result<SensorQuality, DashboardError> {
    match required(map, key, "card.quality")?.as_str() {
        Some("ok") => Ok(SensorQuality::Ok),
        Some("unknown") => Ok(SensorQuality::Unknown),
        Some("unavailable") => Ok(SensorQuality::Unavailable),
        _ => Err(DashboardError::Malformed("card.quality")),
    }
}

pub(super) fn freshness_field(
    map: &Map<String, Value>,
    key: &str,
) -> Result<SensorFreshness, DashboardError> {
    match required(map, key, "card.freshness")?.as_str() {
        Some("fresh") => Ok(SensorFreshness::Fresh),
        Some("stale") => Ok(SensorFreshness::Stale),
        Some("unavailable") => Ok(SensorFreshness::Unavailable),
        _ => Err(DashboardError::Malformed("card.freshness")),
    }
}

pub(super) fn source_field(
    map: &Map<String, Value>,
    key: &str,
) -> Result<SensorSource, DashboardError> {
    match required(map, key, "card.source")?.as_str() {
        Some("home_assistant") => Ok(SensorSource::HomeAssistant),
        Some("yandex_smart_home") => Ok(SensorSource::YandexSmartHome),
        _ => Err(DashboardError::Malformed("card.source")),
    }
}

pub(super) fn valid_card_id(id: &str) -> bool {
    if id.chars().count() > MAX_TEXT_CHARS || !id.is_ascii() {
        return false;
    }
    if let Some(rest) = id.strip_prefix("pc.") {
        return !rest.is_empty()
            && rest
                .bytes()
                .all(|byte| matches!(byte, b'a'..=b'z' | b'0'..=b'9' | b'_'));
    }
    if let Some(rest) = id.strip_prefix("home_assistant.") {
        let mut parts = rest.split('.');
        return matches!(
            (parts.next(), parts.next(), parts.next()),
            (Some(left), Some(right), None)
                if lower_hex(left, 32) && lower_hex(right, 16)
        );
    }
    if let Some(rest) = id.strip_prefix("yandex_smart_home.") {
        return lower_hex(rest, 16);
    }
    false
}

fn lower_hex(value: &str, expected_len: usize) -> bool {
    value.len() == expected_len
        && value
            .bytes()
            .all(|byte| matches!(byte, b'0'..=b'9' | b'a'..=b'f'))
}
