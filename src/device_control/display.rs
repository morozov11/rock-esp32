use serde_json::{json, Value};
use super::bounded;
use super::protocol::{Envelope, DISPLAY_SURFACE_ID};

pub const DISPLAY_MAX_ITEMS: usize = 8;
pub const DISPLAY_MAX_TEXT_LENGTH: usize = 128;

#[derive(Clone, Debug, PartialEq)]
pub enum DisplayView {
    Text(String),
    NowPlaying {
        station_id: String,
        title: String,
        subtitle: String,
    },
    /// Compatibility presentation for "show sensors"/Home (DASH-08).
    ///
    /// The bounded payload is validated and kept for state equality, but the
    /// device renders the Home dashboard tab from the DASH-03/07 model instead
    /// of the legacy overlay.
    SensorGrid {
        title: String,
        items: Vec<String>,
    },
}

impl DisplayView {
    pub fn name(&self) -> &'static str {
        match self {
            Self::Text(_) => "text",
            Self::NowPlaying { .. } => "now_playing",
            Self::SensorGrid { .. } => "sensor_grid",
        }
    }
}

#[derive(Debug, PartialEq)]
pub struct DisplayCommand {
    pub command_id: String,
    pub view: DisplayView,
}

fn string_field<'a>(
    body: &'a serde_json::Map<String, Value>,
    name: &str,
    min: usize,
    max: usize,
) -> Result<&'a str, &'static str> {
    let value = body
        .get(name)
        .and_then(Value::as_str)
        .ok_or("invalid_payload")?;
    if bounded(value, min, max) {
        Ok(value)
    } else {
        Err("invalid_payload")
    }
}

/// Returns true for command body names handled by [`display_command`].
///
/// Kept next to the parser so transport dispatch and the parser cannot drift
/// apart again (`display.show_view` / `display.show_text`, DASH-08).
pub fn is_display_command_name(name: &str) -> bool {
    matches!(name, "display.show_view" | "display.show_text")
}

/// Parses only the local display capability advertised by this firmware.
pub fn display_command(frame: &Envelope) -> Result<DisplayCommand, &'static str> {
    if frame.kind != "device.command" {
        return Err("unsupported_message_type");
    }
    let command_id = frame
        .payload
        .get("command_id")
        .and_then(Value::as_str)
        .ok_or("invalid_payload")?;
    if !bounded(command_id, 1, 128) {
        return Err("invalid_payload");
    }
    let surface = frame
        .payload
        .get("target")
        .and_then(Value::as_object)
        .and_then(|target| target.get("surface_id"))
        .and_then(Value::as_str);
    if surface != Some(DISPLAY_SURFACE_ID) {
        return Err("capability_not_supported");
    }
    let body = frame
        .payload
        .get("body")
        .and_then(Value::as_object)
        .ok_or("invalid_payload")?;
    let view = match body.get("name").and_then(Value::as_str) {
        Some("display.show_text") => {
            DisplayView::Text(string_field(body, "text", 1, DISPLAY_MAX_TEXT_LENGTH)?.into())
        }
        Some("display.show_view") => match body.get("view").and_then(Value::as_str) {
            Some("now_playing") => DisplayView::NowPlaying {
                station_id: string_field(body, "station_id", 1, 128)?.into(),
                title: string_field(body, "title", 1, DISPLAY_MAX_TEXT_LENGTH)?.into(),
                subtitle: {
                    let subtitle = match body.get("subtitle") {
                        Some(value) => Some(value.as_str().ok_or("invalid_payload")?),
                        None => None,
                    };
                    if subtitle.is_some_and(|s| !bounded(s, 0, DISPLAY_MAX_TEXT_LENGTH)) {
                        return Err("invalid_payload");
                    }
                    subtitle.unwrap_or("").into()
                },
            },
            Some("sensor_grid") => {
                let title = string_field(body, "title", 1, DISPLAY_MAX_TEXT_LENGTH)?.into();
                let cards = body
                    .get("items")
                    .and_then(Value::as_array)
                    .ok_or("invalid_payload")?;
                if cards.len() > DISPLAY_MAX_ITEMS {
                    return Err("invalid_payload");
                }
                let mut items = Vec::with_capacity(cards.len());
                for card in cards {
                    let card = card.as_object().ok_or("invalid_payload")?;
                    string_field(card, "entity_id", 3, 128)?;
                    let label = string_field(card, "label", 1, 64)?;
                    let value = card.get("value").ok_or("invalid_payload")?.to_string();
                    let unit = card.get("unit").and_then(Value::as_str).unwrap_or("");
                    let freshness = string_field(card, "freshness", 1, 16)?;
                    let quality = string_field(card, "quality", 1, 16)?;
                    if !bounded(unit, 0, 16)
                        || !matches!(freshness, "fresh" | "stale" | "unknown")
                        || !matches!(quality, "ok" | "degraded" | "unavailable" | "unknown")
                        || value.len() > 64
                    {
                        return Err("invalid_payload");
                    }
                    items.push(format!(
                        "{}: {} {} ({})",
                        label,
                        value.trim_matches('"'),
                        unit,
                        freshness
                    ));
                }
                DisplayView::SensorGrid { title, items }
            }
            _ => return Err("capability_not_supported"),
        },
        _ => return Err("capability_not_supported"),
    };
    Ok(DisplayCommand {
        command_id: command_id.into(),
        view,
    })
}

/// Render decision for one validated display presentation application.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct DisplayApplyDecision {
    /// The stored display view changed and a new state snapshot must be published.
    pub changed: bool,
    /// The presentation must be rendered (or re-focused) on the GUI.
    pub render: bool,
}

/// DASH-08: an identical `sensor_grid` replay still focuses the Home tab because
/// the user may have switched tabs locally while `DisplayState` kept the same
/// presentation. `text` and `now_playing` keep pure replay idempotency.
fn replay_requires_render(view: &DisplayView) -> bool {
    matches!(view, DisplayView::SensorGrid { .. })
}

#[derive(Debug)]
pub struct DisplayState {
    view: Option<DisplayView>,
    revision: u64,
}

impl DisplayState {
    pub fn new() -> Self {
        Self {
            view: None,
            revision: 1,
        }
    }
    pub fn revision(&self) -> u64 {
        self.revision
    }
    pub fn view_name(&self) -> &'static str {
        self.view
            .as_ref()
            .map(DisplayView::name)
            .unwrap_or("dismissed")
    }
    /// An identical replay deliberately does not redraw or create a new state revision.
    pub fn apply(&mut self, view: DisplayView) -> bool {
        if self.view.as_ref() == Some(&view) {
            return false;
        }
        self.view = Some(view);
        self.revision += 1;
        true
    }

    /// Applies one validated presentation and returns whether state changed and
    /// whether rendering is required.
    ///
    /// A changed view is rendered and published. An identical `sensor_grid`
    /// replay requests rendering without changing `DisplayState`/revision or
    /// publishing a snapshot, so a remote/voice "show sensors" request brings
    /// the Home tab back regardless of local tab navigation. Identical `text`
    /// and `now_playing` replays remain pure no-ops.
    pub fn apply_for_presentation(&mut self, view: &DisplayView) -> DisplayApplyDecision {
        let changed = self.apply(view.clone());
        DisplayApplyDecision {
            changed,
            render: changed || replay_requires_render(view),
        }
    }
}

pub fn display_state(state: &DisplayState) -> Value {
    json!({"display": {"surface_id": DISPLAY_SURFACE_ID, "view": state.view_name()}})
}

#[cfg(test)]
mod tests {
    use super::*;

    fn command(body: Value) -> Envelope {
        Envelope {
            protocol_version: 1,
            message_id: "10000000-0000-4000-8000-000000000001".into(),
            kind: "device.command".into(),
            sent_at: "2026-09-09T00:00:00Z".into(),
            payload: json!({"command_id":"60000000-0000-4000-8000-000000000001", "target":{"surface_id":"display.main"}, "body":body}),
        }
    }

    #[test]
    fn display_profile_is_bounded_and_idempotent() {
        let view = display_command(&command(json!({"name":"display.show_view","view":"sensor_grid","title":"Kitchen","items":[{"entity_id":"sensor.temperature","label":"Temperature","value":21.5,"unit":"\u{00B0}C","quality":"ok","freshness":"fresh"}]}))).unwrap().view;
        let mut state = DisplayState::new();
        assert!(state.apply(view.clone()));
        assert!(!state.apply(view));
        assert_eq!(state.revision(), 2);
        assert_eq!(state.view_name(), "sensor_grid");
    }

    #[test]
    fn text_and_now_playing_replays_do_not_redraw_or_advance_revision() {
        let text = display_command(&command(
            json!({"name":"display.show_text","text":"Station unavailable"}),
        ))
        .unwrap()
        .view;
        let now_playing = display_command(&command(json!({
            "name":"display.show_view","view":"now_playing",
            "station_id":"station.rock","title":"Rock Radio","subtitle":"Live"
        })))
        .unwrap()
        .view;
        let grid = display_command(&command(json!({
            "name":"display.show_view","view":"sensor_grid",
            "title":"Sensors","items":[]
        })))
        .unwrap()
        .view;
        let mut state = DisplayState::new();
        assert!(state.apply(text.clone()));
        assert_eq!((state.view_name(), state.revision()), ("text", 2));
        assert!(!state.apply(text));
        assert_eq!((state.view_name(), state.revision()), ("text", 2));

        assert!(state.apply(now_playing.clone()));
        assert_eq!((state.view_name(), state.revision()), ("now_playing", 3));
        assert!(!state.apply(now_playing));
        assert_eq!((state.view_name(), state.revision()), ("now_playing", 3));

        assert!(state.apply(grid.clone()));
        assert_eq!((state.view_name(), state.revision()), ("sensor_grid", 4));
        assert!(!state.apply(grid));
        assert_eq!((state.view_name(), state.revision()), ("sensor_grid", 4));
    }

    #[test]
    fn sensor_grid_replay_requests_render_without_state_or_revision_change() {
        let grid = display_command(&command(json!({
            "name":"display.show_view","view":"sensor_grid",
            "title":"Sensors","items":[]
        })))
        .unwrap()
        .view;
        let mut state = DisplayState::new();
        let first = state.apply_for_presentation(&grid);
        assert_eq!(
            first,
            DisplayApplyDecision {
                changed: true,
                render: true
            }
        );
        assert_eq!((state.view_name(), state.revision()), ("sensor_grid", 2));

        // The user may have switched tabs manually; an identical remote/voice
        // replay must still render/focus Home, but state stays untouched.
        let replay = state.apply_for_presentation(&grid);
        assert_eq!(
            replay,
            DisplayApplyDecision {
                changed: false,
                render: true
            }
        );
        assert_eq!((state.view_name(), state.revision()), ("sensor_grid", 2));
    }

    #[test]
    fn text_and_now_playing_replays_remain_pure_noops() {
        let mut state = DisplayState::new();
        for body in [
            json!({"name":"display.show_text","text":"Station unavailable"}),
            json!({"name":"display.show_view","view":"now_playing",
                "station_id":"station.rock","title":"Rock Radio","subtitle":"Live"}),
        ] {
            let view = display_command(&command(body)).unwrap().view;
            let first = state.apply_for_presentation(&view);
            assert_eq!(
                first,
                DisplayApplyDecision {
                    changed: true,
                    render: true
                }
            );
            let revision = state.revision();
            let replay = state.apply_for_presentation(&view);
            assert_eq!(
                replay,
                DisplayApplyDecision {
                    changed: false,
                    render: false
                }
            );
            assert_eq!(state.revision(), revision);
        }
    }

    #[test]
    fn sensor_grid_payload_remains_bounded_for_home_compatibility() {
        let cards: Vec<Value> = (0..=DISPLAY_MAX_ITEMS)
            .map(|i| {
                json!({"entity_id": format!("sensor.item_{i}"), "label": "T",
                "value": 1, "unit": "", "quality": "ok", "freshness": "fresh"})
            })
            .collect();
        let frame = command(json!({
            "name":"display.show_view","view":"sensor_grid","title":"Too many","items":cards
        }));
        assert_eq!(display_command(&frame), Err("invalid_payload"));
        let empty = display_command(&command(json!({
            "name":"display.show_view","view":"sensor_grid","title":"Sensors","items":[]
        })))
        .unwrap();
        assert_eq!(empty.view.name(), "sensor_grid");
    }

    #[test]
    fn display_profile_rejects_other_surfaces_and_views() {
        let mut frame = command(json!({"name":"display.show_view","view":"unknown"}));
        assert_eq!(display_command(&frame), Err("capability_not_supported"));
        frame.payload["target"]["surface_id"] = json!("display.secondary");
        assert_eq!(display_command(&frame), Err("capability_not_supported"));
    }

    #[test]
    fn transport_dispatch_matches_parser_command_names() {
        assert!(is_display_command_name("display.show_view"));
        assert!(is_display_command_name("display.show_text"));
        assert!(!is_display_command_name("display.set_view"));
        assert!(!is_display_command_name("station.play_stream"));
    }
}
