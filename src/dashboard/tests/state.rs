use serde_json::{Value, json};

use crate::dashboard::{
    DASHBOARD_STALE_AFTER_MS, DASHBOARD_SUBSCRIBE_TIMEOUT_MS, DashboardClient, DashboardError,
    DashboardState, DeviceDashboardSnapshot, SectionStatus, SensorFreshness, parse_device_snapshot,
};

fn etag(hex: &str) -> String {
    format!("\"sha256:{}\"", hex.repeat(64))
}

fn snapshot_value(status: &str, revision: u64, etag_hex: &str, value: f64) -> Value {
    json!({
        "revision": revision,
        "etag": etag(etag_hex),
        "snapshot": {
            "version": 1,
            "generated_at": "2026-11-12T13:00:00Z",
            "weather": {
                "status": status,
                "updated_at": if status == "unavailable" { Value::Null } else { json!("2026-11-12T12:55:00Z") },
                "reason": if status == "unavailable" { json!("weather_unavailable") } else { Value::Null },
                "forecast_status": status,
                "units": {
                    "temperature": if status == "unavailable" { Value::Null } else { json!("°C") },
                    "humidity": if status == "unavailable" { Value::Null } else { json!("%") },
                    "wind_speed": if status == "unavailable" { Value::Null } else { json!("km/h") },
                    "precipitation": if status == "unavailable" { Value::Null } else { json!("mm") }
                },
                "current": if status == "unavailable" { Value::Null } else { json!({
                    "condition": "cloudy",
                    "temperature": value,
                    "humidity": 95.0,
                    "wind_speed": 20.2,
                    "observed_at": "2026-11-12T12:55:00Z"
                }) },
                "forecast": if status == "unavailable" { json!([]) } else { json!([{
                    "datetime": "2026-11-13T00:00:00Z",
                    "condition": "rainy",
                    "temperature": 2.5,
                    "templow": -0.5,
                    "precipitation": 3.25
                }]) }
            },
            "pc": {
                "status": status,
                "updated_at": if status == "unavailable" { Value::Null } else { json!("2026-11-12T12:55:00Z") },
                "reason": if status == "unavailable" { json!("sensors_unavailable") } else { Value::Null },
                "items": [{
                    "id": "pc.cpu_usage",
                    "label": "CPU",
                    "value": if status == "unavailable" { Value::Null } else { json!(value) },
                    "unit": "%",
                    "quality": if status == "unavailable" { "unavailable" } else { "ok" },
                    "freshness": if status == "unavailable" { "unavailable" } else { "fresh" },
                    "source": "home_assistant",
                    "source_label": "Home Assistant",
                    "group_label": "PC"
                }]
            },
            "home": {
                "status": status,
                "updated_at": if status == "unavailable" { Value::Null } else { json!("2026-11-12T12:55:00Z") },
                "items": []
            }
        }
    })
}

fn snapshot(status: &str, revision: u64, etag_hex: &str, value: f64) -> DeviceDashboardSnapshot {
    let value = snapshot_value(status, revision, etag_hex, value);
    parse_device_snapshot(&serde_json::to_vec(&value).unwrap()).unwrap()
}

#[test]
fn loading_ready_unchanged_and_no_needless_redraw() {
    let mut client = DashboardClient::new();
    assert_eq!(client.state(), DashboardState::Loading);
    assert!(client.cache().is_none());

    assert!(client.session_started(1_000, true));
    assert_eq!(client.state(), DashboardState::Loading);
    assert_eq!(
        client.tick(1_000),
        Some(crate::dashboard::DashboardSubscribe {
            if_none_match: None
        })
    );
    assert_eq!(client.tick(1_001), None);

    let first = snapshot("fresh", 1, "1", 1.9);
    assert!(client.on_snapshot(2_000, first.clone()));
    assert_eq!(client.state(), DashboardState::Ready);
    let ready_revision = client.ui_revision();
    assert_eq!(client.cache().unwrap().content_revision, 1);
    assert_eq!(client.cache().unwrap().received_at_ms, 2_000);
    assert_eq!(client.cache().unwrap().confirmed_at_ms, 2_000);

    // Identical ETag push updates confirmation timestamps without redrawing.
    assert!(!client.on_snapshot(90_000, snapshot("fresh", 1, "1", 1.9)));
    assert_eq!(client.ui_revision(), ready_revision);
    assert_eq!(client.cache().unwrap().received_at_ms, 2_000);
    assert_eq!(client.cache().unwrap().confirmed_at_ms, 90_000);

    // Unchanged acknowledgement is idempotent and does not replace the cached snapshot.
    assert_eq!(client.on_unchanged(150_000, 1, &etag("1")), Ok(()));
    assert_eq!(client.ui_revision(), ready_revision);
    assert_eq!(client.cache().unwrap().confirmed_at_ms, 150_000);
    assert_eq!(client.cache().unwrap().content_revision, 1);

    // A changed ETag replaces the cache and bumps content/ui revisions.
    assert!(client.on_snapshot(210_000, snapshot("fresh", 2, "2", 42.0)));
    assert_eq!(client.ui_revision(), ready_revision + 1);
    assert_eq!(client.cache().unwrap().content_revision, 2);
    assert_eq!(client.cache().unwrap().envelope.revision, 2);
    assert_eq!(
        client.cache().unwrap().snapshot().pc.items[0].value,
        Some(42.0)
    );
}

#[test]
fn stale_after_timeout_and_unchanged_restores_ready() {
    let mut client = DashboardClient::new();
    client.session_started(1_000, true);
    assert!(client.tick(1_000).is_some());
    client.on_snapshot(2_000, snapshot("fresh", 1, "a", 17.4));

    assert_eq!(client.tick(2_000 + DASHBOARD_STALE_AFTER_MS - 1), None);
    assert_eq!(client.state(), DashboardState::Ready);
    assert_eq!(client.tick(2_000 + DASHBOARD_STALE_AFTER_MS), None);
    assert_eq!(client.state(), DashboardState::Stale);
    assert_eq!(client.diagnostic(), "stale_timeout");
    assert!(client.cache().is_some());
    let stale_revision = client.ui_revision();

    // Backoff is applied before resubscribing with the cached ETag.
    assert_eq!(client.tick(2_000 + DASHBOARD_STALE_AFTER_MS + 4_999), None);
    let retry_at = 2_000 + DASHBOARD_STALE_AFTER_MS + 5_000;
    assert_eq!(
        client.tick(retry_at),
        Some(crate::dashboard::DashboardSubscribe {
            if_none_match: Some(etag("a"))
        })
    );
    assert_eq!(client.tick(retry_at + 1), None);

    assert_eq!(client.on_unchanged(retry_at + 2_000, 3, &etag("a")), Ok(()));
    assert_eq!(client.state(), DashboardState::Ready);
    assert_eq!(client.diagnostic(), "");
    assert!(client.ui_revision() > stale_revision);
    assert_eq!(client.cache().unwrap().received_at_ms, 2_000);
    assert_eq!(client.cache().unwrap().confirmed_at_ms, retry_at + 2_000);
}

#[test]
fn errors_and_timeouts_enter_unavailable_with_bounded_backoff() {
    let mut client = DashboardClient::new();
    client.session_started(0, true);
    assert!(client.tick(0).is_some());
    assert!(client.on_subscribe_error(100, "rate_limited"));
    assert_eq!(client.state(), DashboardState::Unavailable);
    assert_eq!(client.diagnostic(), "rate_limited");
    // No immediate retry flood: first backoff is 5 seconds.
    assert_eq!(client.tick(5_099), None);
    assert!(client.tick(5_100).is_some());

    // An unrelated protocol error after a response cannot reset an established subscription.
    client.on_snapshot(6_000, snapshot("fresh", 1, "b", 10.0));
    assert!(!client.on_subscribe_error(6_100, "rate_limited"));
    assert_eq!(client.state(), DashboardState::Ready);

    // Subscribe acknowledgement timeout without cache becomes unavailable.
    let mut timeout_client = DashboardClient::new();
    timeout_client.session_started(0, true);
    assert!(timeout_client.tick(0).is_some());
    assert_eq!(
        timeout_client.tick(DASHBOARD_SUBSCRIBE_TIMEOUT_MS - 1),
        None
    );
    assert_eq!(timeout_client.state(), DashboardState::Loading);
    assert_eq!(timeout_client.tick(DASHBOARD_SUBSCRIBE_TIMEOUT_MS), None);
    assert_eq!(timeout_client.state(), DashboardState::Unavailable);
    assert_eq!(timeout_client.diagnostic(), "subscribe_timeout");
    assert!(timeout_client.cache().is_none());

    // Backoff grows to a 60 second cap across repeated failures.
    let mut backoff_client = DashboardClient::new();
    backoff_client.session_started(0, true);
    assert!(backoff_client.tick(0).is_some());
    assert!(backoff_client.on_subscribe_error(0, "invalid_payload"));
    let mut now = 0u64;
    let mut observed = Vec::new();
    for _ in 0..5 {
        let mut next = None;
        for step in 1..=60_001u64 {
            if backoff_client.tick(now + step).is_some() {
                next = Some(step);
                break;
            }
        }
        let interval = next.expect("retry must be scheduled");
        observed.push(interval);
        now += interval;
        assert!(backoff_client.on_subscribe_error(now, "invalid_payload"));
    }
    assert_eq!(observed, vec![5_000, 15_000, 30_000, 60_000, 60_000]);
    assert_eq!(backoff_client.state(), DashboardState::Unavailable);
}

#[test]
fn malformed_payload_preserves_last_valid_cache_as_stale() {
    let mut client = DashboardClient::new();
    client.session_started(0, true);
    assert!(client.tick(0).is_some());
    client.on_snapshot(1_000, snapshot("fresh", 1, "c", 17.4));
    let cached_revision = client.cache().unwrap().content_revision;
    let cached_items = client.cache().unwrap().snapshot().pc.items.len();

    assert!(client.on_error(2_000, DashboardError::Oversized));
    assert_eq!(client.state(), DashboardState::Stale);
    assert_eq!(client.diagnostic(), "oversized");
    assert_eq!(client.cache().unwrap().content_revision, cached_revision);
    assert_eq!(
        client.cache().unwrap().snapshot().pc.items.len(),
        cached_items
    );
    assert_eq!(
        client.cache().unwrap().snapshot().pc.items[0].value,
        Some(17.4)
    );

    // Mismatched unchanged acknowledgement is also rejected without dropping cache.
    assert!(client.tick(7_000).is_some());
    assert_eq!(
        client.on_unchanged(7_500, 1, &etag("d")),
        Err("unchanged_mismatch")
    );
    assert_eq!(client.state(), DashboardState::Stale);
    assert_eq!(client.diagnostic(), "unchanged_mismatch");
    assert!(client.cache().is_some());
}

#[test]
fn offline_preserves_cache_and_reconnect_uses_etag() {
    let mut client = DashboardClient::new();
    assert!(client.session_started(100, true));
    assert!(client.tick(100).is_some());
    client.on_snapshot(1_000, snapshot("fresh", 4, "e", 23.0));
    assert_eq!(client.state(), DashboardState::Ready);

    assert!(client.session_ended(2_000));
    assert_eq!(client.state(), DashboardState::Offline);
    assert!(client.tick(2_001).is_none());
    assert!(client.cache().is_some());
    assert_eq!(client.cache().unwrap().envelope.revision, 4);
    assert_eq!(
        client.cache().unwrap().snapshot().pc.items[0].value,
        Some(23.0)
    );

    // Reconnect marks cached data stale until the server confirms it.
    assert!(client.session_started(10_000, true));
    assert_eq!(client.state(), DashboardState::Stale);
    assert_eq!(
        client.tick(10_000),
        Some(crate::dashboard::DashboardSubscribe {
            if_none_match: Some(etag("e"))
        })
    );
    assert_eq!(client.on_unchanged(11_000, 4, &etag("e")), Ok(()));
    assert_eq!(client.state(), DashboardState::Ready);
    assert_eq!(client.tick(11_000), None);

    // A brand-new client without a cache starts in loading after reconnect.
    let mut fresh = DashboardClient::new();
    fresh.session_ended(1);
    fresh.session_started(2, true);
    assert_eq!(fresh.state(), DashboardState::Loading);
    assert!(fresh.tick(2).is_some());
}

#[test]
fn empty_snapshot_is_cached_ready_with_section_freshness_metadata() {
    let mut client = DashboardClient::new();
    client.session_started(0, true);
    client.tick(0);
    let empty = snapshot("unavailable", 1, "f", 0.0);
    assert!(client.on_snapshot(5_000, empty));
    assert_eq!(client.state(), DashboardState::Ready);
    let cached = client.cache().unwrap();
    assert_eq!(cached.snapshot().weather.status, SectionStatus::Unavailable);
    assert!(cached.snapshot().weather.forecast.is_empty());
    assert!(cached.snapshot().home.items.is_empty());
    assert_eq!(
        cached.snapshot().pc.items[0].freshness,
        SensorFreshness::Unavailable
    );
    assert_eq!(cached.snapshot().pc.items[0].value, None);

    let weather = cached.weather_freshness();
    assert_eq!(weather.status, SectionStatus::Unavailable);
    assert_eq!(weather.updated_at, None);
    assert_eq!(weather.reason, Some("weather_unavailable"));
    assert_eq!(weather.received_at_ms, 5_000);
    assert_eq!(weather.confirmed_at_ms, 5_000);
    let pc = cached.pc_freshness();
    assert_eq!(pc.reason, Some("sensors_unavailable"));
    assert_eq!(cached.home_freshness().status, SectionStatus::Unavailable);
}

#[test]
fn repeated_refreshes_and_failures_keep_cache_bounded() {
    let mut client = DashboardClient::new();
    client.session_started(0, true);
    client.tick(0);
    let mut now = 1_000u64;
    let mut expected_content_revision = 0u32;
    for index in 0..200u64 {
        let hex = format!("{:x}", (index % 16) as u8);
        let value = snapshot("fresh", index + 1, &hex, index as f64);
        let same_etag = client
            .cache()
            .is_some_and(|cached| cached.envelope.etag == value.etag);
        client.on_snapshot(now, value);
        if !same_etag {
            expected_content_revision += 1;
        }
        if index % 3 == 0 {
            client.on_error(now + 10, DashboardError::Malformed("shape"));
        }
        let cached = client.cache().unwrap();
        assert_eq!(cached.content_revision, expected_content_revision);
        assert_eq!(cached.snapshot().pc.items.len(), 1);
        assert!(cached.snapshot().weather.forecast.len() <= 3);
        assert_eq!(cached.envelope.etag.len(), 73);
        now = now.saturating_add(1_000);
    }
    // Repeated failures never grow or replace the last valid snapshot.
    let before = client.cache().unwrap().clone();
    for _ in 0..100 {
        client.on_error(now, DashboardError::Oversized);
        now = now.saturating_add(1_000);
    }
    assert_eq!(client.cache().unwrap(), &before);
    assert!(client.ui_revision() > 0);
}

#[test]
fn legacy_server_without_dashboard_capability_never_subscribes() {
    let mut client = DashboardClient::new();
    assert!(client.session_started(1_000, false));
    assert_eq!(client.state(), DashboardState::Unavailable);
    assert_eq!(client.diagnostic(), "unsupported_server");
    // No bounded retry loop: tick never asks for `dashboard.subscribe`.
    assert_eq!(client.tick(1_000), None);
    assert_eq!(
        client.tick(1_000 + DASHBOARD_SUBSCRIBE_TIMEOUT_MS * 10),
        None
    );
    assert_eq!(client.state(), DashboardState::Unavailable);

    // A protocol rejection while the first response is outstanding disables delivery
    // without touching an established subscription or scheduling a reconnect retry.
    let mut fallback = DashboardClient::new();
    fallback.session_started(0, true);
    assert!(fallback.tick(0).is_some());
    assert!(fallback.on_subscribe_unsupported("unsupported_server"));
    assert_eq!(fallback.state(), DashboardState::Unavailable);
    assert_eq!(fallback.diagnostic(), "unsupported_server");
    assert_eq!(fallback.tick(5_000), None);

    // An existing cache remains visible as stale when a legacy server connects.
    let mut cached = DashboardClient::new();
    cached.session_started(0, true);
    cached.tick(0);
    cached.on_snapshot(1_000, snapshot("fresh", 1, "7", 12.0));
    assert!(cached.session_ended(2_000));
    assert!(cached.session_started(3_000, false));
    assert_eq!(cached.state(), DashboardState::Stale);
    assert_eq!(cached.diagnostic(), "unsupported_server");
    assert_eq!(cached.tick(3_000), None);
    assert!(cached.cache().is_some());

    // Reconnecting to a server that advertises the capability resumes subscription.
    assert!(cached.session_started(4_000, true));
    assert_eq!(cached.state(), DashboardState::Stale);
    assert_eq!(cached.diagnostic(), "");
    assert_eq!(
        cached.tick(4_000),
        Some(crate::dashboard::DashboardSubscribe {
            if_none_match: Some(etag("7"))
        })
    );
}
