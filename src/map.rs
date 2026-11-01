//! The map widget: a top-down plot of one floor of the stage on a braille
//! canvas, with hit-testing so a mouse click lands on a pad, a chr or a
//! room in world units.
//!
//! x runs across the pane, z runs down it (pd's y is up and is what floors
//! bucket on). The canvas is 2×4 dots per cell, so an 80×24 pane plots at
//! 160×96; labels are printed at cell resolution on top.

use ratatui::buffer::Buffer;
use ratatui::layout::Rect;
use ratatui::style::{Color, Modifier, Style};
use ratatui::symbols::Marker;
use ratatui::text::{Line, Span};
use ratatui::widgets::canvas::{Canvas, Context, Painter, Points, Rectangle, Shape};
use ratatui::widgets::{Block, Borders, Widget};

use crate::floors::Floors;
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

/// How the map decides what is lit.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, clap::ValueEnum)]
pub enum Mode {
    /// Every tile, coloured by height, a y zone in focus (`height.rs`).
    #[default]
    Height,
    /// One floor of `floors.ini` at a time, the first cut.
    Floors,
}

/// View state the app owns and the widget reads.
#[derive(Debug, Clone, Default)]
pub struct MapView {
    pub mode: Mode,
    /// Height mode: the y the zone is centred on, and its half-height.
    pub focus_y: f32,
    pub band: f32,
    pub floor: usize,
    /// Last mouse cell inside the pane, if any.
    pub cursor: Option<(u16, u16)>,
    pub hover: Option<Hit>,
    pub selected: Option<Hit>,
    /// Draw rooms from other floors (height mode: outside the zone)
    /// faintly, for context.
    pub ghosts: bool,
}

pub struct MapWidget<'a> {
    pub stage: &'a Stage,
    pub floors: &'a Floors,
    pub view: &'a MapView,
    pub title: &'a str,
}

/// World-plane bounds the canvas maps onto: (minx, minz, maxx, maxz), padded.
pub fn bounds(stage: &Stage) -> (f32, f32, f32, f32) {
    let (x0, z0, x1, z1) = stage.extent();
    let pad = ((x1 - x0).max(z1 - z0) * 0.04).max(1.0);
    (x0 - pad, z0 - pad, x1 + pad, z1 + pad)
}

/// The inner drawing area of the pane (inside the border).
pub fn inner(area: Rect) -> Rect {
    Block::default().borders(Borders::ALL).inner(area)
}

/// World coordinates (x, z) under a terminal cell, or `None` outside.
pub fn world_at(stage: &Stage, area: Rect, col: u16, row: u16) -> Option<(f32, f32)> {
    let a = inner(area);
    if col < a.x || row < a.y || col >= a.x + a.width || row >= a.y + a.height {
        return None;
    }
    let (x0, z0, x1, z1) = bounds(stage);
    let fx = (col - a.x) as f32 + 0.5;
    let fz = (row - a.y) as f32 + 0.5;
    let x = x0 + fx / a.width as f32 * (x1 - x0);
    let z = z0 + fz / a.height as f32 * (z1 - z0);
    Some((x, z))
}

/// Size of one cell in world units (x across, z down).
fn cell_size(stage: &Stage, area: Rect) -> (f32, f32) {
    let a = inner(area);
    let (x0, z0, x1, z1) = bounds(stage);
    ((x1 - x0) / a.width.max(1) as f32, (z1 - z0) / a.height.max(1) as f32)
}

/// What is at a world point on the current floor: nearest chr or pad
/// within about a cell, else the room containing the point.
pub fn hit(stage: &Stage, floors: &Floors, floor: usize, area: Rect, x: f32, z: f32) -> Option<Hit> {
    let (cw, ch) = cell_size(stage, area);
    let near = |px: f32, pz: f32| ((px - x) / cw).abs() <= 1.0 && ((pz - z) / ch).abs() <= 0.75;
    let on_floor = |y: f32| floors.floor_at(y) == Some(floor);

    let mut best: Option<(f32, Hit)> = None;
    let dist = |px: f32, pz: f32| ((px - x) / cw).powi(2) + ((pz - z) / ch).powi(2);
    for c in stage.chrs.iter().filter(|c| on_floor(c.pos.y) && near(c.pos.x, c.pos.z)) {
        let d = dist(c.pos.x, c.pos.z);
        if best.map_or(true, |(bd, _)| d < bd) {
            best = Some((d, Hit::Chr(c.chrnum)));
        }
    }
    if best.is_none() {
        for p in stage.pads.iter().filter(|p| on_floor(p.pos.y) && near(p.pos.x, p.pos.z)) {
            let d = dist(p.pos.x, p.pos.z);
            if best.map_or(true, |(bd, _)| d < bd) {
                best = Some((d, Hit::Pad(p.id)));
            }
        }
    }
    if let Some((_, h)) = best {
        return Some(h);
    }
    // the room whose drawn tile is under the point: tile membership, not
    // room membership, so a ramp room is hittable where it actually shows
    stage
        .rooms
        .iter()
        .find(|r| {
            r.tiles
                .iter()
                .any(|t| floors.tile_on_floor(r, t.y, floor) && point_in_poly(&t.v, x, z))
        })
        .map(|r| Hit::Room(r.id))
}

fn point_in_poly(v: &[[f32; 2]], x: f32, z: f32) -> bool {
    let mut inside = false;
    let n = v.len();
    let mut j = n.wrapping_sub(1);
    for i in 0..n {
        let (xi, zi) = (v[i][0], v[i][1]);
        let (xj, zj) = (v[j][0], v[j][1]);
        if (zi > z) != (zj > z) && x < (xj - xi) * (z - zi) / (zj - zi) + xi {
            inside = !inside;
        }
        j = i;
    }
    inside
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

impl Widget for MapWidget<'_> {
    fn render(self, area: Rect, buf: &mut Buffer) {
        let stage = self.stage;
        let floors = self.floors;
        let view = self.view;
        let floor = view.floor;
        let (x0, z0, x1, z1) = bounds(stage);
        let floor_name = floors
            .floors
            .get(floor)
            .map(|f| f.name.as_str())
            .unwrap_or("?");

        let title = Line::from(vec![
            Span::raw(format!(" {} ", self.title)),
            Span::styled(
                format!(" {}/{} {} ", floor + 1, floors.floors.len().max(1), floor_name),
                Style::default().fg(Color::Black).bg(Color::Cyan),
            ),
        ]);

        let hover_line = view
            .hover
            .map(|h| describe(stage, h))
            .unwrap_or_default();

        let canvas = Canvas::default()
            .block(
                Block::default()
                    .borders(Borders::ALL)
                    .title(title)
                    .title_bottom(Line::from(Span::styled(
                        format!(" {hover_line} "),
                        Style::default().fg(Color::DarkGray),
                    ))),
            )
            .marker(Marker::Braille)
            .x_bounds([x0 as f64, x1 as f64])
            // canvas y grows upward; negate z so it grows downward on screen
            .y_bounds([-(z1 as f64), -(z0 as f64)])
            .paint(|ctx| paint(ctx, stage, floors, view));
        canvas.render(area, buf);
    }
}

fn paint(ctx: &mut Context<'_>, stage: &Stage, floors: &Floors, view: &MapView) {
    let floor = view.floor;
    let rect = |r: &crate::stage::Room, color: Color| Rectangle {
        x: r.bbmin.x as f64,
        y: -(r.bbmax.z as f64),
        width: (r.bbmax.x - r.bbmin.x) as f64,
        height: (r.bbmax.z - r.bbmin.z) as f64,
        color,
    };

    // ghosts first, so live rooms draw over them
    if view.ghosts {
        for r in stage.rooms.iter().filter(|r| !floors.on_floor(r, floor)) {
            ctx.draw(&rect(r, Color::Rgb(42, 42, 48)));
        }
    }
    ctx.layer();
    // the floor itself: every tile on this floor, filled
    for r in &stage.rooms {
        let straddles = floors.floors_of(r).len() > 1;
        let selected = view.selected == Some(Hit::Room(r.id));
        let hovered = view.hover == Some(Hit::Room(r.id));
        let color = if selected {
            Color::White
        } else if hovered {
            Color::Rgb(170, 170, 170)
        } else if straddles {
            Color::Rgb(120, 70, 140)
        } else {
            Color::Rgb(90, 90, 100)
        };
        for t in r.tiles.iter().filter(|t| floors.tile_on_floor(r, t.y, floor)) {
            ctx.draw(&FilledPoly { v: &t.v, color });
        }
    }
    ctx.layer();
    let on_floor = |y: f32| floors.floor_at(y) == Some(floor);
    let pads: Vec<(f64, f64)> = stage
        .pads
        .iter()
        .filter(|p| on_floor(p.pos.y))
        .map(|p| (p.pos.x as f64, -(p.pos.z as f64)))
        .collect();
    ctx.draw(&Points {
        coords: &pads,
        color: Color::Rgb(150, 140, 90),
    });
    ctx.layer();
    // labels: the hovered or selected pad by number, chrs by glyph + name
    for p in stage.pads.iter().filter(|p| on_floor(p.pos.y)) {
        let sel = view.selected == Some(Hit::Pad(p.id));
        let hov = view.hover == Some(Hit::Pad(p.id));
        if !(sel || hov) {
            continue;
        }
        let style = if sel {
            Style::default().fg(Color::Black).bg(Color::Yellow)
        } else {
            Style::default().fg(Color::Yellow)
        };
        ctx.print(
            p.pos.x as f64,
            -(p.pos.z as f64),
            Line::from(Span::styled(format!("pad {:02x}", p.id), style)),
        );
    }
    for c in stage.chrs.iter().filter(|c| on_floor(c.pos.y)) {
        let sel = view.selected == Some(Hit::Chr(c.chrnum));
        let hov = view.hover == Some(Hit::Chr(c.chrnum));
        let mut style = side_style(c.side);
        if sel {
            style = style.add_modifier(Modifier::REVERSED);
        } else if hov {
            style = style.add_modifier(Modifier::UNDERLINED);
        }
        let text = if sel || hov {
            format!("{}{}", chr_glyph(c), c.name)
        } else {
            chr_glyph(c).to_string()
        };
        ctx.print(
            c.pos.x as f64,
            -(c.pos.z as f64),
            Line::from(Span::styled(text, style)),
        );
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
                    "chr 0x{:02x} {}  {}  room 0x{:02x}",
                    c.chrnum,
                    c.name,
                    c.act.label(),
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

/// A filled polygon in world units, rasterised on the braille dot grid
/// with a scanline fill. Tiles are small, so the per-tile cost is a few
/// dozen dots at most.
struct FilledPoly<'a> {
    v: &'a [[f32; 2]],
    color: Color,
}

impl Shape for FilledPoly<'_> {
    fn draw(&self, painter: &mut Painter<'_, '_>) {
        let mut pts: Vec<(f64, f64)> = Vec::with_capacity(self.v.len());
        for [x, z] in self.v {
            // (x, -z) in canvas space, converted to dot space by the painter
            match painter.get_point(*x as f64, -(*z as f64)) {
                Some((px, py)) => pts.push((px as f64, py as f64)),
                None => return, // off the canvas; skip the whole tile
            }
        }
        if pts.len() < 3 {
            return;
        }
        let y0 = pts.iter().map(|p| p.1).fold(f64::MAX, f64::min).floor() as i64;
        let y1 = pts.iter().map(|p| p.1).fold(f64::MIN, f64::max).ceil() as i64;
        let mut xs: Vec<f64> = Vec::new();
        for y in y0..=y1 {
            let sy = y as f64 + 0.5;
            xs.clear();
            for i in 0..pts.len() {
                let (ax, ay) = pts[i];
                let (bx, by) = pts[(i + 1) % pts.len()];
                if (ay <= sy) != (by <= sy) {
                    let t = (sy - ay) / (by - ay);
                    xs.push(ax + t * (bx - ax));
                }
            }
            if xs.is_empty() {
                // thin tile between dot rows: paint its vertices so it still shows
                if y == y0 {
                    for p in &pts {
                        painter.paint(p.0 as usize, p.1 as usize, self.color);
                    }
                }
                continue;
            }
            xs.sort_by(|a, b| a.partial_cmp(b).unwrap());
            for pair in xs.chunks(2) {
                if pair.len() < 2 {
                    break;
                }
                let (xa, xb) = (pair[0].round() as i64, pair[1].round() as i64);
                for x in xa..=xb {
                    if x >= 0 && y >= 0 {
                        painter.paint(x as usize, y as usize, self.color);
                    }
                }
            }
        }
    }
}
