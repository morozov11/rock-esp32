use serde_json::{Value, json};

use crate::dashboard::{
    DASHBOARD_VERSION, DashboardError, DashboardMessage, MAX_DASHBOARD_FRAME_BYTES,
    MAX_DASHBOARD_SNAPSHOT_BYTES, SectionStatus, SensorFreshness, SensorQuality, SensorSource,
    parse_dashboard_frame, parse_device_snapshot, parse_snapshot, server_supports_dashboard,
    subscribe_message,
};

fn valid_snapshot() -> Value {
    json!({
        "version": DASHBOARD_VERSION,
        "generated_at": "2026-11-12T13:00:00Z",
        "weather": {
            "status": "fresh",
            "updated_at": "2026-11-12T12:55:00Z",
            "forecast_status": "fresh",
            "units": {
                "temperature": "°C",
                "humidity": "%",
                "wind_speed": "km/h",
                "precipitation": "mm"
            },
            "current": {
                "condition": "cloudy",
                "temperature": 1.9,
                "humidity": 95.0,
                "wind_speed": 20.2,
                "observed_at": "2026-11-12T12:55:00Z"
            },
            "forecast": [{
                "datetime": "2026-11-13T00:00:00Z",
                "condition": "rainy",
                "temperature": 2.5,
                "templow": -0.5,
                "precipitation": 3.25
            }]
        },
        "pc": {
            "status": "fresh",
            "updated_at": "2026-11-12T12:55:00Z",
            "items": [{
                "id": "pc.cpu_usage",
                "label": "CPU",
                "value": 17.4,
                "unit": "%",
                "quality": "ok",
                "freshness": "fresh",
                "source": "home_assistant",
                "source_label": "Home Assistant",
                "group_label": "PC"
            }]
        },
        "home": {
            "status": "fresh",
            "updated_at": "2026-11-12T12:55:00Z",
            "items": [{
                "id": "home_assistant.00000000000000000000000000000001.aaaaaaaaaaaaaaaa",
                "label": "Living room temperature",
                "value": 21.5,
                "unit": "°C",
                "quality": "ok",
                "freshness": "fresh",
                "source": "home_assistant",
                "source_label": "Home Assistant"
            }, {
                "id": "yandex_smart_home.fa0a6fbf3b23dbae",
                "label": "Температура",
                "value": 21.2,
                "unit": "°C",
                "quality": "ok",
                "freshness": "fresh",
                "source": "yandex_smart_home",
                "source_label": "Яндекс Дом",
                "group_label": "Спальня"
            }]
        }
    })
}

fn etag_nibble(hex: &str) -> String {
    format!("\"sha256:{}\"", hex.repeat(64))
}

fn device_snapshot(version: Value) -> Value {
    json!({"revision": 1, "etag": etag_nibble("a"), "snapshot": version})
}

fn dashboard_frame(kind: &str, payload: Value) -> Vec<u8> {
    serde_json::to_vec(&json!({
        "protocol_version": 1,
        "message_id": "10000000-0000-4000-8000-000000000036",
        "type": kind,
        "sent_at": "2026-12-18T12:00:00Z",
        "payload": payload
    }))
    .unwrap()
}

#[test]
fn parses_valid_snapshot_with_provenance_and_bounds() {
    let snapshot = valid_snapshot();
    let parsed = parse_snapshot(&serde_json::to_vec(&snapshot).unwrap()).unwrap();
    assert_eq!(parsed.version, DASHBOARD_VERSION);
    assert_eq!(parsed.weather.status, SectionStatus::Fresh);
    assert_eq!(
        parsed.weather.current.as_ref().unwrap().temperature,
        Some(1.9)
    );
    assert_eq!(parsed.weather.forecast.len(), 1);
    assert_eq!(parsed.pc.items[0].quality, SensorQuality::Ok);
    assert_eq!(parsed.pc.items[0].freshness, SensorFreshness::Fresh);
    assert_eq!(parsed.home.items[0].source, SensorSource::HomeAssistant);
    assert_eq!(parsed.home.items[1].source, SensorSource::YandexSmartHome);
    assert_eq!(parsed.home.items[1].source_label, "Яндекс Дом");

    let device = device_snapshot(snapshot.clone());
    let parsed_device = parse_device_snapshot(&serde_json::to_vec(&device).unwrap()).unwrap();
    assert_eq!(parsed_device.revision, 1);
    assert_eq!(parsed_device.etag, etag_nibble("a"));
    assert_eq!(parsed_device.snapshot, parsed);

    let frame = dashboard_frame("dashboard.snapshot", device);
    let message = parse_dashboard_frame(&frame).unwrap();
    assert!(matches!(message, DashboardMessage::Snapshot(ref s) if s == &parsed_device));

    let unchanged = dashboard_frame(
        "dashboard.unchanged",
        json!({"revision": 1, "etag": etag_nibble("a")}),
    );
    assert_eq!(
        parse_dashboard_frame(&unchanged).unwrap(),
        DashboardMessage::Unchanged {
            revision: 1,
            etag: etag_nibble("a")
        }
    );

    let subscribe = subscribe_message(
        "10000000-0000-4000-8000-000000000035",
        "2026-12-18T12:00:00Z",
        None,
    );
    assert_eq!(subscribe["type"], "dashboard.subscribe");
    assert_eq!(subscribe["payload"], json!({}));
    let subscribe_etag = subscribe_message(
        "10000000-0000-4000-8000-000000000035",
        "2026-12-18T12:00:00Z",
        Some(&etag_nibble("a")),
    );
    assert_eq!(subscribe_etag["payload"]["if_none_match"], etag_nibble("a"));
}

#[test]
fn rejects_malformed_snapshot_fields_deterministically() {
    let base = valid_snapshot();
    let mut cases: Vec<(Value, DashboardError)> = Vec::new();

    let mut missing_version = base.clone();
    missing_version.as_object_mut().unwrap().remove("version");
    cases.push((missing_version, DashboardError::Malformed("version")));

    let mut unsupported = base.clone();
    unsupported["version"] = json!(2);
    cases.push((unsupported, DashboardError::UnsupportedVersion));

    let mut bad_time = base.clone();
    bad_time["generated_at"] = json!("not-a-timestamp");
    cases.push((bad_time, DashboardError::Malformed("generated_at")));

    let mut extra = base.clone();
    extra["unexpected"] = json!(true);
    cases.push((extra, DashboardError::Malformed("snapshot")));

    let mut bad_status = base.clone();
    bad_status["weather"]["status"] = json!("unknown");
    cases.push((bad_status, DashboardError::Malformed("weather.status")));

    let mut bad_unit = base.clone();
    bad_unit["weather"]["units"]["temperature"] = json!("kelvin");
    cases.push((
        bad_unit,
        DashboardError::Malformed("weather.units.temperature"),
    ));

    let mut bad_humidity = base.clone();
    bad_humidity["weather"]["current"]["humidity"] = json!(101.0);
    cases.push((
        bad_humidity,
        DashboardError::Malformed("weather.current.humidity"),
    ));

    let mut missing_weather_current = base.clone();
    missing_weather_current["weather"]
        .as_object_mut()
        .unwrap()
        .remove("current");
    cases.push((
        missing_weather_current,
        DashboardError::Malformed("weather.current"),
    ));

    let mut missing_card_label = base.clone();
    missing_card_label["pc"]["items"][0]
        .as_object_mut()
        .unwrap()
        .remove("label");
    cases.push((missing_card_label, DashboardError::Malformed("card.label")));

    let mut control_label = base.clone();
    control_label["pc"]["items"][0]["label"] = json!("CPU\u{0007}");
    cases.push((control_label, DashboardError::Malformed("card.label")));

    let mut long_label = base.clone();
    long_label["pc"]["items"][0]["label"] = json!("x".repeat(129));
    cases.push((long_label, DashboardError::Malformed("card.label")));

    let mut native_id = base.clone();
    native_id["home"]["items"][0]["id"] = json!("sensor.room_temperature");
    cases.push((native_id, DashboardError::Malformed("card.id")));

    let mut bad_provenance = base.clone();
    bad_provenance["home"]["items"][1]["source_label"] = json!("Home Assistant");
    cases.push((
        bad_provenance,
        DashboardError::Malformed("card.source_label"),
    ));

    let mut unavailable_with_value = base.clone();
    unavailable_with_value["pc"]["items"][0]["value"] = json!(17.4);
    unavailable_with_value["pc"]["items"][0]["quality"] = json!("unavailable");
    cases.push((
        unavailable_with_value,
        DashboardError::Malformed("card.value"),
    ));

    let mut unknown_card_field = base.clone();
    unknown_card_field["pc"]["items"][0]["secret"] = json!("x");
    cases.push((unknown_card_field, DashboardError::Malformed("card")));

    for (case, expected) in cases {
        let bytes = serde_json::to_vec(&case).unwrap();
        assert_eq!(parse_snapshot(&bytes), Err(expected));
    }
    assert_eq!(
        parse_snapshot(b""),
        Err(DashboardError::Malformed("snapshot"))
    );
    assert_eq!(
        parse_snapshot(b"{not json"),
        Err(DashboardError::Malformed("snapshot"))
    );

    let mut device = device_snapshot(base.clone());
    device["revision"] = json!(0);
    assert_eq!(
        parse_device_snapshot(&serde_json::to_vec(&device).unwrap()),
        Err(DashboardError::Malformed("revision"))
    );
    let mut device = device_snapshot(base.clone());
    device["etag"] = json!("sha256:not-a-strong-etag");
    assert_eq!(
        parse_device_snapshot(&serde_json::to_vec(&device).unwrap()),
        Err(DashboardError::Malformed("etag"))
    );
    let mut device = device_snapshot(base);
    device["extra"] = json!(1);
    assert_eq!(
        parse_device_snapshot(&serde_json::to_vec(&device).unwrap()),
        Err(DashboardError::Malformed("device_snapshot"))
    );
}

#[test]
fn rejects_oversized_and_over_limit_payloads() {
    let oversized = vec![b' '; MAX_DASHBOARD_SNAPSHOT_BYTES + 1];
    assert_eq!(parse_snapshot(&oversized), Err(DashboardError::Oversized));
    let oversized_device = vec![b' '; 20_481];
    assert_eq!(
        parse_device_snapshot(&oversized_device),
        Err(DashboardError::Oversized)
    );
    let oversized_frame = vec![b' '; MAX_DASHBOARD_FRAME_BYTES + 1];
    assert_eq!(
        parse_dashboard_frame(&oversized_frame),
        Err(DashboardError::Oversized)
    );

    let base = valid_snapshot();
    let mut too_many_cards = base.clone();
    let card = base["pc"]["items"][0].clone();
    too_many_cards["pc"]["items"] = Value::Array(vec![card; 9]);
    assert_eq!(
        parse_snapshot(&serde_json::to_vec(&too_many_cards).unwrap()),
        Err(DashboardError::Malformed("pc.items"))
    );

    let mut too_many_forecast = base.clone();
    let day = base["weather"]["forecast"][0].clone();
    too_many_forecast["weather"]["forecast"] = Value::Array(vec![day; 4]);
    assert_eq!(
        parse_snapshot(&serde_json::to_vec(&too_many_forecast).unwrap()),
        Err(DashboardError::Malformed("weather.forecast"))
    );

    // A frame below the frame ceiling whose snapshot body still exceeds the snapshot limit.
    let mut big_snapshot = base;
    big_snapshot["padding"] = json!("x".repeat(17_000));
    let frame = dashboard_frame("dashboard.snapshot", device_snapshot(big_snapshot));
    assert!(frame.len() <= MAX_DASHBOARD_FRAME_BYTES);
    assert_eq!(
        parse_dashboard_frame(&frame),
        Err(DashboardError::Oversized)
    );
}

#[test]
fn accepts_unavailable_empty_snapshot_and_max_unicode_label() {
    let empty = json!({
        "version": 1,
        "generated_at": "2026-11-12T13:00:00Z",
        "weather": {
            "status": "unavailable",
            "updated_at": null,
            "reason": "weather_unavailable",
            "forecast_status": "unavailable",
            "units": {
                "temperature": null,
                "humidity": null,
                "wind_speed": null,
                "precipitation": null
            },
            "current": null,
            "forecast": []
        },
        "pc": {
            "status": "unavailable",
            "updated_at": null,
            "reason": "sensors_unavailable",
            "items": []
        },
        "home": {
            "status": "unavailable",
            "updated_at": null,
            "items": []
        }
    });
    let parsed = parse_snapshot(&serde_json::to_vec(&empty).unwrap()).unwrap();
    assert_eq!(parsed.weather.status, SectionStatus::Unavailable);
    assert_eq!(parsed.weather.forecast_status, SectionStatus::Unavailable);
    assert!(parsed.weather.current.is_none());
    assert!(parsed.weather.forecast.is_empty());
    assert!(parsed.pc.items.is_empty());
    assert!(parsed.home.items.is_empty());
    assert_eq!(parsed.home.reason, None);

    let mut max_label = valid_snapshot();
    let unicode_label = "ж".repeat(128);
    max_label["pc"]["items"][0]["label"] = json!(unicode_label);
    let parsed = parse_snapshot(&serde_json::to_vec(&max_label).unwrap()).unwrap();
    assert_eq!(parsed.pc.items[0].label.chars().count(), 128);
    max_label["pc"]["items"][0]["label"] = json!("ж".repeat(129));
    assert_eq!(
        parse_snapshot(&serde_json::to_vec(&max_label).unwrap()),
        Err(DashboardError::Malformed("card.label"))
    );
}

#[test]
fn welcome_capability_gates_dashboard_subscription_for_legacy_servers() {
    assert!(!server_supports_dashboard(&json!({})));
    assert!(!server_supports_dashboard(&json!({"capabilities": []})));
    assert!(!server_supports_dashboard(
        &json!({"capabilities": ["other"]})
    ));
    assert!(!server_supports_dashboard(
        &json!({"capabilities": "dashboard"})
    ));
    assert!(server_supports_dashboard(
        &json!({"capabilities": ["other", "dashboard"]})
    ));
}
