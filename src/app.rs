//! The app: state, layout, input. One binary, decks chosen by role; today
//! only the map pane, the floors pane and the line log exist, and they are
//! the same on every deck.

use std::path::PathBuf;

use crossterm::event::{Event, KeyCode, KeyEvent, KeyModifiers, MouseButton, MouseEvent, MouseEventKind};
use ratatui::buffer::Buffer;
use ratatui::layout::{Constraint, Direction, Layout, Rect};
use ratatui::style::{Color, Modifier, Style};
use ratatui::text::{Line, Span};
use ratatui::widgets::{Block, Borders, List, ListItem, Paragraph, Widget, Wrap};
use ratatui::Frame;

use crate::floors::Floors;
use crate::height::{self, Elevator, HeightMap, Raster, BAND};
use crate::map::{self, chr_glyph, describe, side_style, Hit, MapView, MapWidget, Mode};
use crate::stage::{Side, Stage};

#[derive(Debug, Clone, Copy, PartialEq, Eq, clap::ValueEnum)]
pub enum Deck {
    Gameplay,
    Dev,
    Admin,
}

impl Deck {
    pub fn title(self) -> &'static str {
        match self {
            Deck::Gameplay => "fojo",
            Deck::Dev => "fojo dev",
            Deck::Admin => "fojo admin",
        }
    }
}

/// Where a console line goes. The intercom when pd is there, the log
/// alone when it is not: the TUI must stay useful with no pd behind it.
pub trait Sink {
    fn send(&mut self, line: &str) -> Result<String, String>;
}

pub struct DryRun;

impl Sink for DryRun {
    fn send(&mut self, _line: &str) -> Result<String, String> {
        Err("no pd".into())
    }
}

pub const NUDGE: f32 = 25.0;
/// Mouse wheel moves the focus this far.
pub const SCRUB: f32 = 50.0;

pub struct App {
    pub deck: Deck,
    pub stage: Stage,
    pub floors: Floors,
    pub view: MapView,
    pub log: Vec<Line<'static>>,
    pub floors_ini: PathBuf,
    pub map_area: Rect,
    pub strip_area: Rect,
    /// Height mode's per-cell layer stacks, rebuilt when the pane resizes.
    pub raster: Option<Raster>,
    /// The cell last left-clicked: clicking it again steps down its stack,
    /// and the elevator shows its stack when the mouse is elsewhere.
    pub last_click: Option<(u16, u16)>,
    pub quit: bool,
    pub sink: Box<dyn Sink>,
}

impl App {
    pub fn new(deck: Deck, stage: Stage, floors: Floors, floors_ini: PathBuf, sink: Box<dyn Sink>) -> App {
        // start the zone on me, else halfway up the stage
        let focus_y = stage
            .chrs
            .iter()
            .find(|c| c.side == Side::Me)
            .map(|c| c.pos.y)
            .unwrap_or_else(|| {
                let n = stage.rooms.len().max(1) as f32;
                stage.rooms.iter().map(|r| r.mid_y()).sum::<f32>() / n
            });
        let mut app = App {
            deck,
            stage,
            floors,
            view: MapView {
                ghosts: true,
                focus_y,
                band: BAND,
                ..Default::default()
            },
            log: Vec::new(),
            floors_ini,
            map_area: Rect::default(),
            strip_area: Rect::default(),
            raster: None,
            last_click: None,
            quit: false,
            sink,
        };
        app.note(format!(
            "stage {}: {} rooms, {} pads, {} floors",
            app.stage.name,
            app.stage.rooms.len(),
            app.stage.pads.len(),
            app.floors.floors.len()
        ));
        app
    }

    fn note(&mut self, s: impl Into<String>) {
        self.log.push(Line::from(Span::styled(s.into(), Style::default().fg(Color::DarkGray))));
    }

    /// Run a console line through the sink and log what happened. The
    /// line is logged verbatim either way, so a dry run still shows exactly
    /// what would have gone over the intercom.
    pub fn exec(&mut self, line: String) {
        match self.sink.send(&line) {
            Ok(reply) => {
                self.log.push(Line::from(vec![
                    Span::styled("> ", Style::default().fg(Color::Green)),
                    Span::raw(line),
                ]));
                if !reply.is_empty() {
                    self.log.push(Line::from(Span::raw(reply)));
                }
            }
            Err(why) => {
                self.log.push(Line::from(vec![
                    Span::styled("> ", Style::default().fg(Color::Yellow)),
                    Span::raw(line),
                    Span::styled(format!("   ({why})"), Style::default().fg(Color::DarkGray)),
                ]));
            }
        }
    }

    pub fn handle(&mut self, ev: Event) {
        match ev {
            Event::Key(k) => self.key(k),
            Event::Mouse(m) => self.mouse(m),
            _ => {}
        }
    }

    fn key(&mut self, k: KeyEvent) {
        match (k.code, k.modifiers) {
            (KeyCode::Char('q'), _) | (KeyCode::Char('c'), KeyModifiers::CONTROL) => self.quit = true,
            (KeyCode::Char('f'), _) => {
                self.view.mode = match self.view.mode {
                    Mode::Height => Mode::Floors,
                    Mode::Floors => Mode::Height,
                };
            }
            (KeyCode::Char('g'), _) => self.view.ghosts = !self.view.ghosts,
            (KeyCode::Esc, _) => self.view.selected = None,
            _ => match self.view.mode {
                Mode::Height => self.key_height(k),
                Mode::Floors => self.key_floors(k),
            },
        }
    }

    fn key_height(&mut self, k: KeyEvent) {
        let v = &mut self.view;
        match k.code {
            KeyCode::PageUp => v.focus_y += v.band * 2.0,
            KeyCode::PageDown => v.focus_y -= v.band * 2.0,
            KeyCode::Up => v.focus_y += SCRUB,
            KeyCode::Down => v.focus_y -= SCRUB,
            KeyCode::Char('+') | KeyCode::Char('=') => v.band += NUDGE,
            KeyCode::Char('-') => v.band = (v.band - NUDGE).max(NUDGE),
            KeyCode::Tab => self.step_layer(true),
            KeyCode::BackTab => self.step_layer(false),
            KeyCode::Char('.') => {
                if let Some(me) = self.stage.chrs.iter().find(|c| c.side == Side::Me) {
                    self.view.focus_y = me.pos.y;
                }
            }
            _ => {}
        }
    }

    /// The cell whose stack Tab and the elevator work on: under the mouse
    /// when the mouse is on the map, else the last click.
    fn inspected(&self) -> Option<(u16, u16)> {
        let over = self.view.cursor.filter(|&(c, r)| {
            self.raster.as_ref().is_some_and(|ra| !ra.at(c, r).is_empty())
        });
        over.or(self.last_click)
    }

    fn step_layer(&mut self, down: bool) {
        let Some((c, r)) = self.inspected() else { return };
        let Some(raster) = &self.raster else { return };
        if let Some(l) = self.view.step(raster.at(c, r), down) {
            self.view.focus_y = l.y;
        }
    }

    fn key_floors(&mut self, k: KeyEvent) {
        let nfloors = self.floors.floors.len().max(1);
        match (k.code, k.modifiers) {
            (KeyCode::PageUp, _) | (KeyCode::Char('+'), _) | (KeyCode::Char('='), _) => {
                self.view.floor = (self.view.floor + 1).min(nfloors - 1);
            }
            (KeyCode::PageDown, _) | (KeyCode::Char('-'), _) => {
                self.view.floor = self.view.floor.saturating_sub(1);
            }
            (KeyCode::Char('['), _) => self.nudge(false, -NUDGE),
            (KeyCode::Char(']'), _) => self.nudge(false, NUDGE),
            (KeyCode::Char('{'), _) => self.nudge(true, -NUDGE),
            (KeyCode::Char('}'), _) => self.nudge(true, NUDGE),
            (KeyCode::Char('s'), _) => self.save_floors(),
            _ => {}
        }
    }

    fn nudge(&mut self, hi: bool, dy: f32) {
        let f = self.view.floor;
        if hi {
            self.floors.nudge_hi(f, dy);
        } else {
            self.floors.nudge_lo(f, dy);
        }
        if let Some(fl) = self.floors.floors.get(f) {
            let lo = fl.lo;
            let hi = fl.hi;
            self.note(format!(
                "floor {} now {}..{}",
                fl.name,
                fmt_y(lo),
                hi.map(fmt_y).unwrap_or_else(|| "".into())
            ));
        }
    }

    fn save_floors(&mut self) {
        let section = self.floors.to_ini_section(&self.stage.name);
        let existing = std::fs::read_to_string(&self.floors_ini).unwrap_or_default();
        let merged = replace_section(&existing, &self.stage.name, &section);
        match std::fs::write(&self.floors_ini, merged) {
            Ok(()) => self.note(format!("wrote [{}] to {}", self.stage.name, self.floors_ini.display())),
            Err(e) => self.note(format!("could not write {}: {e}", self.floors_ini.display())),
        }
    }

    fn mouse(&mut self, m: MouseEvent) {
        match self.view.mode {
            Mode::Height => self.mouse_height(m),
            Mode::Floors => self.mouse_floors(m),
        }
    }

    fn mouse_height(&mut self, m: MouseEvent) {
        let Some(raster) = self.raster.as_ref() else { return };
        let on_map = map::world_at(&self.stage, self.map_area, m.column, m.row).is_some();
        let strip_y = Elevator::y_at(raster, &self.view, self.strip_area, m.row)
            .filter(|_| contains(self.strip_area, m.column, m.row));
        let cell = (m.column, m.row);
        let hit = on_map
            .then(|| height::hit(&self.stage, raster, &self.view, m.column, m.row))
            .flatten();
        match m.kind {
            MouseEventKind::Moved => {
                self.view.cursor = on_map.then_some(cell);
                self.view.hover = hit;
            }
            MouseEventKind::Down(MouseButton::Left) if on_map => {
                let stack = raster.at(m.column, m.row);
                let again = self.last_click == Some(cell) && stack.len() > 1;
                if again {
                    // same spot: down one layer, round to the top
                    if let Some(l) = self.view.step(stack, true) {
                        self.view.focus_y = l.y;
                    }
                } else if let Some(y) = hit.and_then(|h| height::y_of(&self.stage, raster, &self.view, h, m.column, m.row)) {
                    self.view.focus_y = y;
                }
                // re-hit after the focus moved, so the selection is the
                // thing now shown at this spot
                self.view.selected = height::hit(&self.stage, raster, &self.view, m.column, m.row);
                self.last_click = Some(cell);
            }
            MouseEventKind::Down(MouseButton::Left) => {
                if let Some(y) = strip_y {
                    // snap to a layer of the inspected stack when one is on this row
                    let (lo, hi) = Elevator::span(raster, &self.view);
                    let row_h = (hi - lo) / height::inner_h(self.strip_area).max(1) as f32;
                    let snap = self
                        .inspected()
                        .map(|(c, r)| raster.at(c, r))
                        .unwrap_or(&[])
                        .iter()
                        .map(|l| l.y)
                        .find(|ly| (ly - y).abs() <= row_h * 0.5);
                    self.view.focus_y = snap.unwrap_or(y);
                }
            }
            MouseEventKind::Down(MouseButton::Right) => {
                if let Some(target) = hit {
                    self.right_click(target);
                }
            }
            MouseEventKind::ScrollUp if on_map || strip_y.is_some() => self.view.focus_y += SCRUB,
            MouseEventKind::ScrollDown if on_map || strip_y.is_some() => self.view.focus_y -= SCRUB,
            _ => {}
        }
    }

    fn mouse_floors(&mut self, m: MouseEvent) {
        let area = self.map_area;
        let world = map::world_at(&self.stage, area, m.column, m.row);
        let hit = world.and_then(|(x, z)| map::hit(&self.stage, &self.floors, self.view.floor, area, x, z));
        match m.kind {
            MouseEventKind::Moved => {
                self.view.cursor = world.map(|_| (m.column, m.row));
                self.view.hover = hit;
            }
            MouseEventKind::Down(MouseButton::Left) => {
                if world.is_some() {
                    self.view.selected = hit;
                }
            }
            MouseEventKind::Down(MouseButton::Right) => {
                if let Some(target) = hit {
                    self.right_click(target);
                }
            }
            MouseEventKind::ScrollUp => {
                self.view.floor = (self.view.floor + 1).min(self.floors.floors.len().saturating_sub(1));
            }
            MouseEventKind::ScrollDown => {
                self.view.floor = self.view.floor.saturating_sub(1);
            }
            _ => {}
        }
    }

    /// Right click: with one of my pawns selected, send it there; with
    /// nothing (or myself) selected, teleport there. The verbs are the
    /// proposed console grammar; the pd side does not have them yet.
    fn right_click(&mut self, target: Hit) {
        let sel_chr = match self.view.selected {
            Some(Hit::Chr(n)) => self.stage.chrs.iter().find(|c| c.chrnum == n),
            _ => None,
        };
        match sel_chr.map(|c| (c.chrnum, c.side)) {
            Some((n, Side::Mine)) => {
                let line = format!("order 0x{n:02x} goto {}", target.anchor());
                self.exec(line);
            }
            Some((n, side)) => {
                self.note(format!("chr 0x{n:02x} is {side:?}, not mine; no order"));
            }
            None => {
                let line = format!("teleport {}", target.anchor());
                self.exec(line);
            }
        }
    }

    pub fn draw(&mut self, f: &mut Frame<'_>) {
        let area = f.area();
        let cols = Layout::default()
            .direction(Direction::Horizontal)
            .constraints([Constraint::Percentage(72), Constraint::Percentage(28)])
            .split(area);
        let rows = Layout::default()
            .direction(Direction::Vertical)
            .constraints([Constraint::Min(5), Constraint::Length(1)])
            .split(cols[0]);
        self.map_area = rows[0];
        let top = match self.view.mode {
            Mode::Height => Constraint::Percentage(48),
            Mode::Floors => Constraint::Length(self.floors.floors.len() as u16 + 2),
        };
        let side = Layout::default()
            .direction(Direction::Vertical)
            .constraints([top, Constraint::Length(8), Constraint::Min(4)])
            .split(cols[1]);
        self.strip_area = side[0];
        if self.raster.as_ref().map(|r| r.area) != Some(map::inner(rows[0])) {
            self.raster = Some(Raster::build(&self.stage, rows[0]));
        }

        match self.view.mode {
            Mode::Height => {
                let raster = self.raster.as_ref().unwrap();
                let stack = self.inspected().map(|(c, r)| raster.at(c, r)).unwrap_or(&[]);
                f.render_widget(
                    HeightMap {
                        stage: &self.stage,
                        raster,
                        view: &self.view,
                        title: self.deck.title(),
                    },
                    rows[0],
                );
                f.render_widget(
                    Elevator {
                        stage: &self.stage,
                        raster,
                        view: &self.view,
                        stack,
                    },
                    side[0],
                );
            }
            Mode::Floors => {
                f.render_widget(
                    MapWidget {
                        stage: &self.stage,
                        floors: &self.floors,
                        view: &self.view,
                        title: self.deck.title(),
                    },
                    rows[0],
                );
                f.render_widget(self.floors_pane(), side[0]);
            }
        }
        f.render_widget(self.help_line(), rows[1]);
        f.render_widget(self.selection_pane(), side[1]);
        f.render_widget(self.log_pane(side[2]), side[2]);
    }

    fn help_line(&self) -> Paragraph<'_> {
        let k = |s: &'static str| Span::styled(s, Style::default().fg(Color::Black).bg(Color::Gray));
        let t = |s: &'static str| Span::raw(s);
        if self.view.mode == Mode::Height {
            return Paragraph::new(Line::from(vec![
                k("L"), t(" centre "),
                k("L again/Tab"), t(" next layer "),
                k("wheel ↑↓"), t(" scrub "),
                k("+ -"), t(" zone "),
                k("."), t(" me "),
                k("R"), t(" order/teleport "),
                k("g"), t(" ghosts "),
                k("f"), t(" floors "),
                k("q"), t(" quit"),
            ]));
        }
        Paragraph::new(Line::from(vec![
            k("PgUp/Dn"), t(" floor "),
            k("[ ]"), t(" floor lo "),
            k("{ }"), t(" floor hi "),
            k("L"), t(" select "),
            k("R"), t(" order/teleport "),
            k("g"), t(" ghosts "),
            k("s"), t(" save "),
            k("f"), t(" height "),
            k("q"), t(" quit"),
        ]))
    }

    fn floors_pane(&self) -> List<'_> {
        let items: Vec<ListItem> = self
            .floors
            .floors
            .iter()
            .enumerate()
            .rev()
            .map(|(i, fl)| {
                let rooms = self
                    .stage
                    .rooms
                    .iter()
                    .filter(|r| self.floors.on_floor(r, i))
                    .count();
                let text = format!(
                    "{:<8} {:>6}..{:<6} {:>3} rooms",
                    fl.name,
                    fmt_y(fl.lo),
                    fl.hi.map(fmt_y).unwrap_or_default(),
                    rooms
                );
                let style = if i == self.view.floor {
                    Style::default().fg(Color::Black).bg(Color::Cyan)
                } else {
                    Style::default()
                };
                ListItem::new(text).style(style)
            })
            .collect();
        List::new(items).block(Block::default().borders(Borders::ALL).title(" floors "))
    }

    fn selection_pane(&self) -> Paragraph<'_> {
        let mut lines: Vec<Line> = Vec::new();
        match self.view.selected {
            None => lines.push(Line::from(Span::styled(
                "nothing selected",
                Style::default().fg(Color::DarkGray),
            ))),
            Some(Hit::Chr(n)) => {
                if let Some(c) = self.stage.chrs.iter().find(|c| c.chrnum == n) {
                    lines.push(Line::from(vec![
                        Span::styled(chr_glyph(c), side_style(c.side)),
                        Span::raw(" "),
                        Span::styled(c.name.clone(), Style::default().add_modifier(Modifier::BOLD)),
                        Span::raw(format!("  chr 0x{:02x}", c.chrnum)),
                    ]));
                    lines.push(Line::from(format!("{:?}  {}", c.side, c.act.label())));
                    lines.push(Line::from(format!(
                        "room 0x{:02x}  ({:.0}, {:.0}, {:.0})",
                        c.room, c.pos.x, c.pos.y, c.pos.z
                    )));
                    lines.push(Line::from(""));
                    if c.side == Side::Mine {
                        lines.push(Line::from(Span::styled(
                            "right-click the map to send",
                            Style::default().fg(Color::Green),
                        )));
                    }
                }
            }
            Some(h) => {
                lines.push(Line::from(describe(&self.stage, h)));
                lines.push(Line::from(""));
                lines.push(Line::from(Span::styled(
                    "right-click to teleport here",
                    Style::default().fg(Color::DarkGray),
                )));
            }
        }
        Paragraph::new(lines)
            .wrap(Wrap { trim: false })
            .block(Block::default().borders(Borders::ALL).title(" selection "))
    }

    fn log_pane(&self, area: Rect) -> Paragraph<'_> {
        let inner_h = area.height.saturating_sub(2) as usize;
        let start = self.log.len().saturating_sub(inner_h);
        let lines: Vec<Line> = self.log[start..].to_vec();
        Paragraph::new(lines)
            .wrap(Wrap { trim: false })
            .block(Block::default().borders(Borders::ALL).title(" intercom "))
    }
}

fn contains(a: Rect, col: u16, row: u16) -> bool {
    col >= a.x && row >= a.y && col < a.x + a.width && row < a.y + a.height
}

fn fmt_y(y: f32) -> String {
    if y.is_finite() {
        format!("{}", y.round() as i64)
    } else {
        String::new()
    }
}

/// Replace (or append) the `[stage]` section of an ini text.
pub fn replace_section(existing: &str, stage: &str, section: &str) -> String {
    let header = format!("[{stage}]");
    let mut out = String::new();
    let mut skipping = false;
    let mut replaced = false;
    for line in existing.lines() {
        let t = line.trim();
        if t.starts_with('[') {
            if t == header {
                skipping = true;
                replaced = true;
                out.push_str(section);
                continue;
            }
            skipping = false;
        }
        if !skipping {
            out.push_str(line);
            out.push('\n');
        }
    }
    if !replaced {
        if !out.is_empty() && !out.ends_with("\n\n") {
            out.push('\n');
        }
        out.push_str(section);
    }
    out
}

/// A one-shot render into a buffer: what the snapshot subcommand and the
/// tests use.
pub fn render_to_buffer(app: &mut App, width: u16, height: u16) -> Buffer {
    use ratatui::backend::TestBackend;
    use ratatui::Terminal;
    let backend = TestBackend::new(width, height);
    let mut term = Terminal::new(backend).expect("test backend");
    term.draw(|f| app.draw(f)).expect("draw");
    term.backend().buffer().clone()
}

/// Dummy widget impl so `Paragraph` etc. can be returned by value above
/// without the borrow checker complaining about `self` in `draw`.
#[allow(dead_code)]
fn _assert_widgets(p: Paragraph<'_>, area: Rect, buf: &mut Buffer) {
    p.render(area, buf);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn section_replace_and_append() {
        let a = replace_section("", "fake", "[fake]\nfloor.a = 0:\n");
        assert!(a.starts_with("[fake]"));
        let b = replace_section(&a, "fake", "[fake]\nfloor.b = 0:\n");
        assert!(b.contains("floor.b") && !b.contains("floor.a"));
        let c = replace_section(&b, "villa", "[villa]\nfloor.x = 0:\n");
        assert!(c.contains("[fake]") && c.contains("[villa]"));
    }
}
