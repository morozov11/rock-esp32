//! Device-control protocol helpers for dashboard subscription and update parsing.
//!
//! The device subscribes once per authenticated control connection and lets RockServer push
//! changed snapshots or unchanged acknowledgements (including the server's periodic resync).
//! No direct provider endpoint is referenced anywhere in this module.

use serde_json::{Value, json};

use crate::dashboard::model::DeviceDashboardSnapshot;
use crate::dashboard::parse::{
    DashboardError, MAX_DASHBOARD_SNAPSHOT_BYTES, parse_device_snapshot_value,
    parse_unchanged_value,
};
use crate::device_control::{self, Envelope, PROTOCOL_VERSION};

/// Hard upper bound of one dashboard WebSocket frame (snapshot <= 16 KiB plus envelope headroom).
pub const MAX_DASHBOARD_FRAME_BYTES: usize = 20_480;
/// Server capability advertised in `protocol.welcome` when `dashboard.subscribe` is supported.
pub const SERVER_CAPABILITY_DASHBOARD: &str = "dashboard";

/// Returns true when a RockServer `protocol.welcome` payload advertises dashboard delivery.
///
/// Legacy servers omit `capabilities`; they reject `dashboard.subscribe` with
/// `invalid_message` and close the control socket, so the device must not subscribe to them.
pub fn server_supports_dashboard(welcome_payload: &Value) -> bool {
    welcome_payload
        .get("capabilities")
        .and_then(Value::as_array)
        .is_some_and(|capabilities| {
            capabilities
                .iter()
                .any(|capability| capability.as_str() == Some(SERVER_CAPABILITY_DASHBOARD))
        })
}

/// Parsed dashboard update delivered by the authenticated device-control socket.
#[derive(Clone, Debug, PartialEq)]
pub enum DashboardMessage {
    /// Full revisioned snapshot whose content changed relative to the device ETag.
    Snapshot(DeviceDashboardSnapshot),
    /// Server was already in sync with the device ETag; no snapshot body was sent.
    Unchanged {
        /// Current owner-scoped content revision.
        revision: u64,
        /// Strong content ETag matching the device's cached snapshot.
        etag: String,
    },
}

/// Builds a bounded `dashboard.subscribe` envelope with an optional cached ETag validator.
pub fn subscribe_message(message_id: &str, sent_at: &str, if_none_match: Option<&str>) -> Value {
    let payload = match if_none_match {
        Some(etag) if !etag.is_empty() && etag.len() <= 128 => json!({"if_none_match": etag}),
        _ => json!({}),
    };
    json!({
        "protocol_version": PROTOCOL_VERSION,
        "message_id": message_id,
        "type": "dashboard.subscribe",
        "sent_at": sent_at,
        "payload": payload
    })
}

/// Parses one already-decoded envelope whose kind is a dashboard update.
///
/// `frame_len` is the original frame length; frames above [`MAX_DASHBOARD_FRAME_BYTES`] are
/// rejected deterministically before any payload clone or allocation.
pub fn parse_dashboard_message(
    envelope: &Envelope,
    frame_len: usize,
) -> Result<DashboardMessage, DashboardError> {
    if frame_len > MAX_DASHBOARD_FRAME_BYTES {
        return Err(DashboardError::Oversized);
    }
    match envelope.kind.as_str() {
        "dashboard.snapshot" => {
            let snapshot_value = envelope
                .payload
                .get("snapshot")
                .ok_or(DashboardError::Malformed("device_snapshot"))?;
            let snapshot_bytes = serde_json::to_vec(snapshot_value)
                .map_err(|_| DashboardError::Malformed("snapshot"))?;
            if snapshot_bytes.len() > MAX_DASHBOARD_SNAPSHOT_BYTES {
                return Err(DashboardError::Oversized);
            }
            parse_device_snapshot_value(&envelope.payload).map(DashboardMessage::Snapshot)
        }
        "dashboard.unchanged" => {
            let (revision, etag) = parse_unchanged_value(&envelope.payload)?;
            Ok(DashboardMessage::Unchanged { revision, etag })
        }
        _ => Err(DashboardError::Malformed("message_type")),
    }
}

/// Parses a complete dashboard WebSocket frame from raw JSON bytes.
pub fn parse_dashboard_frame(bytes: &[u8]) -> Result<DashboardMessage, DashboardError> {
    if bytes.len() > MAX_DASHBOARD_FRAME_BYTES {
        return Err(DashboardError::Oversized);
    }
    let envelope =
        device_control::parse_frame(bytes).map_err(|_| DashboardError::Malformed("frame"))?;
    parse_dashboard_message(&envelope, bytes.len())
}
