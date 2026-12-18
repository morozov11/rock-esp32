//! Chromecast client implementation managing TLS transport and DMR session.
//! Split into session transport helpers (session.rs) and LOAD wait-state
//! helpers (load.rs); public(crate) API stays on CastClient.

mod load;
mod session;

use super::platform::{self, CastTlsStream};
use crate::device_control::cast::*;
use crate::device_control::cast_proto::CastMessage;

pub(crate) struct CastClient {
    stream: Option<CastTlsStream>,
    inbox: Vec<u8>,
    req_id: u32,
    receiver_id: Option<String>,
    receiver_name: Option<String>,
    receiver: Option<DiscoveredReceiver>,
    transport_id: Option<String>,
    session_id: Option<String>,
    media_session_id: Option<i64>,
    last_ping: u64,
}

impl CastClient {
    pub(crate) fn new() -> Self {
        Self {
            stream: None,
            inbox: Vec::with_capacity(4096),
            req_id: 1,
            receiver_id: None,
            receiver_name: None,
            receiver: None,
            transport_id: None,
            session_id: None,
            media_session_id: None,
            last_ping: 0,
        }
    }

    pub(crate) fn is_connected(&self) -> bool {
        self.stream.is_some() && self.transport_id.is_some()
    }

    pub(crate) fn receiver_id(&self) -> Option<&str> {
        self.receiver_id.as_deref()
    }

    #[allow(dead_code)]
    pub(crate) fn receiver_name(&self) -> Option<&str> {
        self.receiver_name.as_deref()
    }

    fn next_req(&mut self) -> u32 {
        let cur = self.req_id;
        self.req_id = self.req_id.wrapping_add(1).max(1);
        cur
    }

    fn send_msg(stream: &mut CastTlsStream, msg: &CastMessage) -> Result<(), ()> {
        let frame = msg.encode_framed();
        stream.send(&frame, 3000)
    }

    pub(crate) fn connect(
        &mut self,
        receiver_id: &str,
        device: &DiscoveredReceiver,
    ) -> Result<(), ()> {
        self.disconnect();

        let mut stream =
            CastTlsStream::connect(&device.host, device.port, CAST_CONNECT_TIMEOUT_MS).ok_or(())?;

        Self::authenticate(&mut stream, &mut self.inbox);

        // 1. Send CONNECT to receiver-0
        Self::send_msg(&mut stream, &msg_connect(RECEIVER_ID))?;

        // 2. Mirror the desktop client: reuse an already-running DMR before
        // issuing LAUNCH.  Repeated LAUNCH calls leave some receivers in an
        // IDLE media session which does not consume a subsequent live LOAD.
        let status_req = self.next_req();
        Self::send_msg(&mut stream, &msg_get_receiver_status(status_req))?;
        let mut app_session = Self::query_dmr(
            &mut stream,
            &mut self.inbox,
            status_req,
            CAST_GET_STATUS_TIMEOUT_MS as u64,
        )?;

        // 3. No active DMR: launch it, then wait for its session identifiers.
        if app_session.is_none() {
            let launch_req = self.next_req();
            Self::send_msg(&mut stream, &msg_launch_dmr(launch_req))?;
            app_session = Self::wait_launch_dmr(
                &mut stream,
                &mut self.inbox,
                launch_req,
                CAST_LAUNCH_TIMEOUT_MS as u64,
            )?;
        }

        let app = app_session.ok_or(())?;

        // 4. Send CONNECT to application's transport_id
        Self::send_msg(&mut stream, &msg_connect(&app.transport_id))?;

        self.stream = Some(stream);
        self.transport_id = Some(app.transport_id);
        self.session_id = Some(app.session_id);
        self.receiver_id = Some(receiver_id.to_string());
        self.receiver_name = Some(device.name.clone());
        self.receiver = Some(device.clone());
        self.last_ping = platform::uptime_ms();

        Ok(())
    }

    pub(crate) fn load_stream(
        &mut self,
        stream_url: &str,
        title: &str,
        content: SourceContentType,
    ) -> Result<(), ()> {
        // rockcast parity (candidate_content_types): try the transport the
        // relay actually serves first, then the fallback ladder.
        let candidates = content.cast_load_candidates();
        let last = candidates[candidates.len() - 1];
        let ladder_start = platform::uptime_ms();
        for content_type in candidates {
            let elapsed = platform::uptime_ms().saturating_sub(ladder_start);
            if elapsed >= CAST_LOAD_LADDER_TIMEOUT_MS as u64 {
                platform::cast_log("Cast LOAD ladder budget exhausted");
                return Err(());
            }
            let remaining = (CAST_LOAD_LADDER_TIMEOUT_MS as u64 - elapsed) as u32;
            let attempt_timeout = remaining.min(CAST_LOAD_ATTEMPT_TIMEOUT_MS);
            match self.load_stream_attempt(
                stream_url,
                title,
                content_type,
                attempt_timeout,
                content == SourceContentType::Mpeg,
            ) {
                Ok(()) => return Ok(()),
                Err(()) if content_type != last => {
                    platform::cast_log(&format!(
                        "Cast LOAD did not start for {}; retrying with next content type",
                        content_type
                    ));
                }
                Err(()) => return Err(()),
            }
        }
        // Defensive only (candidates is never empty: it always contains the
        // preferred transport): an explicit error path instead of a panic —
        // the board builds with panic=abort.
        Err(())
    }

    /// Teardown cluster (phase 5 swallowed-error policy): stop_media/stop/
    /// disconnect send their CLOSE/STOP frames best-effort — the socket is
    /// about to be dropped anyway, and a receiver that misses them is
    /// recovered by the next connect()'s DMR-reuse probe. No logging: the
    /// ensuing state is "no cast session", which the UI already reflects.
    pub(crate) fn stop_media(&mut self) -> Result<(), ()> {
        let req = self.next_req();
        if let (Some(transport_id), Some(mid)) = (&self.transport_id, self.media_session_id) {
            let msg = msg_stop_media(req, transport_id, mid);
            if let Some(ref mut stream) = self.stream {
                let _ = Self::send_msg(stream, &msg);
            }
        }
        self.media_session_id = None;
        Ok(())
    }

    pub(crate) fn stop(&mut self) -> Result<(), ()> {
        // Teardown cluster: best-effort sends, see stop_media's doc comment.
        let _ = self.stop_media();
        let req = self.next_req();
        let stop_receiver_msg = self.session_id.as_ref().map(|s| msg_stop_receiver(req, s));
        let close_conn_msg = msg_close_connection(RECEIVER_ID);
        let close_tid_msg = self
            .transport_id
            .as_ref()
            .map(|tid| msg_close_connection(tid));

        if let Some(ref mut stream) = self.stream {
            if let Some(msg) = stop_receiver_msg {
                let _ = Self::send_msg(stream, &msg);
            }
            let _ = Self::send_msg(stream, &close_conn_msg);
            if let Some(msg) = close_tid_msg {
                let _ = Self::send_msg(stream, &msg);
            }
        }
        Ok(())
    }

    pub(crate) fn set_volume(&mut self, volume_0_to_100: u8) -> Result<(), ()> {
        let req = self.next_req();
        let level = (volume_0_to_100 as f32) / 100.0;
        let msg = msg_set_volume(req, level);
        if let Some(ref mut stream) = self.stream {
            Self::send_msg(stream, &msg)
        } else {
            Ok(())
        }
    }

    pub(crate) fn disconnect(&mut self) {
        // Teardown cluster: best-effort sends, see stop_media's doc comment.
        let _ = self.stop();
        self.stream = None;
        self.transport_id = None;
        self.session_id = None;
        self.media_session_id = None;
        self.receiver_id = None;
        self.receiver_name = None;
        self.receiver = None;
        self.inbox.clear();
    }

    /// Close the underlying transport stream without clearing target receiver identity,
    /// so a later play/resume can reconnect on demand without blocking idle/pause states.
    pub(crate) fn close_stream(&mut self) {
        self.stream = None;
        self.transport_id = None;
        self.session_id = None;
        self.media_session_id = None;
        self.inbox.clear();
    }

    pub(crate) fn reconnect(&mut self) -> Result<(), ()> {
        let receiver_id = self.receiver_id.clone().ok_or(())?;
        let receiver = self.receiver.clone().ok_or(())?;
        self.connect(&receiver_id, &receiver)
    }

    pub(crate) fn pump(&mut self) -> Result<(), ()> {
        let Some(ref mut stream) = self.stream else {
            return Ok(());
        };

        // Send heartbeat ping every 5 seconds to receiver and active
        // transport. Best-effort (phase 5 policy): a dead link is detected
        // by the pump's read error, which triggers reconnect — a lost ping
        // changes nothing about that outcome.
        if platform::uptime_ms() - self.last_ping >= CAST_HEARTBEAT_INTERVAL_MS {
            self.last_ping = platform::uptime_ms();
            let _ = Self::send_msg(stream, &msg_ping());
            if let Some(ref tid) = self.transport_id {
                let _ = Self::send_msg(stream, &msg_ping_to(tid));
            }
        }

        // Quick non-blocking poll of inbound packets
        while let Some(msg) = Self::read_msg(stream, &mut self.inbox, 10)? {
            if Self::is_ping(&msg) {
                Self::send_pong(stream, &msg);
            }
        }

        Ok(())
    }
}
