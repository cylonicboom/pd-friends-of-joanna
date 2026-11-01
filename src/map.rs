//! What the map's pieces share: the hit type, the view state, the pane's
//! world mapping, and how chrs are drawn. The map itself is `height.rs`.
//!
//! x runs across the pane, z runs down it; pd's y is up and is shown as
//! colour. The pane is 2×4 braille dots per cell.

use ratatui::layout::Rect;
use ratatui::style::{Color, Modifier, Style};
use ratatui::widgets::{Block, Borders};

use crate::stage::{Act, Chr, Side, Stage};

/// What the cursor is over, or what got clicked.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Hit {
    Pad(u16),
    Chr(u16),
    Room(u16),
}

impl Hit {
    /// The anchor spelling the bar and the console verbs share.
    pub fn anchor(&self) -> String {
        match self {
            Hit::Pad(id) => format!("pad 0x{id:02x}"),
            Hit::Chr(id) => format!("chr 0x{id:02x}"),
            Hit::Room(id) => format!("room 0x{id:02x}"),
        }
    }
}

/// View state the app owns and the widgets read.
#[derive(Debug, Clone, Default)]
pub struct MapView {
    /// The y the zone is centred on, and its half-height.
    pub focus_y: f32,
    pub band: f32,
    /// Last mouse cell inside the pane, if any.
    pub cursor: Option<(u16, u16)>,
    pub hover: Option<Hit>,
    pub selected: Option<Hit>,
    /// Draw what is outside the zone, dimmed, for context.
    pub ghosts: bool,
}

/// World-plane bounds the pane maps onto: (minx, minz, maxx, maxz), padded.
pub fn bounds(stage: &Stage) -> (f32, f32, f32, f32) {
    let (x0, z0, x1, z1) = stage.extent();
    let pad = ((x1 - x0).max(z1 - z0) * 0.04).max(1.0);
    (x0 - pad, z0 - pad, x1 + pad, z1 + pad)
}

/// The inner drawing area of a bordered pane.
pub fn inner(area: Rect) -> Rect {
    Block::default().borders(Borders::ALL).inner(area)
}

/// Whether a terminal cell is inside the map's drawing area.
pub fn on_map(area: Rect, col: u16, row: u16) -> bool {
    let a = inner(area);
    col >= a.x && row >= a.y && col < a.x + a.width && row < a.y + a.height
}

pub fn side_style(side: Side) -> Style {
    match side {
        Side::Me => Style::default().fg(Color::Cyan).add_modifier(Modifier::BOLD),
        Side::Mine => Style::default().fg(Color::Green).add_modifier(Modifier::BOLD),
        Side::Friend => Style::default().fg(Color::Blue),
        Side::Hostile => Style::default().fg(Color::Red),
        Side::Neutral => Style::default().fg(Color::Yellow),
    }
}

pub fn chr_glyph(c: &Chr) -> &'static str {
    match (c.side, &c.act) {
        (_, Act::Dead) => "x",
        (Side::Me, _) => "@",
        (Side::Mine, _) => "●",
        (Side::Friend, _) => "○",
        (Side::Hostile, _) => "▲",
        (Side::Neutral, _) => "·",
    }
}

pub fn describe(stage: &Stage, h: Hit) -> String {
    match h {
        Hit::Pad(id) => stage
            .pads
            .iter()
            .find(|p| p.id == id)
            .map(|p| {
                format!(
                    "pad 0x{:02x}  ({:.0}, {:.0}, {:.0})  room 0x{:02x}",
                    p.id, p.pos.x, p.pos.y, p.pos.z, p.room
                )
            })
            .unwrap_or_default(),
        Hit::Chr(id) => stage
            .chrs
            .iter()
            .find(|c| c.chrnum == id)
            .map(|c| {
                format!(
                    "chr 0x{:02x} {}  {}{}  room 0x{:02x}",
                    c.chrnum,
                    c.name,
                    c.act.label(),
                    match c.order {
                        Some('o') => ", under orders",
                        Some('w') => ", holding",
                        _ => "",
                    },
                    c.room
                )
            })
            .unwrap_or_default(),
        Hit::Room(id) => stage
            .room(id)
            .map(|r| {
                format!(
                    "room 0x{:02x}  y {:.0}..{:.0}",
                    r.id, r.bbmin.y, r.bbmax.y
                )
            })
            .unwrap_or_default(),
    }
}
