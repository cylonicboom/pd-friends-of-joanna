//! Height as colour: the map with no floors.
//!
//! Every tile on the stage is drawn at once. Its height picks a hue off one
//! ramp that runs the whole stage (low is blue, high is pink), and how far
//! it sits from the *focus* — a y zone the view is centred on — picks how
//! bright it is. Nothing is filtered out by a bucket; the zone only decides
//! what is lit.
//!
//! Where tiles stack (a corridor over a corridor, a ramp under a walkway)
//! one terminal cell holds more than one *layer*. The layer nearest the
//! focus is drawn as the braille dots; every other layer in that cell is
//! mixed into the cell's background. So a cell with a tint behind its dots
//! is a cell with something else above or below it, and the tint's hue
//! says how far up or down.
//!
//! [`Raster`] is the per-cell layer stack, built once per pane size; the
//! focus can move every frame without rebuilding it.

use ratatui::buffer::Buffer;
use ratatui::layout::Rect;
use ratatui::style::{Color, Modifier, Style};
use ratatui::text::{Line, Span};
use ratatui::widgets::{Block, Borders, Widget};

use crate::map::{bounds, chr_glyph, describe, inner, side_style, Hit, MapView};
use crate::stage::{Act, Side, Stage};

/// Two samples in one cell more than this far apart in y are different
/// layers. A PD storey is a few hundred units; a ramp moves a few tens per
/// cell at the zooms the pane runs at.
pub const LAYER_GAP: f32 = 100.0;

/// Default half-height of the focus zone.
pub const BAND: f32 = 150.0;

/// One thing at one height inside one cell.
#[derive(Debug, Clone, PartialEq)]
pub struct Layer {
    pub y: f32,
    /// Braille dot bits covered by this layer.
    pub mask: u8,
    /// The room with the most dots in this layer.
    pub room: u16,
    /// The middle of this layer's dots, in world x/z: a point that is on
    /// the floor, where the cell's own centre may not be.
    pub x: f32,
    pub z: f32,
}

#[derive(Debug, Clone)]
pub struct Raster {
    /// The inner pane area this was built for.
    pub area: Rect,
    /// Row-major, `area.width * area.height`, each sorted low to high.
    pub cells: Vec<Vec<Layer>>,
    /// The height range the colour ramp spans (robust: 1st–99th percentile
    /// of tile heights, so a few stray high tiles do not squash the rest).
    pub ylo: f32,
    pub yhi: f32,
}

/// Braille dot bit for a dot at (dx 0..2, dy 0..4) within a cell.
fn bit(dx: usize, dy: usize) -> u8 {
    const BITS: [[u8; 4]; 2] = [[0x01, 0x02, 0x04, 0x40], [0x08, 0x10, 0x20, 0x80]];
    BITS[dx][dy]
}

impl Raster {
    pub fn build(stage: &Stage, pane: Rect) -> Raster {
        let a = inner(pane);
        let (w, h) = (a.width as usize, a.height as usize);
        let (dw, dh) = (w * 2, h * 4);
        let (x0, z0, x1, z1) = bounds(stage);
        let to_dot = |x: f32, z: f32| {
            (
                (x - x0) / (x1 - x0) * dw as f32,
                (z - z0) / (z1 - z0) * dh as f32,
            )
        };
        // samples per cell: (y, bit, room, world x, world z)
        let mut samples: Vec<Vec<Sample>> = vec![Vec::new(); w * h];
        let mut put = |dx: i64, dy: i64, y: f32, room: u16| {
            if dx < 0 || dy < 0 || dx as usize >= dw || dy as usize >= dh {
                return;
            }
            let (dx, dy) = (dx as usize, dy as usize);
            let wx = x0 + (dx as f32 + 0.5) / dw as f32 * (x1 - x0);
            let wz = z0 + (dy as f32 + 0.5) / dh as f32 * (z1 - z0);
            samples[(dy / 4) * w + dx / 2].push((y, bit(dx % 2, dy % 4), room, wx, wz));
        };
        let mut ys: Vec<f32> = Vec::new();
        for r in &stage.rooms {
            for t in &r.tiles {
                ys.push(t.y);
                let pts: Vec<(f32, f32)> = t.v.iter().map(|[x, z]| to_dot(*x, *z)).collect();
                if pts.len() < 3 {
                    continue;
                }
                scanline(&pts, |dx, dy| put(dx, dy, t.y, r.id));
            }
        }
        let cells = samples.into_iter().map(layers_of).collect();
        ys.sort_by(|a, b| a.partial_cmp(b).unwrap());
        let pick = |q: f32| {
            ys.get(((ys.len() as f32 - 1.0) * q).round() as usize)
                .copied()
        };
        let ylo = pick(0.01).unwrap_or(0.0);
        let yhi = pick(0.99).unwrap_or(1.0).max(ylo + 1.0);
        Raster {
            area: a,
            cells,
            ylo,
            yhi,
        }
    }

    /// The layer stack under a terminal cell, low to high.
    pub fn at(&self, col: u16, row: u16) -> &[Layer] {
        let a = self.area;
        if col < a.x || row < a.y || col >= a.x + a.width || row >= a.y + a.height {
            return &[];
        }
        let i = (row - a.y) as usize * a.width as usize + (col - a.x) as usize;
        &self.cells[i]
    }

    /// The colour of a height, at full brightness.
    pub fn hue(&self, y: f32) -> (f32, f32, f32) {
        ramp(((y - self.ylo) / (self.yhi - self.ylo)).clamp(0.0, 1.0))
    }
}

/// Rows inside a bordered pane.
pub fn inner_h(area: Rect) -> u16 {
    inner(area).height
}

type Sample = (f32, u8, u16, f32, f32);

/// Group one cell's samples into layers by height.
fn layers_of(mut s: Vec<Sample>) -> Vec<Layer> {
    if s.is_empty() {
        return Vec::new();
    }
    s.sort_by(|a, b| a.0.partial_cmp(&b.0).unwrap());
    let mut out = Vec::new();
    let mut start = 0;
    for i in 1..=s.len() {
        if i == s.len() || s[i].0 - s[i - 1].0 > LAYER_GAP {
            let group = &s[start..i];
            let y = group.iter().map(|g| g.0).sum::<f32>() / group.len() as f32;
            let mask = group.iter().fold(0u8, |m, g| m | g.1);
            // most frequent room in the group
            let mut counts: Vec<(u16, usize)> = Vec::new();
            for g in group {
                match counts.iter_mut().find(|c| c.0 == g.2) {
                    Some(c) => c.1 += 1,
                    None => counts.push((g.2, 1)),
                }
            }
            let room = counts.iter().max_by_key(|c| c.1).map(|c| c.0).unwrap_or(0);
            let n = group.len() as f32;
            let x = group.iter().map(|g| g.3).sum::<f32>() / n;
            let z = group.iter().map(|g| g.4).sum::<f32>() / n;
            out.push(Layer {
                y,
                mask,
                room,
                x,
                z,
            });
            start = i;
        }
    }
    out
}

/// Scanline fill of a polygon in dot space; tiny polygons that fall between
/// dot rows still paint their vertices so thin tiles show.
fn scanline(pts: &[(f32, f32)], mut paint: impl FnMut(i64, i64)) {
    let y0 = pts.iter().map(|p| p.1).fold(f32::MAX, f32::min).floor() as i64;
    let y1 = pts.iter().map(|p| p.1).fold(f32::MIN, f32::max).ceil() as i64;
    let mut any = false;
    let mut xs: Vec<f32> = Vec::new();
    for y in y0..=y1 {
        let sy = y as f32 + 0.5;
        xs.clear();
        for i in 0..pts.len() {
            let (ax, ay) = pts[i];
            let (bx, by) = pts[(i + 1) % pts.len()];
            if (ay <= sy) != (by <= sy) {
                xs.push(ax + (sy - ay) / (by - ay) * (bx - ax));
            }
        }
        xs.sort_by(|a, b| a.partial_cmp(b).unwrap());
        for pair in xs.chunks(2) {
            if pair.len() == 2 {
                for x in pair[0].round() as i64..=pair[1].round() as i64 {
                    paint(x, y);
                    any = true;
                }
            }
        }
    }
    if !any {
        for p in pts {
            paint(p.0 as i64, p.1 as i64);
        }
    }
}

/// Low to high: blue, cyan, green, yellow, orange, pink. Picked so that
/// neighbouring storeys land on clearly different hues on a dark terminal.
pub fn ramp(t: f32) -> (f32, f32, f32) {
    const STOPS: [(f32, f32, f32); 6] = [
        (70.0, 100.0, 230.0),
        (40.0, 190.0, 210.0),
        (100.0, 205.0, 90.0),
        (235.0, 205.0, 60.0),
        (245.0, 135.0, 50.0),
        (235.0, 85.0, 170.0),
    ];
    let f = t * (STOPS.len() - 1) as f32;
    let i = (f.floor() as usize).min(STOPS.len() - 2);
    let u = f - i as f32;
    let (a, b) = (STOPS[i], STOPS[i + 1]);
    (
        a.0 + (b.0 - a.0) * u,
        a.1 + (b.1 - a.1) * u,
        a.2 + (b.2 - a.2) * u,
    )
}

fn rgb(c: (f32, f32, f32)) -> Color {
    Color::Rgb(
        c.0.clamp(0.0, 255.0) as u8,
        c.1.clamp(0.0, 255.0) as u8,
        c.2.clamp(0.0, 255.0) as u8,
    )
}

fn scale(c: (f32, f32, f32), k: f32) -> (f32, f32, f32) {
    (c.0 * k, c.1 * k, c.2 * k)
}

fn lighten(c: (f32, f32, f32), k: f32) -> (f32, f32, f32) {
    (
        c.0 + (255.0 - c.0) * k,
        c.1 + (255.0 - c.1) * k,
        c.2 + (255.0 - c.2) * k,
    )
}

/// Brightness for something `d` units from the focus: full inside the
/// zone, falling off over two and a half zone-heights, never quite to black.
pub fn shade(d: f32, band: f32) -> f32 {
    if d <= band {
        1.0
    } else {
        (1.0 - (d - band) / (band * 2.5)).max(0.2)
    }
}

impl MapView {
    pub fn in_band(&self, y: f32) -> bool {
        (y - self.focus_y).abs() <= self.band
    }

    /// The layer of a stack the view is showing: the one nearest the focus.
    pub fn primary<'a>(&self, stack: &'a [Layer]) -> Option<&'a Layer> {
        stack.iter().min_by(|a, b| {
            (a.y - self.focus_y)
                .abs()
                .partial_cmp(&(b.y - self.focus_y).abs())
                .unwrap()
        })
    }

    /// The next layer of a stack below (`down`) or above the focus,
    /// wrapping round. What re-clicking a spot and Tab step through.
    pub fn step<'a>(&self, stack: &'a [Layer], down: bool) -> Option<&'a Layer> {
        let cur = self.primary(stack)?;
        let i = stack.iter().position(|l| l == cur)?;
        let n = stack.len();
        let j = if down { (i + n - 1) % n } else { (i + 1) % n };
        stack.get(j)
    }
}

/// What is under a cell in height mode: the nearest chr (lit ones win),
/// then the nearest lit pad, then the room of the layer being shown.
pub fn hit(stage: &Stage, raster: &Raster, view: &MapView, col: u16, row: u16) -> Option<Hit> {
    let a = raster.area;
    let (x0, z0, x1, z1) = bounds(stage);
    let to_cell = |x: f32, z: f32| {
        (
            a.x as f32 + (x - x0) / (x1 - x0) * a.width as f32,
            a.y as f32 + (z - z0) / (z1 - z0) * a.height as f32,
        )
    };
    let (cx, cy) = (col as f32 + 0.5, row as f32 + 0.5);
    let near = |x: f32, z: f32| {
        let (px, py) = to_cell(x, z);
        let (dx, dy) = (px - cx, py - cy);
        (dx.abs() <= 1.0 && dy.abs() <= 0.75).then_some(dx * dx + dy * dy)
    };
    let visible = |y: f32| view.ghosts || view.in_band(y);

    let chr = stage
        .chrs
        .iter()
        .filter(|c| visible(c.pos.y))
        .filter_map(|c| {
            near(c.pos.x, c.pos.z).map(|d| (d + if view.in_band(c.pos.y) { 0.0 } else { 4.0 }, c))
        })
        .min_by(|a, b| a.0.partial_cmp(&b.0).unwrap());
    if let Some((_, c)) = chr {
        return Some(Hit::Chr(c.chrnum));
    }
    let pad = stage
        .pads
        .iter()
        .filter(|p| view.in_band(p.pos.y))
        .filter_map(|p| near(p.pos.x, p.pos.z).map(|d| (d, p)))
        .min_by(|a, b| a.0.partial_cmp(&b.0).unwrap());
    if let Some((_, p)) = pad {
        return Some(Hit::Pad(p.id));
    }
    let stack = raster.at(col, row);
    view.primary(stack)
        .filter(|l| visible(l.y))
        .map(|l| Hit::Room(l.room))
}

/// Where a click on the floor lands, in world units: the middle of the dots
/// of the layer the cell is showing, at that layer's height. What a right-click
/// on a room sends, so a teleport or a goto lands where you clicked rather
/// than at the room's centre (which for a tall room is nowhere near).
pub fn floor_point(
    stage: &Stage,
    raster: &Raster,
    view: &MapView,
    col: u16,
    row: u16,
) -> Option<(f32, f32, f32)> {
    let a = raster.area;
    if col < a.x || row < a.y || col >= a.x + a.width || row >= a.y + a.height {
        return None;
    }
    let _ = stage;
    let layer = view.primary(raster.at(col, row))?;
    Some((layer.x, layer.y, layer.z))
}

/// The y of a hit, for centring the focus on it.
pub fn y_of(
    stage: &Stage,
    raster: &Raster,
    view: &MapView,
    h: Hit,
    col: u16,
    row: u16,
) -> Option<f32> {
    match h {
        Hit::Chr(n) => stage.chrs.iter().find(|c| c.chrnum == n).map(|c| c.pos.y),
        Hit::Pad(id) => stage.pads.iter().find(|p| p.id == id).map(|p| p.pos.y),
        Hit::Room(_) => view.primary(raster.at(col, row)).map(|l| l.y),
    }
}

pub struct HeightMap<'a> {
    pub stage: &'a Stage,
    pub raster: &'a Raster,
    pub view: &'a MapView,
    pub title: &'a str,
}

impl Widget for HeightMap<'_> {
    fn render(self, area: Rect, buf: &mut Buffer) {
        let (stage, raster, view) = (self.stage, self.raster, self.view);
        let zone = rgb(raster.hue(view.focus_y));
        let title = Line::from(vec![
            Span::raw(format!(" {} ", self.title)),
            Span::styled(
                format!(" y {:.0} ±{:.0} ", view.focus_y, view.band),
                Style::default().fg(Color::Black).bg(zone),
            ),
        ]);
        let hover_line = view.hover.map(|h| describe(stage, h)).unwrap_or_default();
        Block::default()
            .borders(Borders::ALL)
            .title(title)
            .title_bottom(Line::from(Span::styled(
                format!(" {hover_line} "),
                Style::default().fg(Color::DarkGray),
            )))
            .render(area, buf);

        let a = raster.area;
        let sel_room = match view.selected {
            Some(Hit::Room(r)) => Some(r),
            _ => None,
        };
        let hov_room = match view.hover {
            Some(Hit::Room(r)) => Some(r),
            _ => None,
        };
        // the tiles
        for row in a.y..a.y + a.height {
            for col in a.x..a.x + a.width {
                let stack = raster.at(col, row);
                let Some(p) = view.primary(stack) else {
                    continue;
                };
                let d = (p.y - view.focus_y).abs();
                if !view.ghosts && d > view.band {
                    continue;
                }
                let mut fg = scale(raster.hue(p.y), shade(d, view.band));
                if sel_room == Some(p.room) {
                    fg = lighten(fg, 0.7);
                } else if hov_room == Some(p.room) {
                    fg = lighten(fg, 0.35);
                }
                let others: Vec<&Layer> = stack
                    .iter()
                    .filter(|l| *l != p && (view.ghosts || view.in_band(l.y)))
                    .collect();
                let cell = &mut buf[(col, row)];
                cell.set_symbol(&char::from_u32(0x2800 + p.mask as u32).unwrap().to_string());
                cell.set_fg(rgb(fg));
                if !others.is_empty() {
                    // every other layer here, mixed, behind the dots
                    // each at its own distance from the zone, under half of
                    // what the dots get, so the dots always read as in front
                    let n = others.len() as f32;
                    let mix = others.iter().fold((0.0, 0.0, 0.0), |acc, l| {
                        let k = 0.45 * shade((l.y - view.focus_y).abs(), view.band) / n;
                        let c = raster.hue(l.y);
                        (acc.0 + c.0 * k, acc.1 + c.1 * k, acc.2 + c.2 * k)
                    });
                    cell.set_bg(rgb(mix));
                }
            }
        }
        // pads in the zone, as a single bright dot over whatever is there
        let (x0, z0, x1, z1) = bounds(stage);
        let place = |x: f32, z: f32| -> Option<(u16, u16, usize, usize)> {
            let fx = (x - x0) / (x1 - x0) * a.width as f32;
            let fz = (z - z0) / (z1 - z0) * a.height as f32;
            if fx < 0.0 || fz < 0.0 || fx >= a.width as f32 || fz >= a.height as f32 {
                return None;
            }
            let dx = ((fx.fract()) * 2.0) as usize;
            let dy = ((fz.fract()) * 4.0) as usize;
            Some((a.x + fx as u16, a.y + fz as u16, dx.min(1), dy.min(3)))
        };
        let mut labels: Vec<(u16, u16, String, Style)> = Vec::new();
        for p in stage.pads.iter().filter(|p| view.in_band(p.pos.y)) {
            let Some((col, row, dx, dy)) = place(p.pos.x, p.pos.z) else {
                continue;
            };
            let sel = view.selected == Some(Hit::Pad(p.id));
            let hov = view.hover == Some(Hit::Pad(p.id));
            if sel || hov {
                let style = if sel {
                    Style::default().fg(Color::Black).bg(Color::Yellow)
                } else {
                    Style::default().fg(Color::Yellow)
                };
                labels.push((col, row, format!("pad {:02x}", p.id), style));
                continue;
            }
            // the pad's dot joins the tile's, and the cell brightens a little:
            // 1384 pads on A51 would bury the floor if each took a cell over
            let cell = &mut buf[(col, row)];
            let mask = cell
                .symbol()
                .chars()
                .next()
                .map(|ch| ch as u32)
                .filter(|&u| (0x2800..=0x28ff).contains(&u))
                .map_or(0, |u| (u - 0x2800) as u8);
            let fg = match cell.fg {
                Color::Rgb(r, g, b) => lighten((r as f32, g as f32, b as f32), 0.25),
                _ => (200.0, 190.0, 150.0),
            };
            cell.set_symbol(
                &char::from_u32(0x2800 + (mask | bit(dx, dy)) as u32)
                    .unwrap()
                    .to_string(),
            );
            cell.set_fg(rgb(fg));
        }
        // labels after every dot, so a later pad cannot eat a letter
        for (col, row, text, style) in labels {
            let room_right = (a.x + a.width).saturating_sub(col) as usize;
            buf.set_string(
                col,
                row,
                text.chars().take(room_right).collect::<String>(),
                style,
            );
        }
        // chrs: all of them, dimmed and marked ▴/▾ when out of the zone
        for c in &stage.chrs {
            let d = c.pos.y - view.focus_y;
            let lit = d.abs() <= view.band;
            if !lit && !view.ghosts {
                continue;
            }
            let Some((col, row, _, _)) = place(c.pos.x, c.pos.z) else {
                continue;
            };
            let sel = view.selected == Some(Hit::Chr(c.chrnum));
            let hov = view.hover == Some(Hit::Chr(c.chrnum));
            let mut style = side_style(c.side);
            if !lit {
                style = style
                    .remove_modifier(Modifier::BOLD)
                    .add_modifier(Modifier::DIM);
            }
            if sel {
                style = style.add_modifier(Modifier::REVERSED);
            } else if hov {
                style = style.add_modifier(Modifier::UNDERLINED);
            }
            let mut text = chr_glyph(c).to_string();
            if !lit && c.act != Act::Dead {
                text.push(if d > 0.0 { '▴' } else { '▾' });
            }
            if sel || hov {
                text.push_str(&c.name);
            }
            let room_right = (a.x + a.width).saturating_sub(col) as usize;
            let text: String = text.chars().take(room_right).collect();
            buf.set_string(col, row, text, style.bg(buf[(col, row)].bg));
        }
    }
}

/// The elevator: a vertical strip of the whole stage's height range in
/// ramp colours, the focus zone lit, the stack under the cursor (or the
/// selection) marked at its heights. Clicking a row centres the zone there.
pub struct Elevator<'a> {
    pub stage: &'a Stage,
    pub raster: &'a Raster,
    pub view: &'a MapView,
    /// The layer stack being inspected (under the cursor, else the last click).
    pub stack: &'a [Layer],
}

impl Elevator<'_> {
    /// The y range the strip spans: the ramp, stretched to take in the focus.
    pub fn span(raster: &Raster, view: &MapView) -> (f32, f32) {
        (raster.ylo.min(view.focus_y), raster.yhi.max(view.focus_y))
    }

    /// The y a row of the strip stands for (top row is highest).
    pub fn y_at(raster: &Raster, view: &MapView, area: Rect, row: u16) -> Option<f32> {
        let a = inner(area);
        if row < a.y || row >= a.y + a.height || a.height == 0 {
            return None;
        }
        let (lo, hi) = Self::span(raster, view);
        let t = (row - a.y) as f32 + 0.5;
        Some(hi - t / a.height as f32 * (hi - lo))
    }

    fn row_of(raster: &Raster, view: &MapView, a: Rect, y: f32) -> u16 {
        let (lo, hi) = Self::span(raster, view);
        let t = ((hi - y) / (hi - lo) * a.height as f32).floor();
        a.y + (t.max(0.0) as u16).min(a.height.saturating_sub(1))
    }
}

impl Widget for Elevator<'_> {
    fn render(self, area: Rect, buf: &mut Buffer) {
        let (raster, view) = (self.raster, self.view);
        Block::default()
            .borders(Borders::ALL)
            .title(" height ")
            .title_bottom(Line::from(Span::styled(
                " click a row to go there ",
                Style::default().fg(Color::DarkGray),
            )))
            .render(area, buf);
        let a = inner(area);
        if a.height == 0 || a.width < 12 {
            return;
        }
        let focus_row = Self::row_of(raster, view, a, view.focus_y);
        for row in a.y..a.y + a.height {
            let Some(y) = Self::y_at(raster, view, area, row) else {
                continue;
            };
            let d = (y - view.focus_y).abs();
            let lit = d <= view.band;
            let col = rgb(scale(raster.hue(y), shade(d, view.band)));
            // y label every third row and on the focus row
            let label = if row == focus_row {
                format!("{:>6.0}", view.focus_y)
            } else if (row - a.y).is_multiple_of(3) && row.abs_diff(focus_row) > 1 {
                format!("{:>6.0}", y)
            } else {
                String::new()
            };
            let lstyle = if row == focus_row {
                Style::default()
                    .fg(Color::White)
                    .add_modifier(Modifier::BOLD)
            } else {
                Style::default().fg(Color::DarkGray)
            };
            buf.set_string(a.x, row, format!("{label:>6}"), lstyle);
            buf.set_string(
                a.x + 6,
                row,
                if lit { "▐" } else { " " },
                Style::default().fg(Color::White),
            );
            buf.set_string(a.x + 7, row, "████", Style::default().fg(col));
            buf.set_string(
                a.x + 11,
                row,
                if lit { "▌" } else { " " },
                Style::default().fg(Color::White),
            );
        }
        // the stack, marked at each layer's height
        let primary = view.primary(self.stack);
        for l in self.stack {
            let row = Self::row_of(raster, view, a, l.y);
            let is_p = Some(l) == primary;
            let style = if is_p {
                Style::default().fg(Color::Black).bg(rgb(raster.hue(l.y)))
            } else {
                Style::default().fg(rgb(raster.hue(l.y)))
            };
            let text = format!(
                "{}room {:02x} {:.0}",
                if is_p { "▶" } else { "◦" },
                l.room,
                l.y
            );
            let w = a.width.saturating_sub(13) as usize;
            buf.set_string(
                a.x + 13,
                row,
                text.chars().take(w).collect::<String>(),
                style,
            );
        }
        // me, wherever I am
        if let Some(me) = self.stage.chrs.iter().find(|c| c.side == Side::Me) {
            let row = Self::row_of(raster, view, a, me.pos.y);
            buf.set_string(
                a.x + 8,
                row,
                "@",
                side_style(Side::Me).bg(buf[(a.x + 8, row)].fg),
            );
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::stage::fake_stage;

    fn view(focus_y: f32) -> MapView {
        MapView {
            focus_y,
            band: BAND,
            ghosts: true,
            ..Default::default()
        }
    }

    #[test]
    fn stacked_rooms_make_two_layers_and_the_focus_picks_one() {
        let st = fake_stage();
        let r = Raster::build(&st, Rect::new(0, 0, 60, 30));
        // the lobby (y 0) sits under the offices (y 300): a cell over both
        let stack = r.at(3, 3);
        assert_eq!(stack.len(), 2, "{stack:?}");
        assert_eq!(view(0.0).primary(stack).unwrap().room, 0x01);
        assert_eq!(view(320.0).primary(stack).unwrap().room, 0x07);
    }

    #[test]
    fn stepping_wraps_through_the_stack() {
        let st = fake_stage();
        let r = Raster::build(&st, Rect::new(0, 0, 60, 30));
        let stack = r.at(3, 3);
        let v = view(300.0);
        let down = v.step(stack, true).unwrap();
        assert_eq!(down.room, 0x01);
        let v = view(down.y);
        assert_eq!(v.step(stack, true).unwrap().room, 0x07, "wraps to the top");
    }

    #[test]
    fn ramp_ends_are_blue_and_pink() {
        let (r, _, b) = ramp(0.0);
        assert!(b > r);
        let (r, g, _) = ramp(1.0);
        assert!(r > g);
    }
}
