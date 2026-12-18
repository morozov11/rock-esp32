//! Last-valid-snapshot cache and freshness state machine for the dashboard client.
//!
//! The client is platform-independent: callers supply uptime milliseconds and deliver already
//! validated snapshot/unchanged/error events. It never accumulates history or unbounded buffers;
//! a new snapshot replaces the previous cache entry, and the cache survives session reconnects so
//! the UI can keep showing cached data while offline or stale.

use crate::dashboard::model::{
    DashboardSnapshot, DeviceDashboardSnapshot, SectionStatus, SensorSection, WeatherSection,
};
use crate::dashboard::parse::DashboardError;

/// Server resync cadence documented by the control-socket contract (60 seconds).
pub const DASHBOARD_RESYNC_INTERVAL_MS: u64 = 60_000;
/// Connected client marks cached data stale after this long without a server confirmation.
pub const DASHBOARD_STALE_AFTER_MS: u64 = 150_000;
/// Deadline for the first dashboard message after a subscription request.
pub const DASHBOARD_SUBSCRIBE_TIMEOUT_MS: u64 = 30_000;
/// Bounded resubscribe backoff after a timeout or protocol rejection.
const SUBSCRIBE_BACKOFF_MS: [u64; 4] = [5_000, 15_000, 30_000, 60_000];

/// Explicit dashboard delivery state exposed to the GUI layer.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum DashboardState {
    /// Connected or waiting for the first valid snapshot; no usable cache yet.
    Loading,
    /// Connected and the latest cached snapshot was recently confirmed by RockServer.
    Ready,
    /// Cached data exists but has not been confirmed recently (or delivery failed); keep showing it.
    Stale,
    /// Connected but dashboard delivery was rejected/failed and no fresh snapshot is available.
    Unavailable,
    /// No active device-control session (network or RockServer unavailable); cache is preserved.
    Offline,
}

impl DashboardState {
    /// Stable numerical value mirrored by `rock_gui_dashboard_state_t` in the C ABI.
    pub fn abi_value(self) -> i32 {
        match self {
            Self::Loading => 0,
            Self::Ready => 1,
            Self::Stale => 2,
            Self::Unavailable => 3,
            Self::Offline => 4,
        }
    }
}

/// Request from [`DashboardClient::tick`] to send one `dashboard.subscribe` frame.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct DashboardSubscribe {
    /// Optional ETag of the last cached valid snapshot, avoiding a redundant body on reconnect.
    pub if_none_match: Option<String>,
}

/// Per-section freshness metadata paired with the local cache timestamps.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct SectionFreshness<'a> {
    /// Server-reported freshness of the section.
    pub status: SectionStatus,
    /// Latest source observation timestamp when known.
    pub updated_at: Option<&'a str>,
    /// Stable machine-readable reason when degraded or unavailable.
    pub reason: Option<&'a str>,
    /// Local uptime when this snapshot content was last replaced.
    pub received_at_ms: u64,
    /// Local uptime when RockServer last confirmed this revision/ETag (snapshot or unchanged).
    pub confirmed_at_ms: u64,
}

/// Last valid snapshot kept in RAM with local receipt/confirmation timestamps.
#[derive(Clone, Debug, PartialEq)]
pub struct CachedDashboard {
    /// Validated revisioned snapshot envelope received from RockServer.
    pub envelope: DeviceDashboardSnapshot,
    /// Local monotonic revision incremented only when snapshot content changes.
    pub content_revision: u32,
    /// Local uptime when this content was received.
    pub received_at_ms: u64,
    /// Local uptime when the server last confirmed this content via snapshot or unchanged.
    pub confirmed_at_ms: u64,
}

impl CachedDashboard {
    /// Weather section freshness metadata from the cached snapshot.
    pub fn weather_freshness(&self) -> SectionFreshness<'_> {
        let section: &WeatherSection = &self.envelope.snapshot.weather;
        SectionFreshness {
            status: section.status,
            updated_at: section.updated_at.as_deref(),
            reason: section.reason.as_deref(),
            received_at_ms: self.received_at_ms,
            confirmed_at_ms: self.confirmed_at_ms,
        }
    }

    /// PC section freshness metadata from the cached snapshot.
    pub fn pc_freshness(&self) -> SectionFreshness<'_> {
        sensor_freshness(
            &self.envelope.snapshot.pc,
            self.received_at_ms,
            self.confirmed_at_ms,
        )
    }

    /// Home section freshness metadata from the cached snapshot.
    pub fn home_freshness(&self) -> SectionFreshness<'_> {
        sensor_freshness(
            &self.envelope.snapshot.home,
            self.received_at_ms,
            self.confirmed_at_ms,
        )
    }

    /// Borrows the cached snapshot model.
    pub fn snapshot(&self) -> &DashboardSnapshot {
        &self.envelope.snapshot
    }
}

fn sensor_freshness(
    section: &SensorSection,
    received_at_ms: u64,
    confirmed_at_ms: u64,
) -> SectionFreshness<'_> {
    SectionFreshness {
        status: section.status,
        updated_at: section.updated_at.as_deref(),
        reason: section.reason.as_deref(),
        received_at_ms,
        confirmed_at_ms,
    }
}

/// Bounded dashboard client state machine and snapshot cache.
#[derive(Debug)]
pub struct DashboardClient {
    state: DashboardState,
    diagnostic: &'static str,
    connected: bool,
    /// Whether the connected RockServer advertised dashboard delivery in `protocol.welcome`.
    server_supported: bool,
    subscribed: bool,
    awaiting_first: bool,
    cache: Option<CachedDashboard>,
    next_content_revision: u32,
    next_subscribe_at_ms: u64,
    last_subscribe_sent_ms: u64,
    subscribe_attempt: u32,
    last_confirmed_ms: u64,
    ui_revision: u64,
}

impl DashboardClient {
    /// Creates a client waiting for the first device-control session.
    pub const fn new() -> Self {
        Self {
            state: DashboardState::Loading,
            diagnostic: "",
            connected: false,
            server_supported: false,
            subscribed: false,
            awaiting_first: false,
            cache: None,
            next_content_revision: 0,
            next_subscribe_at_ms: 0,
            last_subscribe_sent_ms: 0,
            subscribe_attempt: 0,
            last_confirmed_ms: 0,
            ui_revision: 0,
        }
    }

    /// Returns the current GUI-visible dashboard state.
    pub fn state(&self) -> DashboardState {
        self.state
    }

    /// Returns the static last failure diagnostic code, or an empty string.
    pub fn diagnostic(&self) -> &'static str {
        self.diagnostic
    }

    /// Returns the last valid snapshot cache, if any.
    pub fn cache(&self) -> Option<&CachedDashboard> {
        self.cache.as_ref()
    }

    /// Monotonic revision that changes only when GUI-visible state or snapshot content changes.
    pub fn ui_revision(&self) -> u64 {
        self.ui_revision
    }

    /// Begins a new authenticated device-control session.
    ///
    /// `server_supported` comes from the server's `protocol.welcome` capabilities. A legacy
    /// RockServer without dashboard delivery must not receive `dashboard.subscribe` because
    /// older servers close the control socket with `invalid_message` (1007), causing a
    /// reconnect loop and blinking link indicator. Such a session stays connected with an
    /// explicit `unavailable_server` state (or `stale` when a cached snapshot exists) and
    /// schedules no subscription attempts.
    pub fn session_started(&mut self, now_ms: u64, server_supported: bool) -> bool {
        let was_connected = self.connected;
        self.connected = true;
        self.server_supported = server_supported;
        self.subscribed = false;
        self.awaiting_first = false;
        self.subscribe_attempt = 0;
        self.next_subscribe_at_ms = now_ms;
        self.last_subscribe_sent_ms = 0;
        let (next_state, diagnostic) = if !server_supported {
            if self.cache.is_some() {
                (DashboardState::Stale, "unsupported_server")
            } else {
                (DashboardState::Unavailable, "unsupported_server")
            }
        } else if self.cache.is_some() {
            (DashboardState::Stale, "")
        } else {
            (DashboardState::Loading, "")
        };
        let changed = self.transition(next_state, diagnostic);
        if !was_connected && !changed {
            self.bump_ui();
            return true;
        }
        changed
    }

    /// Ends the active session while preserving the last valid snapshot for offline display.
    pub fn session_ended(&mut self, _now_ms: u64) -> bool {
        self.connected = false;
        self.subscribed = false;
        self.awaiting_first = false;
        self.transition(DashboardState::Offline, "")
    }

    /// Advances deadlines and returns a subscription request when one is due.
    pub fn tick(&mut self, now_ms: u64) -> Option<DashboardSubscribe> {
        if !self.connected || !self.server_supported {
            return None;
        }
        if self.state == DashboardState::Ready
            && now_ms.saturating_sub(self.last_confirmed_ms) >= DASHBOARD_STALE_AFTER_MS
        {
            self.subscribed = false;
            self.awaiting_first = false;
            self.transition(DashboardState::Stale, "stale_timeout");
            self.schedule_retry(now_ms);
        }
        if self.subscribed
            && self.awaiting_first
            && now_ms.saturating_sub(self.last_subscribe_sent_ms) >= DASHBOARD_SUBSCRIBE_TIMEOUT_MS
        {
            self.subscribed = false;
            self.awaiting_first = false;
            self.note_failure(now_ms, "subscribe_timeout");
        }
        if !self.subscribed && now_ms >= self.next_subscribe_at_ms {
            self.subscribed = true;
            self.awaiting_first = true;
            self.last_subscribe_sent_ms = now_ms;
            let if_none_match = self
                .cache
                .as_ref()
                .map(|cached| cached.envelope.etag.clone());
            return Some(DashboardSubscribe { if_none_match });
        }
        None
    }

    /// Handles a validated full snapshot push from RockServer.
    pub fn on_snapshot(&mut self, now_ms: u64, envelope: DeviceDashboardSnapshot) -> bool {
        let same_content = self
            .cache
            .as_ref()
            .is_some_and(|cached| cached.envelope.etag == envelope.etag);
        if same_content {
            if let Some(cached) = self.cache.as_mut() {
                cached.confirmed_at_ms = now_ms;
                cached.envelope.revision = envelope.revision;
            }
            self.last_confirmed_ms = now_ms;
            self.server_supported = true;
            self.subscribed = true;
            self.awaiting_first = false;
            self.subscribe_attempt = 0;
            return self.transition(DashboardState::Ready, "");
        }
        let next_revision = self.next_content_revision.wrapping_add(1).max(1);
        self.next_content_revision = next_revision;
        self.cache = Some(CachedDashboard {
            envelope,
            content_revision: next_revision,
            received_at_ms: now_ms,
            confirmed_at_ms: now_ms,
        });
        self.last_confirmed_ms = now_ms;
        self.server_supported = true;
        self.subscribed = true;
        self.awaiting_first = false;
        self.subscribe_attempt = 0;
        self.state = DashboardState::Ready;
        self.diagnostic = "";
        self.bump_ui();
        true
    }

    /// Handles a `dashboard.unchanged` acknowledgement; no snapshot body is stored or redrawn.
    pub fn on_unchanged(
        &mut self,
        now_ms: u64,
        revision: u64,
        etag: &str,
    ) -> Result<(), &'static str> {
        let matches = self
            .cache
            .as_ref()
            .is_some_and(|cached| cached.envelope.etag == etag);
        if !matches {
            self.subscribed = false;
            self.awaiting_first = false;
            self.note_failure(now_ms, "unchanged_mismatch");
            return Err("unchanged_mismatch");
        }
        if let Some(cached) = self.cache.as_mut() {
            cached.confirmed_at_ms = now_ms;
            cached.envelope.revision = revision;
        }
        self.last_confirmed_ms = now_ms;
        self.server_supported = true;
        self.subscribed = true;
        self.awaiting_first = false;
        self.subscribe_attempt = 0;
        self.transition(DashboardState::Ready, "");
        Ok(())
    }

    /// Records a deterministic parse/oversized rejection while preserving the last valid cache.
    pub fn on_error(&mut self, now_ms: u64, error: DashboardError) -> bool {
        if !self.connected {
            return false;
        }
        self.subscribed = false;
        self.awaiting_first = false;
        self.note_failure(now_ms, error.code());
        true
    }

    /// Records a dashboard subscription protocol rejection (`invalid_payload`/`rate_limited`).
    ///
    /// Only meaningful while the first response to a subscription request is outstanding so an
    /// unrelated command error cannot reset an established dashboard subscription.
    pub fn on_subscribe_error(&mut self, now_ms: u64, diagnostic: &'static str) -> bool {
        if !self.connected || !self.awaiting_first {
            return false;
        }
        self.subscribed = false;
        self.awaiting_first = false;
        self.note_failure(now_ms, diagnostic);
        true
    }

    /// Records that the server rejected `dashboard.subscribe` as an unknown/unsupported
    /// message while the first response was outstanding. Dashboard delivery is disabled for
    /// the session without scheduling another subscription or disturbing other commands.
    pub fn on_subscribe_unsupported(&mut self, diagnostic: &'static str) -> bool {
        if !self.connected || !self.awaiting_first {
            return false;
        }
        self.server_supported = false;
        self.subscribed = false;
        self.awaiting_first = false;
        let next = if self.cache.is_some() {
            DashboardState::Stale
        } else {
            DashboardState::Unavailable
        };
        self.transition(next, diagnostic);
        true
    }

    /// Records a failed local send of the subscription frame and schedules bounded backoff.
    pub fn on_subscribe_send_failed(&mut self, now_ms: u64) -> bool {
        if !self.connected {
            return false;
        }
        self.subscribed = false;
        self.awaiting_first = false;
        self.note_failure(now_ms, "subscribe_send_failed");
        true
    }

    fn note_failure(&mut self, now_ms: u64, diagnostic: &'static str) {
        let next = if self.cache.is_some() {
            DashboardState::Stale
        } else if self.state == DashboardState::Offline {
            DashboardState::Offline
        } else {
            DashboardState::Unavailable
        };
        self.transition(next, diagnostic);
        self.schedule_retry(now_ms);
    }

    fn schedule_retry(&mut self, now_ms: u64) {
        let index = (self.subscribe_attempt as usize).min(SUBSCRIBE_BACKOFF_MS.len() - 1);
        let delay = SUBSCRIBE_BACKOFF_MS[index];
        self.subscribe_attempt = self.subscribe_attempt.saturating_add(1);
        self.next_subscribe_at_ms = now_ms.saturating_add(delay);
    }

    fn transition(&mut self, state: DashboardState, diagnostic: &'static str) -> bool {
        if self.state == state && self.diagnostic == diagnostic {
            return false;
        }
        self.state = state;
        self.diagnostic = diagnostic;
        self.bump_ui();
        true
    }

    fn bump_ui(&mut self) {
        self.ui_revision = self.ui_revision.wrapping_add(1);
    }
}

impl Default for DashboardClient {
    fn default() -> Self {
        Self::new()
    }
}
