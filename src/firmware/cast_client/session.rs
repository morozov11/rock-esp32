//! Cast client transport/session helpers: framed reads, device-auth
//! challenge, DMR status probe and LAUNCH wait.

use super::super::platform::{self, CastTlsStream};
use super::CastClient;
use crate::device_control::cast::*;
use crate::device_control::cast_proto::{CastMessage, Payload};
use serde_json::Value;

impl CastClient {
    /// Receiver keepalive PING detection (phase-4 dedup of five hand-rolled
    /// blocks).
    pub(super) fn is_ping(msg: &CastMessage) -> bool {
        msg.namespace == NS_HEARTBEAT
            && matches!(&msg.payload, Payload::String(s) if s.contains("PING"))
    }

    /// PONG back to the ping's source. Best-effort by design (phase 5
    /// swallowed-error policy): a lost PONG surfaces later as a pump error,
    /// which the session handles through the reconnect path.
    pub(super) fn send_pong(stream: &mut CastTlsStream, msg: &CastMessage) {
        let _ = Self::send_msg(stream, &msg_pong_to(&msg.source_id));
    }

    /// Probe whether a DMR application is already running on the receiver.
    /// Returns Some(AppSession) if found, or None if status was received without DMR.
    pub(super) fn query_dmr(
        stream: &mut CastTlsStream,
        inbox: &mut Vec<u8>,
        status_req: u32,
        budget_ms: u64,
    ) -> Result<Option<AppSession>, ()> {
        let start_wait = platform::uptime_ms();
        while platform::uptime_ms().saturating_sub(start_wait) < budget_ms {
            if let Some(msg) = Self::read_msg(stream, inbox, 1000)? {
                if Self::is_ping(&msg) {
                    Self::send_pong(stream, &msg);
                    continue;
                }
                if msg.namespace == NS_RECEIVER {
                    if let Payload::String(ref s) = msg.payload {
                        if let Ok(v) = serde_json::from_str::<Value>(s) {
                            if let Some(app) = parse_dmr(&v) {
                                platform::cast_log("Cast DMR already active; reusing session");
                                return Ok(Some(app));
                            }
                            if v.get("type").and_then(Value::as_str) == Some("RECEIVER_STATUS") {
                                let rid =
                                    v.get("requestId").and_then(Value::as_u64).unwrap_or(0) as u32;
                                if rid == status_req {
                                    platform::cast_log("Cast DMR not active on receiver");
                                    return Ok(None);
                                }
                            }
                        }
                    }
                }
            }
        }
        platform::cast_log("Cast query DMR status timed out; proceeding to launch");
        Ok(None)
    }

    /// Wait for a receiver-status message carrying a newly launched DMR session.
    pub(super) fn wait_launch_dmr(
        stream: &mut CastTlsStream,
        inbox: &mut Vec<u8>,
        launch_req: u32,
        budget_ms: u64,
    ) -> Result<Option<AppSession>, ()> {
        let start_wait = platform::uptime_ms();
        while platform::uptime_ms().saturating_sub(start_wait) < budget_ms {
            if let Some(msg) = Self::read_msg(stream, inbox, 1000)? {
                if Self::is_ping(&msg) {
                    Self::send_pong(stream, &msg);
                    continue;
                }
                if msg.namespace == NS_RECEIVER {
                    if let Payload::String(ref s) = msg.payload {
                        if let Ok(v) = serde_json::from_str::<Value>(s) {
                            if let Some(app) = parse_dmr(&v) {
                                platform::cast_log("Cast DMR launch session established");
                                return Ok(Some(app));
                            }
                            if v.get("type").and_then(Value::as_str) == Some("LAUNCH_ERROR") {
                                let rid =
                                    v.get("requestId").and_then(Value::as_u64).unwrap_or(0) as u32;
                                if rid == launch_req {
                                    let reason = v
                                        .get("reason")
                                        .and_then(Value::as_str)
                                        .unwrap_or("unknown");
                                    platform::cast_log(&format!(
                                        "Cast launch rejected: {}",
                                        reason
                                    ));
                                    return Err(());
                                } else {
                                    let reason = v
                                        .get("reason")
                                        .and_then(Value::as_str)
                                        .unwrap_or("unknown");
                                    platform::cast_log(&format!(
                                        "Cast launch error ignored (rid={} != expected {}): {}",
                                        rid, launch_req, reason
                                    ));
                                }
                            }
                        }
                    }
                }
            }
        }
        platform::cast_log("Cast receiver session wait timed out");
        Ok(None)
    }

    /// Chromecast receivers may require this post-TLS challenge before CASTV2
    /// control messages. Authentication failures are best-effort, matching the
    /// desktop client: some receivers do not reply, but still accept CASTV2.
    pub(super) fn authenticate(stream: &mut CastTlsStream, inbox: &mut Vec<u8>) {
        let challenge = CastMessage::binary(
            SENDER_ID,
            RECEIVER_ID,
            NS_DEVICEAUTH,
            crate::device_control::cast_proto::encode_auth_challenge(),
        );
        if Self::send_msg(stream, &challenge).is_err() {
            platform::cast_log("Cast device-auth challenge could not be sent; continuing");
            return;
        }

        let deadline = platform::uptime_ms() + CAST_GET_STATUS_TIMEOUT_MS as u64;
        while platform::uptime_ms() < deadline {
            match Self::read_msg(stream, inbox, 1_000) {
                Ok(Some(msg)) if msg.namespace == NS_DEVICEAUTH => {
                    platform::cast_log("Cast device-auth reply received");
                    return;
                }
                Ok(Some(msg)) if Self::is_ping(&msg) => {
                    Self::send_pong(stream, &msg);
                }
                Ok(Some(msg)) if msg.namespace != NS_HEARTBEAT => {
                    platform::cast_log(&format!(
                        "Cast rx namespace='{}' before session",
                        msg.namespace
                    ));
                }
                Ok(Some(_)) => {} // non-PING heartbeat: consumed silently
                Ok(None) => {}
                Err(()) => {
                    platform::cast_log("Cast device-auth read failed; continuing");
                    return;
                }
            }
        }
        platform::cast_log("Cast device-auth reply timed out; continuing");
    }

    pub(super) fn read_msg(
        stream: &mut CastTlsStream,
        inbox: &mut Vec<u8>,
        timeout_ms: u32,
    ) -> Result<Option<CastMessage>, ()> {
        let start = platform::uptime_ms();
        let mut chunk = [0u8; 1024];

        loop {
            // Check if full frame is already in inbox
            if inbox.len() >= 4 {
                let len = u32::from_be_bytes([inbox[0], inbox[1], inbox[2], inbox[3]]) as usize;
                if len > 64 * 1024 {
                    // Frame oversized: reset inbox and error out
                    inbox.clear();
                    return Err(());
                }
                if inbox.len() >= 4 + len {
                    let body = inbox[4..4 + len].to_vec();
                    inbox.drain(0..4 + len);
                    let msg = CastMessage::decode(&body).map_err(|_| ())?;
                    return Ok(Some(msg));
                }
            }

            let elapsed = (platform::uptime_ms() - start) as u32;
            if elapsed >= timeout_ms {
                return Ok(None);
            }
            let remaining = timeout_ms - elapsed;

            let n = stream.recv(&mut chunk, remaining.min(500))?;
            if n == 0 {
                // Timeout on this socket read
                let now_elapsed = (platform::uptime_ms() - start) as u32;
                if now_elapsed >= timeout_ms {
                    return Ok(None);
                }
            } else {
                inbox.extend_from_slice(&chunk[..n]);
            }
        }
    }
}
