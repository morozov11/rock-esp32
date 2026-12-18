//! Chromecast constants, discovery/cache domain types and output mode.

use serde_json::{Value, json};

pub const SENDER_ID: &str = "sender-0";
pub const RECEIVER_ID: &str = "receiver-0";
pub const NS_CONNECTION: &str = "urn:x-cast:com.google.cast.tp.connection";
pub const NS_HEARTBEAT: &str = "urn:x-cast:com.google.cast.tp.heartbeat";
pub const NS_RECEIVER: &str = "urn:x-cast:com.google.cast.receiver";
pub const NS_MEDIA: &str = "urn:x-cast:com.google.cast.media";
pub const NS_DEVICEAUTH: &str = "urn:x-cast:com.google.cast.tp.deviceauth";
pub const DEFAULT_MEDIA_RECEIVER: &str = "CC1AD845";
pub const CAST_DEFAULT_PORT: u16 = 8009;

pub const DISCOVERY_TTL_SECONDS: u64 = 60;
pub const MAX_RECEIVERS: usize = 32;

/// Connect / Launch / Load timeout budgets (milliseconds).
pub const CAST_CONNECT_TIMEOUT_MS: u32 = 5_000;
pub const CAST_GET_STATUS_TIMEOUT_MS: u32 = 3_000;
pub const CAST_LAUNCH_TIMEOUT_MS: u32 = 8_000;
/// Ladder timeout budget: worst-case total across all candidate content types
/// stays under ~20 s to protect the session heartbeat watchdog.
pub const CAST_LOAD_LADDER_TIMEOUT_MS: u32 = 20_000;
/// Per-content-type LOAD attempt (rockcast load_media budget, <= 15 s).
pub const CAST_LOAD_ATTEMPT_TIMEOUT_MS: u32 = 10_000;
/// Grace period for RE-17 receiver compatibility: some receivers start playing
/// in IDLE without sending further status messages; if no error is observed
/// for this duration after a PLAY nudge, assume playback started.
pub const CAST_NUDGE_GRACE_MS: u32 = 3_000;
pub const CAST_HEARTBEAT_INTERVAL_MS: u64 = 5_000;

/// Content type of the unified stream source (phase 5): mirrors
/// `rock_source_content_type_t` in rock_source.h — the single shared source
/// both languages read instead of sniffed strings.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SourceContentType {
    Unknown,
    Mpeg,
    Wav,
    Aac,
}

impl SourceContentType {
    /// MIME the relay actually serves for this source: the passthrough ring
    /// carries MP3; AAC/unknown upstreams are transcoded to WAV PCM just
    /// like WAV ones. This is the one mapping point behind Cast LOAD.
    pub fn served_mime(self) -> &'static str {
        match self {
            Self::Mpeg => "audio/mpeg",
            Self::Wav | Self::Aac | Self::Unknown => "audio/wav",
        }
    }

    /// Cast LOAD candidates in rockcast order: the transport the relay
    /// actually serves first, then the fallback ladder (some receiver
    /// firmware keeps a freshly loaded live `audio/wav` stream silently
    /// pending, while the same stream plays when loaded as `audio/mpeg`).
    pub fn cast_load_candidates(self) -> [&'static str; 2] {
        match self {
            Self::Mpeg => ["audio/mpeg", "audio/wav"],
            Self::Wav | Self::Aac | Self::Unknown => ["audio/wav", "audio/mpeg"],
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct DiscoveredReceiver {
    pub key: String,
    pub name: String,
    pub model: String,
    pub host: String,
    pub port: u16,
}

impl DiscoveredReceiver {
    /// Receiver identity policy (phase 4, moved out of the firmware FFI
    /// layer): the canonical key is the device's own id when present,
    /// otherwise host:port.
    pub fn from_discovery(
        id: String,
        name: String,
        model: String,
        host: String,
        port: u16,
    ) -> Self {
        let key = if id.is_empty() {
            format!("{host}:{port}")
        } else {
            id
        };
        Self {
            key,
            name,
            model,
            host,
            port,
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq, serde::Serialize)]
pub struct ChromecastReceiverInfo {
    pub receiver_id: String,
    pub display_name: String,
    pub discovered_at: u64,
    pub expires_at: u64,
}

#[derive(Clone, Debug)]
pub struct CachedReceiver {
    pub receiver_id: String,
    pub key: String,
    pub device: DiscoveredReceiver,
    pub display_name: String,
    pub discovered_at: u64,
    pub expires_at: u64,
}

#[derive(Default, Debug)]
pub struct ReceiverCache {
    entries: Vec<CachedReceiver>,
    next_counter: u32,
}

impl ReceiverCache {
    pub fn new() -> Self {
        Self {
            entries: Vec::new(),
            next_counter: 1,
        }
    }

    pub fn replace(
        &mut self,
        devices: impl IntoIterator<Item = DiscoveredReceiver>,
        now_sec: u64,
    ) -> Vec<ChromecastReceiverInfo> {
        let expires_at = now_sec + DISCOVERY_TTL_SECONDS;
        let mut incoming: Vec<_> = devices.into_iter().collect();
        incoming.sort_by(|a, b| a.name.cmp(&b.name).then_with(|| a.key.cmp(&b.key)));
        incoming.dedup_by(|a, b| a.key == b.key);
        incoming.truncate(MAX_RECEIVERS);

        let mut next = Vec::with_capacity(incoming.len());
        for device in incoming {
            let receiver_id = self
                .entries
                .iter()
                .find(|cached| cached.key == device.key && cached.expires_at > now_sec)
                .map(|cached| cached.receiver_id.clone())
                .unwrap_or_else(|| {
                    let id = format!("rc-{:04x}", self.next_counter);
                    self.next_counter = self.next_counter.wrapping_add(1).max(1);
                    id
                });
            let display_name = safe_display_name(&device.name);
            next.push(CachedReceiver {
                receiver_id,
                key: device.key.clone(),
                display_name,
                device,
                discovered_at: now_sec,
                expires_at,
            });
        }
        self.entries = next;
        self.active_receivers(now_sec)
    }

    pub fn get_fresh(&self, receiver_id: &str, now_sec: u64) -> Option<DiscoveredReceiver> {
        self.entries
            .iter()
            .find(|cached| cached.receiver_id == receiver_id && cached.expires_at > now_sec)
            .map(|cached| cached.device.clone())
    }

    pub fn get_entry(&self, receiver_id: &str, now_sec: u64) -> Option<CachedReceiver> {
        self.entries
            .iter()
            .find(|cached| cached.receiver_id == receiver_id && cached.expires_at > now_sec)
            .cloned()
    }

    pub fn active_receivers(&self, now_sec: u64) -> Vec<ChromecastReceiverInfo> {
        self.entries
            .iter()
            .filter(|cached| cached.expires_at > now_sec)
            .map(|cached| ChromecastReceiverInfo {
                receiver_id: cached.receiver_id.clone(),
                display_name: cached.display_name.clone(),
                discovered_at: cached.discovered_at,
                expires_at: cached.expires_at,
            })
            .collect()
    }
}

pub fn safe_display_name(raw: &str) -> String {
    let cleaned: String = raw.chars().filter(|c| !c.is_control()).collect();
    let trimmed = cleaned.trim();
    if trimmed.is_empty() {
        "Chromecast".to_string()
    } else {
        trimmed.chars().take(128).collect()
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum OutputMode {
    Local,
    Chromecast {
        receiver_id: String,
        receiver_name: String,
    },
}

impl OutputMode {
    pub fn is_chromecast(&self) -> bool {
        matches!(self, Self::Chromecast { .. })
    }

    pub fn to_snapshot_value(&self) -> Value {
        match self {
            Self::Local => json!({
                "mode": "local"
            }),
            Self::Chromecast { receiver_id, .. } => json!({
                "mode": "chromecast",
                "receiver_id": receiver_id
            }),
        }
    }
}
