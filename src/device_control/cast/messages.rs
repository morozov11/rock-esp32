//! Cast protocol message constructors (CONNECT/LAUNCH/LOAD/PLAY/PING/PONG).

use super::state::*;
use crate::device_control::cast_proto::CastMessage;
use serde_json::json;

pub fn msg_connect(destination_id: &str) -> CastMessage {
    CastMessage::string(
        SENDER_ID,
        destination_id,
        NS_CONNECTION,
        r#"{"type":"CONNECT","userAgent":"RockCast-ESP32/0.1"}"#,
    )
}

pub fn msg_launch_dmr(request_id: u32) -> CastMessage {
    let payload = json!({
        "type": "LAUNCH",
        "requestId": request_id,
        "appId": DEFAULT_MEDIA_RECEIVER,
    });
    CastMessage::string(SENDER_ID, RECEIVER_ID, NS_RECEIVER, payload.to_string())
}

pub fn msg_get_receiver_status(request_id: u32) -> CastMessage {
    let payload = json!({
        "type": "GET_STATUS",
        "requestId": request_id,
    });
    CastMessage::string(SENDER_ID, RECEIVER_ID, NS_RECEIVER, payload.to_string())
}

pub fn msg_load_stream(
    request_id: u32,
    transport_id: &str,
    session_id: &str,
    stream_url: &str,
    title: &str,
    content_type: &str,
) -> CastMessage {
    let payload = json!({
        "type": "LOAD",
        "requestId": request_id,
        "sessionId": session_id,
        "media": {
            "contentId": stream_url,
            "contentType": content_type,
            "streamType": "LIVE",
            "metadata": {
                "metadataType": 0,
                "title": title
            }
        },
        "autoplay": true,
        "currentTime": 0,
        "customData": {}
    });
    CastMessage::string(SENDER_ID, transport_id, NS_MEDIA, payload.to_string())
}

pub fn msg_stop_media(request_id: u32, transport_id: &str, media_session_id: i64) -> CastMessage {
    let payload = json!({
        "type": "STOP",
        "requestId": request_id,
        "mediaSessionId": media_session_id
    });
    CastMessage::string(SENDER_ID, transport_id, NS_MEDIA, payload.to_string())
}

/// Best-effort PLAY nudge (rockcast parity): some receiver firmware keeps a
/// freshly loaded live stream in a silent pending state until an explicit
/// media command.
pub fn msg_play(request_id: u32, transport_id: &str, media_session_id: i64) -> CastMessage {
    let payload = json!({
        "type": "PLAY",
        "requestId": request_id,
        "mediaSessionId": media_session_id
    });
    CastMessage::string(SENDER_ID, transport_id, NS_MEDIA, payload.to_string())
}

pub fn msg_stop_receiver(request_id: u32, session_id: &str) -> CastMessage {
    let payload = json!({
        "type": "STOP",
        "requestId": request_id,
        "sessionId": session_id
    });
    CastMessage::string(SENDER_ID, RECEIVER_ID, NS_RECEIVER, payload.to_string())
}

pub fn msg_close_connection(destination_id: &str) -> CastMessage {
    CastMessage::string(
        SENDER_ID,
        destination_id,
        NS_CONNECTION,
        r#"{"type":"CLOSE"}"#,
    )
}

pub fn msg_set_volume(request_id: u32, level_0_to_1: f32) -> CastMessage {
    let clamped = level_0_to_1.clamp(0.0, 1.0);
    let payload = json!({
        "type": "SET_VOLUME",
        "requestId": request_id,
        "volume": { "level": clamped }
    });
    CastMessage::string(SENDER_ID, RECEIVER_ID, NS_RECEIVER, payload.to_string())
}

pub fn msg_ping() -> CastMessage {
    msg_ping_to(RECEIVER_ID)
}

pub fn msg_ping_to(destination_id: &str) -> CastMessage {
    CastMessage::string(
        SENDER_ID,
        destination_id,
        NS_HEARTBEAT,
        r#"{"type":"PING"}"#,
    )
}

pub fn msg_pong() -> CastMessage {
    msg_pong_to(RECEIVER_ID)
}

pub fn msg_pong_to(destination_id: &str) -> CastMessage {
    CastMessage::string(
        SENDER_ID,
        destination_id,
        NS_HEARTBEAT,
        r#"{"type":"PONG"}"#,
    )
}
