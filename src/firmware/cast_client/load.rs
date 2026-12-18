//! Cast LOAD attempt wait loop: media status handling, silent-pending PLAY
//! nudge and RE-17 IDLE grace period.

use super::super::platform::{self, CastTlsStream};
use super::CastClient;
use crate::device_control::cast::*;
use crate::device_control::cast_proto::Payload;
use serde_json::Value;

struct LoadWaitState<'a> {
    stream_url: &'a str,
    transport_id: &'a str,
    load_req: u32,
    nudge_req: u32,
    timeout_ms: u32,
    start_wait: u64,
    allow_idle_grace: bool,
    load_ok: bool,
    loaded_mid: Option<i64>,
    pending_mid: Option<i64>,
    nudged: bool,
    nudge_at: Option<u64>,
}

impl<'a> LoadWaitState<'a> {
    /// Grace period for RE-17 receiver compatibility: some hardware (commit
    /// 1cf0f4b) starts live playback while remaining in IDLE without sending
    /// further status messages. Once nudged, if no error has occurred for
    /// CAST_NUDGE_GRACE_MS, consider playback ready.
    fn grace_period_ready(&mut self) -> bool {
        if self.load_ok || !self.nudged || !self.allow_idle_grace {
            return false;
        }
        let Some(sent_at) = self.nudge_at else {
            return false;
        };
        if platform::uptime_ms().saturating_sub(sent_at) >= CAST_NUDGE_GRACE_MS as u64 {
            platform::cast_log(&format!(
                "Cast load grace period elapsed after PLAY nudge (mid={:?}); assuming ready (RE-17)",
                self.pending_mid
            ));
            self.loaded_mid = self.pending_mid;
            self.load_ok = true;
            return true;
        }
        false
    }

    fn read_timeout(&self, now: u64) -> Option<u32> {
        let elapsed = now.saturating_sub(self.start_wait);
        let remaining_total = (self.timeout_ms as u64).saturating_sub(elapsed);
        if remaining_total == 0 {
            return None;
        }
        let mut read_timeout = (remaining_total as u32).min(1000);
        if self.nudged {
            if let Some(sent_at) = self.nudge_at {
                let elapsed_nudge = now.saturating_sub(sent_at);
                if elapsed_nudge < CAST_NUDGE_GRACE_MS as u64 {
                    let remaining_grace = (CAST_NUDGE_GRACE_MS as u64 - elapsed_nudge) as u32;
                    read_timeout = read_timeout.min(remaining_grace).max(50);
                }
            }
        }
        Some(read_timeout)
    }

    fn send_play_nudge(&mut self, stream: &mut CastTlsStream, mid: i64, reason: &str) {
        self.nudged = true;
        self.nudge_at = Some(platform::uptime_ms());
        platform::cast_log(&format!(
            "Cast {} after LOAD; sending PLAY nudge req={} mid={}",
            reason, self.nudge_req, mid
        ));
        let nudge = msg_play(self.nudge_req, self.transport_id, mid);
        let _ = CastClient::send_msg(stream, &nudge);
    }
}

enum MediaAction {
    Continue,
    SkipIteration,
    Done,
}

/// Process one MEDIA namespace JSON message during the LOAD wait.
fn handle_media_message(
    stream: &mut CastTlsStream,
    state: &mut LoadWaitState<'_>,
    v: &Value,
) -> Result<MediaAction, ()> {
    let typ = v.get("type").and_then(Value::as_str).unwrap_or("");
    let rid = v.get("requestId").and_then(Value::as_u64).unwrap_or(0);
    let st_opt = v
        .get("status")
        .and_then(Value::as_array)
        .and_then(|a| a.first());
    let pstate = st_opt
        .and_then(|st| st.get("playerState"))
        .and_then(Value::as_str)
        .unwrap_or("");
    let ireason = st_opt
        .and_then(|st| st.get("idleReason"))
        .and_then(Value::as_str)
        .unwrap_or("");
    let mid = st_opt
        .and_then(|st| st.get("mediaSessionId"))
        .and_then(Value::as_i64);
    let content_id = st_opt
        .and_then(|st| st.pointer("/media/contentId"))
        .and_then(Value::as_str);

    platform::cast_log(&format!(
        "Cast rx MEDIA: typ='{}' reqId={} state='{}' idle='{}' mid={:?} content_present={} content_matches_relay={}",
        typ,
        rid,
        pstate,
        ireason,
        mid,
        content_id.is_some(),
        content_id == Some(state.stream_url)
    ));

    if matches!(
        typ,
        "LOAD_FAILED" | "LOAD_CANCELLED" | "INVALID_REQUEST" | "ERROR"
    ) {
        if load_frame_is_reject_for(typ, rid, state.load_req) {
            platform::cast_log(&format!("Cast LOAD rejected with type={}", typ));
            return Err(());
        }
        platform::cast_log(&format!(
            "Ignoring Cast LOAD rejection for another request: type={} reqId={} expected={}",
            typ, rid, state.load_req
        ));
        return Ok(MediaAction::SkipIteration);
    }
    // Only remember mediaSessionId from messages confirmed for this stream
    let confirmed_req = rid == state.load_req as u64;
    let matches_stream = content_id == Some(state.stream_url);
    if mid.is_some() && (confirmed_req || matches_stream) {
        state.pending_mid = mid;
    }
    match classify_media_status(v, state.load_req, state.stream_url) {
        MediaLoadStatus::Ready(mid) => {
            platform::cast_log(&format!("Cast LOAD ready! mid={:?}", mid));
            state.loaded_mid = mid.or(state.pending_mid);
            state.load_ok = true;
            Ok(MediaAction::Done)
        }
        MediaLoadStatus::Nudge(mid) => {
            state.pending_mid = Some(mid);
            if !state.nudged {
                state.send_play_nudge(stream, mid, "IDLE");
            }
            Ok(MediaAction::Continue)
        }
        MediaLoadStatus::Error(e) => {
            platform::cast_log(&format!("Cast LOAD error: {}", e));
            Err(())
        }
        MediaLoadStatus::Pending => Ok(MediaAction::Continue),
    }
}

fn wait_for_load_ready(
    stream: &mut CastTlsStream,
    inbox: &mut Vec<u8>,
    state: &mut LoadWaitState<'_>,
) -> Result<(), ()> {
    while platform::uptime_ms().saturating_sub(state.start_wait) < state.timeout_ms as u64 {
        if state.grace_period_ready() {
            break;
        }
        let now = platform::uptime_ms();
        let Some(read_timeout) = state.read_timeout(now) else {
            break;
        };

        if let Some(msg) = CastClient::read_msg(stream, inbox, read_timeout)? {
            // PONG addressed to the receiver (original behaviour of this
            // loop, unlike the source-addressed pong elsewhere).
            // Best-effort, see send_pong.
            if CastClient::is_ping(&msg) {
                let _ = CastClient::send_msg(stream, &msg_pong());
                continue;
            }
            if msg.namespace == NS_MEDIA {
                if let Payload::String(ref s) = msg.payload {
                    if let Ok(v) = serde_json::from_str::<Value>(s) {
                        match handle_media_message(stream, state, &v)? {
                            MediaAction::Done => break,
                            MediaAction::SkipIteration => continue,
                            MediaAction::Continue => {}
                        }
                    }
                }
            }
        }

        // Silent-pending nudge (rockcast parity): a media session exists
        // for our LOAD but never reached BUFFERING/PLAYING. Some receiver
        // firmware only starts the live pipeline after an explicit media
        // command, so mirror the desktop client's best-effort PLAY.
        if !state.load_ok && !state.nudged {
            if let Some(mid) = state.pending_mid {
                if platform::uptime_ms().saturating_sub(state.start_wait) >= 2_000 {
                    state.send_play_nudge(stream, mid, "silent");
                }
            }
        }
    }
    Ok(())
}

impl CastClient {
    pub(super) fn load_stream_attempt(
        &mut self,
        stream_url: &str,
        title: &str,
        content_type: &str,
        timeout_ms: u32,
        allow_idle_grace: bool,
    ) -> Result<(), ()> {
        let transport_id = self.transport_id.clone().ok_or(())?;
        let session_id = self.session_id.clone().ok_or(())?;
        let load_req = self.next_req();
        let nudge_req = self.next_req();
        let load_msg = msg_load_stream(
            load_req,
            &transport_id,
            &session_id,
            stream_url,
            title,
            content_type,
        );
        let stream = self.stream.as_mut().ok_or(())?;
        platform::cast_log(&format!(
            "Sending Cast LOAD req={} contentType={}",
            load_req, content_type
        ));
        Self::send_msg(stream, &load_msg)?;

        let mut state = LoadWaitState {
            stream_url,
            transport_id: &transport_id,
            load_req,
            nudge_req,
            timeout_ms,
            start_wait: platform::uptime_ms(),
            allow_idle_grace,
            load_ok: false,
            loaded_mid: None,
            pending_mid: None,
            nudged: false,
            nudge_at: None,
        };
        wait_for_load_ready(stream, &mut self.inbox, &mut state)?;

        if state.load_ok {
            self.media_session_id = state.loaded_mid;
            Ok(())
        } else {
            platform::cast_log(&format!(
                "Cast LOAD timed out after {} ms (contentType={})",
                timeout_ms, content_type
            ));
            Err(())
        }
    }
}
