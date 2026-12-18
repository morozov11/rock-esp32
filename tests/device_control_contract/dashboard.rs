use super::{dashboard_fixture, fixture};
use rock_esp32::dashboard::{
    self, DashboardError, DashboardMessage, SectionStatus, SensorFreshness, SensorQuality,
    SensorSource,
};

#[test]
fn canonical_dashboard_subscribe_snapshot_and_unchanged_fixtures_match_contract() {
    let subscribe_fixture: serde_json::Value =
        serde_json::from_slice(&fixture("dashboard-subscribe-client.json")).unwrap();
    let ours = dashboard::subscribe_message(
        "10000000-0000-4000-8000-000000000035",
        "2026-12-18T12:00:00Z",
        None,
    );
    assert_eq!(ours, subscribe_fixture);

    let snapshot_frame = fixture("dashboard-snapshot-server.json");
    let parsed = dashboard::parse_dashboard_frame(&snapshot_frame).unwrap();
    let DashboardMessage::Snapshot(device) = parsed else {
        panic!("canonical snapshot frame must parse as a snapshot");
    };
    assert_eq!(device.revision, 1);
    assert!(device.etag.starts_with("\"sha256:"));
    assert_eq!(device.snapshot.version, 1);
    assert_eq!(device.snapshot.weather.status, SectionStatus::Fresh);
    assert_eq!(device.snapshot.pc.items.len(), 6);
    assert_eq!(device.snapshot.home.items.len(), 2);
    assert_eq!(device.snapshot.pc.items[0].label, "CPU");
    assert_eq!(device.snapshot.pc.items[0].value, Some(17.4));
    assert_eq!(
        device.snapshot.home.items[0].source,
        SensorSource::HomeAssistant
    );
    assert_eq!(
        device.snapshot.home.items[1].source,
        SensorSource::YandexSmartHome
    );
    assert_eq!(device.snapshot.home.items[1].source_label, "Яндекс Дом");
    assert!(device.snapshot.home.items[1].group_label.as_deref() == Some("Спальня"));

    let unchanged_frame = fixture("dashboard-unchanged-server.json");
    assert_eq!(
        dashboard::parse_dashboard_frame(&unchanged_frame).unwrap(),
        DashboardMessage::Unchanged {
            revision: 1,
            etag: "\"sha256:0000000000000000000000000000000000000000000000000000000000000000\""
                .to_owned(),
        }
    );

    // Re-subscribing with the accepted ETag is valid and bounded.
    let resubscribe = dashboard::subscribe_message(
        "10000000-0000-4000-8000-000000000035",
        "2026-12-18T12:00:00Z",
        Some(&device.etag),
    );
    assert_eq!(resubscribe["payload"]["if_none_match"], device.etag);
}

#[test]
fn canonical_dashboard_v1_fresh_stale_and_unavailable_fixtures_parse() {
    let fresh = dashboard::parse_snapshot(&dashboard_fixture("fresh.json")).unwrap();
    assert_eq!(fresh.weather.status, SectionStatus::Fresh);
    assert_eq!(fresh.weather.forecast.len(), 1);
    assert_eq!(fresh.pc.items.len(), 6);
    assert_eq!(fresh.home.items.len(), 2);
    assert_eq!(fresh.pc.items[0].quality, SensorQuality::Ok);
    assert_eq!(fresh.pc.items[0].freshness, SensorFreshness::Fresh);
    assert_eq!(fresh.home.items[0].source, SensorSource::HomeAssistant);
    assert_eq!(fresh.home.items[1].source, SensorSource::YandexSmartHome);

    let stale = dashboard::parse_snapshot(&dashboard_fixture("stale.json")).unwrap();
    assert_eq!(stale.weather.status, SectionStatus::Stale);
    assert_eq!(stale.weather.forecast_status, SectionStatus::Stale);
    assert_eq!(stale.weather.reason.as_deref(), Some("stale_observation"));
    assert_eq!(stale.pc.status, SectionStatus::Stale);
    assert_eq!(stale.home.status, SectionStatus::Stale);

    let unavailable = dashboard::parse_snapshot(&dashboard_fixture("unavailable.json")).unwrap();
    assert_eq!(unavailable.weather.status, SectionStatus::Unavailable);
    assert_eq!(
        unavailable.weather.forecast_status,
        SectionStatus::Unavailable
    );
    assert!(unavailable.weather.current.is_none());
    assert!(unavailable.weather.forecast.is_empty());
    assert_eq!(unavailable.pc.items.len(), 6);
    assert!(unavailable.pc.items.iter().all(|card| card.value.is_none()));
    assert_eq!(unavailable.pc.items[0].quality, SensorQuality::Unavailable);
    assert_eq!(
        unavailable.pc.items[0].freshness,
        SensorFreshness::Unavailable
    );
    assert!(unavailable.home.items.is_empty());
}

#[test]
fn dashboard_parser_rejects_invalid_native_ids_malformed_and_oversized_frames() {
    assert_eq!(
        dashboard::parse_snapshot(&dashboard_fixture("invalid-native-entity-id.json")),
        Err(DashboardError::Malformed("card.id"))
    );
    assert_eq!(
        dashboard::parse_dashboard_frame(&fixture("invalid-frame-missing-message-id.json")),
        Err(DashboardError::Malformed("frame"))
    );
    let oversized = vec![b' '; dashboard::MAX_DASHBOARD_FRAME_BYTES + 1];
    assert_eq!(
        dashboard::parse_dashboard_frame(&oversized),
        Err(DashboardError::Oversized)
    );

    // Corrupting a required card field is rejected deterministically without panicking.
    let mut snapshot: serde_json::Value =
        serde_json::from_slice(&dashboard_fixture("fresh.json")).unwrap();
    snapshot["pc"]["items"][0]["source_label"] = serde_json::json!("Yandex");
    assert_eq!(
        dashboard::parse_snapshot(&serde_json::to_vec(&snapshot).unwrap()),
        Err(DashboardError::Malformed("card.source_label"))
    );
}
