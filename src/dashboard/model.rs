//! Typed, bounded v1 dashboard snapshot models shared with RockServer's device contract.
//!
//! Every collection and text field has an explicit contract bound enforced by [`super::parse`].
//! The models carry only public card IDs, labels, values, units, freshness, and provenance;
//! they never accept native Home Assistant or Yandex identifiers or credentials.

use serde::{Deserialize, Serialize};

/// Version of the dashboard snapshot JSON contract implemented by this firmware.
pub const DASHBOARD_VERSION: u8 = 1;
/// Hard upper bound of cards in any PC or Home section.
pub const MAX_SECTION_ITEMS: usize = 8;
/// Hard upper bound of daily forecast periods in the weather section.
pub const MAX_FORECAST_PERIODS: usize = 3;
/// Maximum characters of any card label, title, public ID, or group label.
pub const MAX_TEXT_CHARS: usize = 128;
/// Maximum characters of a weather condition token, timestamp, or card ID fragment.
pub const MAX_CONDITION_CHARS: usize = 64;
/// Maximum characters of a section reason code.
pub const MAX_REASON_CHARS: usize = 64;
/// Maximum characters of a unit symbol.
pub const MAX_UNIT_CHARS: usize = 16;

/// Coarse freshness state of a dashboard section or forecast block.
#[derive(Clone, Copy, Debug, Deserialize, Eq, PartialEq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum SectionStatus {
    /// Recent, connected observation from the server read model.
    Fresh,
    /// Last known observation is old or its integration is disconnected.
    Stale,
    /// No usable observation is currently available.
    Unavailable,
}

/// Quality of an individual normalized sensor measurement.
#[derive(Clone, Copy, Debug, Deserialize, Eq, PartialEq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum SensorQuality {
    /// Measured finite value.
    Ok,
    /// Source reported a non-numeric or unsupported value.
    Unknown,
    /// Source reported no available value.
    Unavailable,
}

/// Freshness of an individual normalized sensor measurement.
#[derive(Clone, Copy, Debug, Deserialize, Eq, PartialEq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum SensorFreshness {
    /// Recent and connected observation.
    Fresh,
    /// Last known observation is stale or has unverifiable age.
    Stale,
    /// No usable measurement is available.
    Unavailable,
}

/// Approved RockServer-side source that produced a card value.
#[derive(Clone, Copy, Debug, Deserialize, Eq, PartialEq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum SensorSource {
    /// Home Assistant bridge observation relayed by RockServer.
    HomeAssistant,
    /// RockServer-side Yandex Smart Home read.
    YandexSmartHome,
}

impl SensorSource {
    /// Human-readable source label required in the device snapshot contract.
    pub fn label(self) -> &'static str {
        match self {
            Self::HomeAssistant => "Home Assistant",
            Self::YandexSmartHome => "Яндекс Дом",
        }
    }
}

/// Complete normalized dashboard snapshot v1 for one owner.
#[derive(Clone, Debug, Deserialize, PartialEq, Serialize)]
pub struct DashboardSnapshot {
    /// Contract version; must equal [`DASHBOARD_VERSION`].
    pub version: u8,
    /// Server generation timestamp in RFC 3339 form.
    pub generated_at: String,
    /// Weather section derived from the approved RockServer weather read model.
    pub weather: WeatherSection,
    /// Bounded PC metric cards.
    pub pc: SensorSection,
    /// Bounded Home cards, each with explicit source attribution.
    pub home: SensorSection,
}

/// Revisioned device-facing dashboard envelope shared by HTTP and the control socket.
#[derive(Clone, Debug, Deserialize, PartialEq, Serialize)]
pub struct DeviceDashboardSnapshot {
    /// Monotonically increasing owner-scoped content revision; starts at `1`.
    pub revision: u64,
    /// Strong content ETag formatted as `"sha256:<64 lowercase hex>"`.
    pub etag: String,
    /// Complete bounded dashboard snapshot v1.
    pub snapshot: DashboardSnapshot,
}

/// Weather section with independent current and forecast freshness.
#[derive(Clone, Debug, Deserialize, PartialEq, Serialize)]
pub struct WeatherSection {
    /// Freshness of current conditions.
    pub status: SectionStatus,
    /// Last source observation time when a current or forecast value exists.
    pub updated_at: Option<String>,
    /// Stable machine-readable reason when degraded or unavailable.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub reason: Option<String>,
    /// Freshness of the bounded daily forecast block.
    pub forecast_status: SectionStatus,
    /// Explicit units applied to all numeric weather fields in this snapshot.
    pub units: WeatherUnits,
    /// Current conditions; absent when unavailable or unknown.
    pub current: Option<WeatherCurrent>,
    /// Bounded daily forecast periods ordered by source datetime.
    pub forecast: Vec<ForecastPeriod>,
}

/// Explicit unit symbols applied to weather values.
#[derive(Clone, Debug, Deserialize, PartialEq, Serialize)]
pub struct WeatherUnits {
    /// Temperature unit symbol (`°C` or `°F`).
    pub temperature: Option<String>,
    /// Relative humidity unit symbol (`%`).
    pub humidity: Option<String>,
    /// Wind speed unit symbol (`km/h`, `m/s`, or `mph`).
    pub wind_speed: Option<String>,
    /// Precipitation depth unit symbol (`mm` or `in`).
    pub precipitation: Option<String>,
}

/// Current normalized weather conditions.
#[derive(Clone, Debug, Deserialize, PartialEq, Serialize)]
pub struct WeatherCurrent {
    /// Bounded normalized condition token such as `cloudy`.
    pub condition: Option<String>,
    /// Current temperature in [`WeatherUnits::temperature`].
    pub temperature: Option<f64>,
    /// Relative humidity percentage in [`WeatherUnits::humidity`].
    pub humidity: Option<f64>,
    /// Wind speed in [`WeatherUnits::wind_speed`].
    pub wind_speed: Option<f64>,
    /// Source observation timestamp in RFC 3339 form.
    pub observed_at: String,
}

/// One normalized daily forecast period.
#[derive(Clone, Debug, Deserialize, PartialEq, Serialize)]
pub struct ForecastPeriod {
    /// Source forecast period timestamp in RFC 3339 form.
    pub datetime: String,
    /// Bounded normalized condition token.
    pub condition: Option<String>,
    /// Forecast high temperature in [`WeatherUnits::temperature`].
    pub temperature: Option<f64>,
    /// Forecast low temperature in [`WeatherUnits::temperature`].
    pub templow: Option<f64>,
    /// Forecast precipitation in [`WeatherUnits::precipitation`].
    pub precipitation: Option<f64>,
}

/// PC or Home section with bounded cards and section-level status.
#[derive(Clone, Debug, Deserialize, PartialEq, Serialize)]
pub struct SensorSection {
    /// Freshness derived from included cards.
    pub status: SectionStatus,
    /// Latest source observation time among included cards when known.
    pub updated_at: Option<String>,
    /// Stable machine-readable reason when degraded, partial, or unavailable.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub reason: Option<String>,
    /// Deterministically ordered cards, at most [`MAX_SECTION_ITEMS`].
    pub items: Vec<SensorCard>,
}

/// One bounded normalized sensor card with explicit provenance.
#[derive(Clone, Debug, Deserialize, PartialEq, Serialize)]
pub struct SensorCard {
    /// Stable public card ID; never a native provider entity ID.
    pub id: String,
    /// Bounded human-readable card label.
    pub label: String,
    /// Finite normalized value; absent when quality/freshness is unavailable.
    pub value: Option<f64>,
    /// Supported unit symbol when known.
    pub unit: Option<String>,
    /// Measurement quality.
    pub quality: SensorQuality,
    /// Measurement freshness.
    pub freshness: SensorFreshness,
    /// Approved source identifier.
    pub source: SensorSource,
    /// Human-readable label of the winning source; must match `source.label()`.
    pub source_label: String,
    /// Optional grouping label such as `PC` or a room name.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub group_label: Option<String>,
}
