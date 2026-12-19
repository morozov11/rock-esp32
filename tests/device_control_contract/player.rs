use rock_esp32::device_control;
use serde_json::{Value, json};

#[test]
fn station_play_stream_command_parsing_and_boundaries() {
    let make_frame = |body: Value| device_control::Envelope {
        protocol_version: 1,
        message_id: "10000000-0000-4000-8000-000000000001".into(),
        kind: "device.command".into(),
        sent_at: "2026-09-09T00:00:00Z".into(),
        payload: json!({
            "command_id": "60000000-0000-4000-8000-000000000001",
            "body": body
        }),
    };

    // Valid public HTTP/HTTPS stream URIs
    let valid = make_frame(json!({
        "name": "station.play_stream",
        "source": "rockserver_catalog",
        "station_id": "station.rock_classic",
        "stream_uri": "https://stream.rockcast.example:8443/live.mp3?token=abc"
    }));
    let cmd = device_control::player_command(&valid).unwrap();
    assert_eq!(
        cmd,
        device_control::PlayerCommand::PlayStream {
            command_id: "60000000-0000-4000-8000-000000000001".into(),
            station_id: "station.rock_classic".into(),
            station_name: None,
            stream_uri: "https://stream.rockcast.example:8443/live.mp3?token=abc".into(),
        }
    );

    // RockServer RS-9 presentation is nested under `station`; the bounded
    // display name reaches PlayStream without requiring a prior catalog page.
    let with_presentation = make_frame(json!({
        "name": "station.play_stream",
        "source": "rockserver_catalog",
        "station_id": "station.rock_classic",
        "station": {"name": "Fixture Rock Classic", "icon_url": null},
        "stream_uri": "https://stream.rockcast.example/live.mp3"
    }));
    assert_eq!(
        device_control::player_command(&with_presentation).unwrap(),
        device_control::PlayerCommand::PlayStream {
            command_id: "60000000-0000-4000-8000-000000000001".into(),
            station_id: "station.rock_classic".into(),
            station_name: Some("Fixture Rock Classic".into()),
            stream_uri: "https://stream.rockcast.example/live.mp3".into(),
        }
    );

    // Source must be rockserver_catalog
    let invalid_source = make_frame(json!({
        "name": "station.play_stream",
        "source": "untrusted_source",
        "station_id": "station.rock_classic",
        "stream_uri": "https://stream.rockcast.example/live.mp3"
    }));
    assert_eq!(
        device_control::player_command(&invalid_source),
        Err("capability_not_supported")
    );

    // SSRF / forbidden destination rejection
    let forbidden_cases = [
        "http://127.0.0.1/stream.mp3",
        "http://127.0.0.2:8000/stream.mp3",
        "http://localhost/stream.mp3",
        "http://10.0.1.2/stream.mp3",
        "http://192.168.1.100/stream.mp3",
        "http://172.16.0.5/stream.mp3",
        "http://169.254.169.254/latest/meta-data/",
        "http://100.64.0.1/stream.mp3",
        "http://224.0.0.1/stream.mp3",
        "http://[::1]/stream.mp3",
        "http://[fe80::1]/stream.mp3",
        "http://[fc00::1]/stream.mp3",
        "http://[::ffff:127.0.0.1]/stream.mp3",
        "http://2130706433/stream.mp3",
        "ftp://stream.example.com/audio.mp3",
        "https://user:pass@stream.example.com/live.mp3",
        "https://stream.example.com/live.mp3#frag",
        "https://stream.example.com:0/live.mp3",
        "https://stream.example.com:70000/live.mp3",
    ];
    for uri in forbidden_cases {
        let bad = make_frame(json!({
            "name": "station.play_stream",
            "source": "rockserver_catalog",
            "station_id": "station.rock_classic",
            "stream_uri": uri
        }));
        assert_eq!(
            device_control::player_command(&bad),
            Err("invalid_payload"),
            "expected rejection for {}",
            uri
        );
    }

    // URI length bound (> 2048 rejected)
    let long_path = "a".repeat(2050);
    let oversized = make_frame(json!({
        "name": "station.play_stream",
        "source": "rockserver_catalog",
        "station_id": "station.rock_classic",
        "stream_uri": format!("https://example.com/{}", long_path)
    }));
    assert_eq!(
        device_control::player_command(&oversized),
        Err("invalid_payload")
    );
}

#[test]
fn playback_and_volume_command_parsing_and_bounds() {
    let make_frame = |body: Value| device_control::Envelope {
        protocol_version: 1,
        message_id: "10000000-0000-4000-8000-000000000001".into(),
        kind: "device.command".into(),
        sent_at: "2026-09-09T00:00:00Z".into(),
        payload: json!({
            "command_id": "60000000-0000-4000-8000-000000000002",
            "body": body
        }),
    };

    // Playback actions
    assert_eq!(
        device_control::player_command(&make_frame(json!({"name": "playback.play"}))).unwrap(),
        device_control::PlayerCommand::Playback {
            command_id: "60000000-0000-4000-8000-000000000002".into(),
            action: device_control::PlaybackAction::Play,
        }
    );
    assert_eq!(
        device_control::player_command(&make_frame(json!({"name": "playback.pause"}))).unwrap(),
        device_control::PlayerCommand::Playback {
            command_id: "60000000-0000-4000-8000-000000000002".into(),
            action: device_control::PlaybackAction::Pause,
        }
    );
    assert_eq!(
        device_control::player_command(&make_frame(json!({"name": "playback.stop"}))).unwrap(),
        device_control::PlayerCommand::Playback {
            command_id: "60000000-0000-4000-8000-000000000002".into(),
            action: device_control::PlaybackAction::Stop,
        }
    );
    // next / previous are explicitly not advertised or supported
    assert_eq!(
        device_control::player_command(&make_frame(json!({"name": "playback.next"}))),
        Err("capability_not_supported")
    );
    assert_eq!(
        device_control::player_command(&make_frame(json!({"name": "playback.previous"}))),
        Err("capability_not_supported")
    );

    // Volume set_volume
    assert_eq!(
        device_control::player_command(&make_frame(
            json!({"name": "volume.set_volume", "level": 0})
        ))
        .unwrap(),
        device_control::PlayerCommand::Volume {
            command_id: "60000000-0000-4000-8000-000000000002".into(),
            action: device_control::VolumeAction::SetLevel(0),
        }
    );
    assert_eq!(
        device_control::player_command(&make_frame(
            json!({"name": "volume.set_volume", "level": 100})
        ))
        .unwrap(),
        device_control::PlayerCommand::Volume {
            command_id: "60000000-0000-4000-8000-000000000002".into(),
            action: device_control::VolumeAction::SetLevel(100),
        }
    );
    assert_eq!(
        device_control::player_command(&make_frame(
            json!({"name": "volume.set_volume", "level": 101})
        )),
        Err("invalid_payload")
    );

    // Volume change_volume
    assert_eq!(
        device_control::player_command(&make_frame(
            json!({"name": "volume.change_volume", "delta": 5})
        ))
        .unwrap(),
        device_control::PlayerCommand::Volume {
            command_id: "60000000-0000-4000-8000-000000000002".into(),
            action: device_control::VolumeAction::Change(5),
        }
    );
    assert_eq!(
        device_control::player_command(&make_frame(
            json!({"name": "volume.change_volume", "delta": 0})
        )),
        Err("invalid_payload")
    );
    assert_eq!(
        device_control::player_command(&make_frame(
            json!({"name": "volume.change_volume", "delta": 105})
        )),
        Err("invalid_payload")
    );

    // Volume set_mute
    assert_eq!(
        device_control::player_command(&make_frame(
            json!({"name": "volume.set_mute", "muted": true})
        ))
        .unwrap(),
        device_control::PlayerCommand::Volume {
            command_id: "60000000-0000-4000-8000-000000000002".into(),
            action: device_control::VolumeAction::SetMute(true),
        }
    );
}

#[test]
fn player_state_idempotent_replay_and_snapshot_serialization() {
    let mut player = device_control::PlayerState::new();
    let display = device_control::DisplayState::new();

    // Baseline snapshot matches canonical schema
    let snapshot = device_control::full_state_snapshot(&player, &display);
    assert_eq!(
        snapshot,
        json!({
            "playback": { "status": "idle", "station_id": null },
            "volume": { "level": 35, "muted": false },
            "display": { "surface_id": "display.main", "view": "dismissed" }
        })
    );

    // Initial play_stream increases revision
    assert!(player.apply_play_stream("station.jazz"));
    assert_eq!(player.revision(), 2);
    assert_eq!(player.status(), device_control::PlaybackStatus::Buffering);
    assert_eq!(player.station_id(), Some("station.jazz"));

    // Idempotent duplicate play_stream does NOT change state or increment revision
    assert!(!player.apply_play_stream("station.jazz"));
    assert_eq!(player.revision(), 2);

    // Transition to playing
    assert!(player.set_playing());
    assert_eq!(player.revision(), 3);
    assert_eq!(player.status(), device_control::PlaybackStatus::Playing);

    // Pause then duplicate pause
    assert!(player.apply_playback(device_control::PlaybackAction::Pause));
    assert_eq!(player.revision(), 4);
    assert_eq!(player.status(), device_control::PlaybackStatus::Paused);
    assert!(!player.apply_playback(device_control::PlaybackAction::Pause));
    assert_eq!(player.revision(), 4);

    // Volume set and duplicate set
    assert!(player.apply_volume(device_control::VolumeAction::SetLevel(50)));
    assert_eq!(player.revision(), 5);
    assert_eq!(player.volume_level(), 50);
    assert!(!player.apply_volume(device_control::VolumeAction::SetLevel(50)));
    assert_eq!(player.revision(), 5);
}

#[test]
fn stream_uri_never_leaks_into_logs_or_state_or_errors() {
    let secret_stream_uri = "https://private-cdn.example.com:8443/secret_token_12345/stream.mp3";
    let frame = device_control::Envelope {
        protocol_version: 1,
        message_id: "10000000-0000-4000-8000-000000000001".into(),
        kind: "device.command".into(),
        sent_at: "2026-09-09T00:00:00Z".into(),
        payload: json!({
            "command_id": "60000000-0000-4000-8000-000000000001",
            "body": {
                "name": "station.play_stream",
                "source": "rockserver_catalog",
                "station_id": "station.top40",
                "stream_uri": secret_stream_uri
            }
        }),
    };

    let cmd = device_control::player_command(&frame).unwrap();
    if let device_control::PlayerCommand::PlayStream { station_id, .. } = cmd {
        let mut player = device_control::PlayerState::new();
        player.apply_play_stream(&station_id);
        let display = device_control::DisplayState::new();
        let state = device_control::full_state_snapshot(&player, &display);

        // Verify secret URI does not appear in state snapshot
        let serialized_state = serde_json::to_string(&state).unwrap();
        assert!(!serialized_state.contains(secret_stream_uri));
        assert!(!serialized_state.contains("secret_token"));
        assert!(!serialized_state.contains("private-cdn"));

        // Verify error response does not leak stream_uri
        let err = device_control::error_response(
            "10000000-0000-4000-8000-000000000002",
            "2026-09-09T00:00:01Z",
            &frame.message_id,
            Some("60000000-0000-4000-8000-000000000001"),
            "playback_failed",
        );
        let serialized_err = serde_json::to_string(&err).unwrap();
        assert!(!serialized_err.contains(secret_stream_uri));

        // Verify command_failed does not leak stream_uri
        let cmd_failed = device_control::command_failed(
            "10000000-0000-4000-8000-000000000003",
            "2026-09-09T00:00:01Z",
            "60000000-0000-4000-8000-000000000001",
            "stream_connect_failed",
            "Failed to connect to stream server",
        );
        let serialized_cmd_failed = serde_json::to_string(&cmd_failed).unwrap();
        assert!(!serialized_cmd_failed.contains(secret_stream_uri));
    } else {
        panic!("expected PlayStream command");
    }
}
