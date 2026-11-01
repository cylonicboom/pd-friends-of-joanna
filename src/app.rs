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
use crate::map::{self, chr_glyph, describe, side_style, Hit, MapView, MapWidget};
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

pub struct App {
    pub deck: Deck,
    pub stage: Stage,
    pub floors: Floors,
    pub view: MapView,
    pub log: Vec<Line<'static>>,
    pub floors_ini: PathBuf,
    pub map_area: Rect,
    pub quit: bool,
    pub sink: Box<dyn Sink>,
}

impl App {
    pub fn new(deck: Deck, stage: Stage, floors: Floors, floors_ini: PathBuf, sink: Box<dyn Sink>) -> App {
        let mut app = App {
            deck,
            stage,
            floors,
            view: MapView {
                ghosts: true,
                ..Default::default()
            },
            log: Vec::new(),
            floors_ini,
            map_area: Rect::default(),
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
        let nfloors = self.floors.floors.len().max(1);
        match (k.code, k.modifiers) {
            (KeyCode::Char('q'), _) | (KeyCode::Char('c'), KeyModifiers::CONTROL) => self.quit = true,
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
            (KeyCode::Char('g'), _) => self.view.ghosts = !self.view.ghosts,
            (KeyCode::Char('s'), _) => self.save_floors(),
            (KeyCode::Esc, _) => self.view.selected = None,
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
        let side = Layout::default()
            .direction(Direction::Vertical)
            .constraints([
                Constraint::Length(self.floors.floors.len() as u16 + 2),
                Constraint::Length(8),
                Constraint::Min(4),
            ])
            .split(cols[1]);

        f.render_widget(
            MapWidget {
                stage: &self.stage,
                floors: &self.floors,
                view: &self.view,
                title: self.deck.title(),
            },
            rows[0],
        );
        f.render_widget(self.help_line(), rows[1]);
        f.render_widget(self.floors_pane(), side[0]);
        f.render_widget(self.selection_pane(), side[1]);
        f.render_widget(self.log_pane(side[2]), side[2]);
    }

    fn help_line(&self) -> Paragraph<'_> {
        let k = |s: &'static str| Span::styled(s, Style::default().fg(Color::Black).bg(Color::Gray));
        let t = |s: &'static str| Span::raw(s);
        Paragraph::new(Line::from(vec![
            k("PgUp/Dn"), t(" floor "),
            k("[ ]"), t(" floor lo "),
            k("{ }"), t(" floor hi "),
            k("L"), t(" select "),
            k("R"), t(" order/teleport "),
            k("g"), t(" ghosts "),
            k("s"), t(" save "),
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
