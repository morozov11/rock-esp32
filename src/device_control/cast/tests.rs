use super::*;
use serde_json::json;

#[test]
fn cache_limits_and_sorting() {
    let mut cache = ReceiverCache::new();
    let devices = vec![
        DiscoveredReceiver {
            key: "k2".into(),
            name: "Living Room".into(),
            model: "Audio".into(),
            host: "192.168.1.102".into(),
            port: 8009,
        },
        DiscoveredReceiver {
            key: "k1".into(),
            name: "Bedroom".into(),
            model: "Speaker".into(),
            host: "192.168.1.101".into(),
            port: 8009,
        },
    ];
    let active = cache.replace(devices, 1000);
    assert_eq!(active.len(), 2);
    assert_eq!(active[0].display_name, "Bedroom");
    assert_eq!(active[1].display_name, "Living Room");

    // Fresh lookup
    let d = cache.get_fresh(&active[0].receiver_id, 1010).unwrap();
    assert_eq!(d.host, "192.168.1.101");

    // Expired lookup
    assert!(
        cache
            .get_fresh(&active[0].receiver_id, 1000 + DISCOVERY_TTL_SECONDS + 1)
            .is_none()
    );
}

#[test]
fn parse_dmr_extracts_transport_id() {
    let val = json!({
        "status": {
            "applications": [{
                "appId": "CC1AD845",
                "displayName": "Default Media Receiver",
                "sessionId": "sess-123",
                "transportId": "transport-456"
            }]
        }
    });
    let app = parse_dmr(&val).unwrap();
    assert_eq!(app.transport_id, "transport-456");
    assert_eq!(app.session_id, "sess-123");
}

#[test]
fn classify_media_status_tracks_playback() {
    let val = json!({
        "requestId": 42,
        "status": [{
            "mediaSessionId": 999,
            "playerState": "PLAYING",
            "media": { "contentId": "http://stream.url/audio.mp3" }
        }]
    });
    assert_eq!(
        classify_media_status(&val, 42, "http://stream.url/audio.mp3"),
        MediaLoadStatus::Ready(Some(999))
    );

    // Unconfirmed broadcast (requestId 0) without media object must NOT give Ready
    let val_delta = json!({
        "requestId": 0,
        "status": [{
            "mediaSessionId": 999,
            "playerState": "BUFFERING"
        }]
    });
    assert_eq!(
        classify_media_status(&val_delta, 42, "http://stream.url/audio.mp3"),
        MediaLoadStatus::Pending
    );

    // Broadcast with matching contentId is confirmed
    let val_broadcast_matched = json!({
        "requestId": 0,
        "status": [{
            "mediaSessionId": 999,
            "playerState": "BUFFERING",
            "media": { "contentId": "http://stream.url/audio.mp3" }
        }]
    });
    assert_eq!(
        classify_media_status(&val_broadcast_matched, 42, "http://stream.url/audio.mp3"),
        MediaLoadStatus::Ready(Some(999))
    );

    // Mismatched contentId
    let val_mismatch = json!({
        "requestId": 0,
        "status": [{
            "mediaSessionId": 999,
            "playerState": "BUFFERING",
            "media": { "contentId": "http://other.url/stream" }
        }]
    });
    assert_eq!(
        classify_media_status(&val_mismatch, 42, "http://stream.url/audio.mp3"),
        MediaLoadStatus::Pending
    );

    // Transitional IDLE without media
    let val_idle = json!({
        "requestId": 42,
        "status": [{
            "mediaSessionId": 999,
            "playerState": "IDLE"
        }]
    });
    assert_eq!(
        classify_media_status(&val_idle, 42, "http://stream.url/audio.mp3"),
        MediaLoadStatus::Pending
    );

    // IDLE without reason with matching contentId and reqId -> Nudge path (not immediate Ready)
    let val_idle_fetching = json!({
        "requestId": 42,
        "status": [{
            "mediaSessionId": 999,
            "playerState": "IDLE",
            "media": { "contentId": "http://stream.url/audio.mp3" }
        }]
    });
    assert_eq!(
        classify_media_status(&val_idle_fetching, 42, "http://stream.url/audio.mp3"),
        MediaLoadStatus::Nudge(999)
    );

    // IDLE with ERROR idleReason -> Error
    let val_idle_err = json!({
        "requestId": 42,
        "status": [{
            "mediaSessionId": 999,
            "playerState": "IDLE",
            "idleReason": "ERROR",
            "media": { "contentId": "http://stream.url/audio.mp3" }
        }]
    });
    assert_eq!(
        classify_media_status(&val_idle_err, 42, "http://stream.url/audio.mp3"),
        MediaLoadStatus::Error("Cast LOAD failed with idle reason: ERROR".into())
    );
}

#[test]
fn stale_interrupted_broadcast_does_not_reject_load() {
    let val = json!({
        "requestId": 0,
        "status": [{
            "mediaSessionId": 10,
            "playerState": "IDLE",
            "idleReason": "INTERRUPTED"
        }]
    });
    assert_eq!(
        classify_media_status(&val, 50, "http://stream.url/audio.mp3"),
        MediaLoadStatus::Pending
    );
}

#[test]
fn direct_interrupted_reply_rejects_load() {
    let val = json!({
        "requestId": 50,
        "status": [{
            "mediaSessionId": 10,
            "playerState": "IDLE",
            "idleReason": "INTERRUPTED"
        }]
    });
    assert_eq!(
        classify_media_status(&val, 50, "http://stream.url/audio.mp3"),
        MediaLoadStatus::Error("Cast LOAD failed with idle reason: INTERRUPTED".into())
    );
}

#[test]
fn load_reject_frame_must_match_attempt_request() {
    assert!(load_frame_is_reject_for("LOAD_CANCELLED", 50, 50));
    assert!(!load_frame_is_reject_for("LOAD_CANCELLED", 50, 52));
    assert!(!load_frame_is_reject_for("LOAD_CANCELLED", 0, 52));
    assert!(load_frame_is_reject_for("LOAD_FAILED", 52, 52));
}
