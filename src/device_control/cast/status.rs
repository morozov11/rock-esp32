//! Cast receiver/media response parsing and LOAD status classification.

use super::state::*;
use serde_json::Value;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct AppSession {
    pub transport_id: String,
    pub session_id: String,
}

pub fn parse_dmr(v: &Value) -> Option<AppSession> {
    let apps = v.pointer("/status/applications")?.as_array()?;
    for app in apps {
        let app_id = app.get("appId")?.as_str()?;
        if app_id == DEFAULT_MEDIA_RECEIVER {
            return Some(AppSession {
                transport_id: app.get("transportId")?.as_str()?.to_string(),
                session_id: app.get("sessionId")?.as_str()?.to_string(),
            });
        }
    }
    for app in apps {
        let namespaces = app
            .get("namespaces")
            .and_then(|n| n.as_array())
            .cloned()
            .unwrap_or_default();
        let has_media = namespaces.iter().any(|n| {
            n.get("name")
                .and_then(|x| x.as_str())
                .is_some_and(|s| s == NS_MEDIA)
                || n.as_str() == Some(NS_MEDIA)
        });
        if has_media {
            return Some(AppSession {
                transport_id: app.get("transportId")?.as_str()?.to_string(),
                session_id: app.get("sessionId")?.as_str()?.to_string(),
            });
        }
    }
    None
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum MediaLoadStatus {
    Pending,
    Ready(Option<i64>),
    Nudge(i64),
    Error(String),
}

pub fn load_frame_is_reject_for(typ: &str, rid: u64, load_req: u32) -> bool {
    rid == load_req as u64
        && matches!(
            typ,
            "LOAD_FAILED" | "LOAD_CANCELLED" | "INVALID_REQUEST" | "ERROR"
        )
}

pub fn classify_media_status(v: &Value, expected_req: u32, stream_url: &str) -> MediaLoadStatus {
    let rid = v.get("requestId").and_then(Value::as_u64).unwrap_or(0) as u32;
    let status = v
        .get("status")
        .and_then(Value::as_array)
        .and_then(|a| a.first());

    let Some(st) = status else {
        return if rid == expected_req {
            MediaLoadStatus::Ready(None)
        } else {
            MediaLoadStatus::Pending
        };
    };

    // If media.contentId is present, ensure it matches our stream_url
    if let Some(content_id) = st.pointer("/media/contentId").and_then(Value::as_str) {
        if content_id != stream_url {
            return MediaLoadStatus::Pending;
        }
    }

    let state = st.get("playerState").and_then(Value::as_str).unwrap_or("");
    let idle_reason = st.get("idleReason").and_then(Value::as_str).unwrap_or("");
    let mid = st.get("mediaSessionId").and_then(Value::as_i64);
    let content_id = st.pointer("/media/contentId").and_then(Value::as_str);

    // Unconfirmed broadcast updates (rid == 0) must explicitly match contentId
    // to avoid false "ready" with stale mediaSessionId from previous streams.
    let confirmed_req = rid == expected_req;
    let confirmed_broadcast = rid == 0 && content_id == Some(stream_url);

    match state {
        "BUFFERING" | "PLAYING" | "PAUSED" if confirmed_req || confirmed_broadcast => {
            MediaLoadStatus::Ready(mid)
        }
        // Receiver answered LOAD in IDLE without error. Do NOT treat as Ready immediately:
        // send a PLAY nudge first. Some receivers (RE-17) keep playing while staying in IDLE,
        // which the caller handles via a post-nudge grace period.
        "IDLE"
            if confirmed_req
                && idle_reason.is_empty()
                && mid.is_some()
                && content_id == Some(stream_url) =>
        {
            MediaLoadStatus::Nudge(mid.unwrap())
        }
        "IDLE" if confirmed_req && matches!(idle_reason, "ERROR" | "CANCELLED" | "INTERRUPTED") => {
            MediaLoadStatus::Error(format!("Cast LOAD failed with idle reason: {idle_reason}"))
        }
        _ => MediaLoadStatus::Pending,
    }
}
