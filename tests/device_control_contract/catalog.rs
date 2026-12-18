use super::fixture;
use rock_esp32::device_control;
use serde_json::json;

#[test]
fn device_station_dto_and_catalog_page_parsing_and_boundaries() {
    // 1. Valid page from RS-2 catalog without stream_url
    let valid_json = json!({
        "request_id": "req-1234-abcd",
        "stations": [
            {
                "id": "station.rock_classic",
                "name": "Rock Classic Radio",
                "tags": ["rock", "classic"],
                "health": "healthy",
                "codec": "mp3",
                "bitrate_kbps": 128,
                "faviconUrl": "/api/v1/stations/station.rock_classic/icon",
                "extra_unknown_server_field": "tolerated"
            },
            {
                "id": "station.metal",
                "name": "Heavy Metal FM",
                "tags": ["metal"],
                "faviconUrl": null,
                "health": "unknown"
            }
        ],
        "next_cursor": "station.metal"
    });

    let bytes = serde_json::to_vec(&valid_json).unwrap();
    let page = device_control::parse_catalog_page(&bytes).unwrap();
    assert_eq!(page.request_id, "req-1234-abcd");
    assert_eq!(page.stations.len(), 2);
    assert_eq!(page.stations[0].id, "station.rock_classic");
    assert_eq!(page.stations[0].name, "Rock Classic Radio");
    assert_eq!(page.stations[0].tags, vec!["rock", "classic"]);
    assert_eq!(page.stations[0].health, "healthy");
    assert_eq!(page.stations[0].codec.as_deref(), Some("mp3"));
    assert_eq!(page.stations[0].bitrate_kbps, Some(128));
    assert_eq!(
        page.stations[0].favicon_url.as_deref(),
        Some("/api/v1/stations/station.rock_classic/icon")
    );
    assert_eq!(page.stations[1].favicon_url, None);
    assert_eq!(page.next_cursor.as_deref(), Some("station.metal"));

    let mut external_icon = valid_json.clone();
    external_icon["stations"][0]["faviconUrl"] = json!("https://other.example/icon.webp");
    assert!(
        device_control::parse_catalog_page(&serde_json::to_vec(&external_icon).unwrap()).is_err()
    );

    // 2. Reject oversized catalog (> 20 stations)
    let mut oversized_stations = Vec::new();
    for i in 0..21 {
        oversized_stations.push(json!({
            "id": format!("station.{}", i),
            "name": format!("Station {}", i),
            "health": "healthy"
        }));
    }
    let oversized_json = json!({
        "request_id": "req-oversized",
        "stations": oversized_stations
    });
    let oversized_bytes = serde_json::to_vec(&oversized_json).unwrap();
    assert_eq!(
        device_control::parse_catalog_page(&oversized_bytes),
        Err(device_control::CatalogError::Oversized)
    );

    // 3. Reject malformed station metadata (e.g. invalid health or empty id)
    let bad_station_json = json!({
        "request_id": "req-bad",
        "stations": [
            {
                "id": "",
                "name": "Missing ID",
                "health": "healthy"
            }
        ]
    });
    let bad_bytes = serde_json::to_vec(&bad_station_json).unwrap();
    assert_eq!(
        device_control::parse_catalog_page(&bad_bytes),
        Err(device_control::CatalogError::Malformed)
    );

    // 4. Over-tagged stations (the browser catalog has no tag cap): the page
    // parses and only the first MAX_STATION_TAGS tags survive.
    let overflow_tags: Vec<String> = (0..22).map(|i| format!("tag-{i}")).collect();
    let overtagged_json = json!({
        "request_id": "req-overtagged",
        "stations": [
            {
                "id": "station.rb-heavy",
                "name": "Over-tagged Radio",
                "tags": overflow_tags,
                "health": "unknown"
            }
        ]
    });
    let overtagged_bytes = serde_json::to_vec(&overtagged_json).unwrap();
    let page = device_control::parse_catalog_page(&overtagged_bytes).unwrap();
    assert_eq!(page.stations[0].tags.len(), 10);
    assert_eq!(page.stations[0].tags[0], "tag-0");
    assert_eq!(page.stations[0].tags[9], "tag-9");

    // 4b. Same tolerance on the search page.
    let overtagged_search = json!({
        "request_id": "req-search-overtagged",
        "stations": [
            {
                "id": "station.rb-search",
                "name": "Over-tagged Search Hit",
                "tags": overflow_tags,
                "health": "unknown"
            }
        ]
    });
    let search_bytes = serde_json::to_vec(&overtagged_search).unwrap();
    let search_page = device_control::parse_search_page(&search_bytes).unwrap();
    assert_eq!(search_page.stations[0].tags.len(), 10);
}

#[test]
fn device_search_page_parsing_and_boundaries() {
    let search_json = json!({
        "request_id": "req-search-5678",
        "stations": [
            {
                "id": "station.alternative",
                "name": "Alternative Rock",
                "health": "healthy"
            }
        ]
    });
    let bytes = serde_json::to_vec(&search_json).unwrap();
    let page = device_control::parse_search_page(&bytes).unwrap();
    assert_eq!(page.request_id, "req-search-5678");
    assert_eq!(page.stations.len(), 1);
    assert_eq!(page.stations[0].id, "station.alternative");
}

#[test]
fn station_play_station_envelope_construction() {
    let envelope = device_control::station_play_station(
        "10000000-0000-4000-8000-000000000010",
        "2026-09-11T12:00:00Z",
        "70000000-0000-4000-8000-000000000001",
        "40000000-0000-4000-8000-000000000001",
        "station.rock_classic",
    );

    assert_eq!(envelope["protocol_version"], 1);
    assert_eq!(envelope["type"], "device.command");
    assert_eq!(
        envelope["message_id"],
        "10000000-0000-4000-8000-000000000010"
    );
    assert_eq!(envelope["sent_at"], "2026-09-11T12:00:00Z");
    assert_eq!(
        envelope["payload"]["command_id"],
        "70000000-0000-4000-8000-000000000001"
    );
    assert_eq!(
        envelope["payload"]["target"]["device_id"],
        "40000000-0000-4000-8000-000000000001"
    );
    assert_eq!(envelope["payload"]["body"]["name"], "station.play_station");
    assert_eq!(
        envelope["payload"]["body"]["station_id"],
        "station.rock_classic"
    );
}

#[test]
fn catalog_load_refreshes_expired_session_token_exactly_once() {
    use device_control::catalog::should_retry_catalog_with_fresh_token;
    // A 401 from an expired access token triggers exactly one refresh+retry.
    assert!(should_retry_catalog_with_fresh_token(401, false));
    assert!(!should_retry_catalog_with_fresh_token(401, true));
    // Every other status is terminal: success, forbidden identity,
    // server errors, transport-level failures reported as status 0.
    for status in [200u16, 403, 404, 429, 500, 502, 0] {
        assert!(
            !should_retry_catalog_with_fresh_token(status, false),
            "status {status}"
        );
    }
}

#[test]
fn station_play_command_result_resolution_variants() {
    let received =
        device_control::parse_frame(&fixture("station-command-received-server.json")).unwrap();
    let accepted =
        device_control::parse_frame(&fixture("station-command-accepted-rockcast.json")).unwrap();
    let succeeded =
        device_control::parse_frame(&fixture("station-command-succeeded-rockcast.json")).unwrap();
    let failed =
        device_control::parse_frame(&fixture("station-command-failed-rockcast.json")).unwrap();

    // Intermediate acknowledgements must not resolve a pending play request.
    assert_eq!(received.kind, "command.received");
    assert_eq!(accepted.kind, "command.accepted");
    assert!(device_control::command_result_outcome(&received).is_none());
    assert!(device_control::command_result_outcome(&accepted).is_none());

    // A successful result resolves its command_id as success.
    let (id, ok) = device_control::command_result_outcome(&succeeded).unwrap();
    assert_eq!(id, "60000000-0000-4000-8000-000000000002");
    assert!(ok);

    // A failed result (e.g. station unavailable) resolves as failure,
    // carrying the same command_id the device compares against its pending one.
    let (id, ok) = device_control::command_result_outcome(&failed).unwrap();
    assert_eq!(id, "60000000-0000-4000-8000-000000000003");
    assert!(!ok);

    // A duplicate/late result for an already resolved command parses the same
    // way; the caller ignores it because the pending slot was already cleared.
    let duplicate =
        device_control::parse_frame(&fixture("duplicate-command-result-server.json")).unwrap();
    assert_eq!(
        device_control::command_result_outcome(&duplicate),
        Some(("60000000-0000-4000-8000-000000000002", true))
    );
}

#[test]
fn catalog_browse_and_search_pages_cover_load_variants() {
    // Canonical RockServer catalog response parses with its pagination cursor.
    let canonical =
        device_control::parse_catalog_page(&fixture("device-catalog-response.json")).unwrap();
    assert_eq!(canonical.stations.len(), 3);
    assert_eq!(canonical.stations[0].id, "station-rock-001");
    assert_eq!(canonical.stations[0].codec.as_deref(), Some("AAC"));
    assert_eq!(canonical.next_cursor.as_deref(), Some("station-news-001"));

    // Last browse page: no next_cursor at all.
    let last_page = json!({
        "request_id": "req-last",
        "stations": [{"id": "station.last", "name": "Last Station", "health": "healthy"}]
    });
    let page =
        device_control::parse_catalog_page(&serde_json::to_vec(&last_page).unwrap()).unwrap();
    assert_eq!(page.next_cursor, None);

    // Empty search result parses to zero stations (GUI shows "Ничего не найдено").
    let empty = json!({"request_id": "req-empty", "stations": []});
    let search = device_control::parse_search_page(&serde_json::to_vec(&empty).unwrap()).unwrap();
    assert!(search.stations.is_empty());

    // Search page with unknown extra server fields is tolerated.
    let extra = json!({
        "request_id": "req-extra",
        "extra_field": true,
        "stations": [{"id": "station.hit", "name": "Hits", "health": "healthy", "rank": 7}]
    });
    let search = device_control::parse_search_page(&serde_json::to_vec(&extra).unwrap()).unwrap();
    assert_eq!(search.stations[0].id, "station.hit");
}

#[test]
fn catalog_limits_and_utf8_query_are_enforced() {
    use device_control::catalog::*;
    let station = json!({"id":"x", "name":"Радио", "health":"healthy"});
    let page = |station: serde_json::Value| json!({"request_id":"r", "stations":[station]});
    let parses =
        |value: &serde_json::Value| parse_catalog_page(&serde_json::to_vec(value).unwrap()).is_ok();
    assert!(parses(&page(station.clone())));
    for (field, good, bad) in [
        ("id", json!("x".repeat(128)), json!("x".repeat(129))),
        ("name", json!("x".repeat(128)), json!("x".repeat(129))),
        (
            "homepage_url",
            json!("x".repeat(512)),
            json!("x".repeat(513)),
        ),
        ("codec", json!("x".repeat(32)), json!("x".repeat(33))),
        ("health", json!("unknown"), json!("bad")),
        ("bitrate_kbps", json!(1), json!(0)),
    ] {
        let mut valid = station.clone();
        valid[field] = good;
        assert!(parses(&page(valid)), "valid {field}");
        let mut invalid = station.clone();
        invalid[field] = bad;
        assert!(!parses(&page(invalid)), "invalid {field}");
    }
    // Over-tag tolerance (2026-10-13): the browser-side catalog has no tag
    // cap, so extra tags are truncated and over-long tags dropped instead of
    // failing the page.
    {
        let mut tolerant = station.clone();
        let mut many_tags = vec![json!("x".repeat(200))];
        many_tags.extend(vec![json!("t"); 25]);
        tolerant["tags"] = json!(many_tags);
        let parsed = parse_catalog_page(&serde_json::to_vec(&page(tolerant)).unwrap()).unwrap();
        assert_eq!(parsed.stations[0].tags.len(), 9);
        assert_eq!(parsed.stations[0].tags[0], "t");
    }
    for field in ["id", "name", "health"] {
        let mut invalid = station.clone();
        invalid[field] = json!("a\u{0}b");
        assert!(!parses(&page(invalid)));
    }
    let mut valid = json!({"request_id":"x".repeat(64), "stations":vec![station.clone();20], "next_cursor":"x".repeat(512)});
    assert!(parses(&valid));
    valid["next_cursor"] = json!("x".repeat(513));
    assert!(!parses(&valid));
    valid["next_cursor"] = json!(null);
    valid["request_id"] = json!("x".repeat(65));
    assert!(!parses(&valid));
    assert_eq!(
        parse_search_page(&vec![b' '; MAX_CATALOG_BYTES + 1]),
        Err(CatalogError::Oversized)
    );
    assert_eq!(
        parse_catalog_page(&vec![b' '; MAX_CATALOG_BYTES + 1]),
        Err(CatalogError::Oversized)
    );
    assert!(
        parse_search_page(
            &serde_json::to_vec(&json!({"request_id":"r", "stations":vec![station;21]})).unwrap()
        )
        .is_err()
    );
    assert!(parse_catalog_page(b"{").is_err());
    assert!(catalog_path(None, None).unwrap().ends_with("limit=20"));
    assert!(
        catalog_path(Some(" рок & jazz? "), None)
            .unwrap()
            .ends_with("q=%D1%80%D0%BE%D0%BA%20%26%20jazz%3F")
    );
    assert!(catalog_path(Some(&"я".repeat(128)), None).is_ok());
    assert!(catalog_path(Some(&"я".repeat(129)), None).is_err());
    assert!(catalog_path(Some(" \t"), None).is_err());
    assert!(catalog_path(Some("a\nb"), None).is_err());
    // Cursor pagination (UC-1): browse-only, opaque, percent-encoded.
    assert_eq!(
        catalog_path(None, Some("station-news-001")).unwrap(),
        "/api/v1/device-control/catalog/stations?limit=20&cursor=station-news-001"
    );
    assert_eq!(
        catalog_path(None, Some("курсор/1")).unwrap(),
        "/api/v1/device-control/catalog/stations?limit=20&cursor=%D0%BA%D1%83%D1%80%D1%81%D0%BE%D1%80%2F1"
    );
    assert_eq!(
        catalog_path(None, Some("")).unwrap(),
        catalog_path(None, None).unwrap()
    );
    assert!(!catalog_path(None, None).unwrap().contains("cursor="));
    assert!(catalog_path(None, Some(&"x".repeat(512))).is_ok());
    assert!(catalog_path(None, Some(&"x".repeat(513))).is_err());
    assert!(catalog_path(None, Some("a\nb")).is_err());
    assert_eq!(
        catalog_path(Some("рок"), Some("x")),
        Err(CatalogError::Malformed)
    );
    assert_eq!(
        station_stream_path("джаз/24").unwrap(),
        "/api/v1/stations/%D0%B4%D0%B6%D0%B0%D0%B7%2F24/stream"
    );
    assert!(station_stream_path("").is_err());
    assert!(station_stream_path("a\nb").is_err());
    assert!(station_stream_path("..").is_err());
}
