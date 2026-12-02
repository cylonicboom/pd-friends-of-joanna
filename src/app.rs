//! The app: state, layout, input. One binary, decks chosen by role. A tab
//! bar across the top picks the view: the squad (squad.rs) or the map, its
//! height strip and the line log. Only the tab on screen polls pd.

use crossterm::event::{
    Event, KeyCode, KeyEvent, KeyModifiers, MouseButton, MouseEvent, MouseEventKind,
};
use ratatui::buffer::Buffer;
use ratatui::layout::{Constraint, Direction, Layout, Rect};
use ratatui::style::{Color, Modifier, Style};
use ratatui::text::{Line, Span};
use ratatui::widgets::{Block, Borders, Paragraph, Widget, Wrap};
use ratatui::Frame;

use crate::height::{self, Elevator, HeightMap, Raster, BAND};
use crate::map::{self, chr_glyph, describe, side_style, Hit, MapView};
use crate::poll::parse_state;
use crate::roster::Roster;
use crate::squad::{parse_squad, parse_weapons, Squad, SquadGrid};
use crate::stage::{Side, Stage};

use std::collections::HashMap;

#[derive(Debug, Clone, Copy, PartialEq, Eq, clap::ValueEnum)]
pub enum Deck {
    Gameplay,
    Dev,
    Admin,
}

/// The views the tab bar switches between, in bar order.
#[derive(Debug, Clone, Copy, PartialEq, Eq, clap::ValueEnum)]
pub enum Tab {
    Squad,
    Map,
}

impl Tab {
    pub const ALL: [Tab; 2] = [Tab::Squad, Tab::Map];

    fn label(self, narrow: bool) -> &'static str {
        match (self, narrow) {
            (Tab::Squad, false) => "squad",
            (Tab::Map, false) => "map",
            (Tab::Squad, true) => "sq",
            (Tab::Map, true) => "map",
        }
    }
}

impl Deck {
    /// The tab a deck opens on.
    pub fn first_tab(self) -> Tab {
        match self {
            Deck::Gameplay => Tab::Squad,
            Deck::Dev | Deck::Admin => Tab::Map,
        }
    }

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

/// `+` / `-` resize the zone by this much.
pub const NUDGE: f32 = 25.0;
/// Mouse wheel moves the focus this far.
pub const SCRUB: f32 = 50.0;
/// How often the map asks pd where everyone is.
pub const POLL: std::time::Duration = std::time::Duration::from_millis(250);
/// A `state` reply can page; never chase more than this many pages a poll.
const POLL_PAGES: usize = 16;

pub struct App {
    pub deck: Deck,
    pub stage: Stage,
    pub view: MapView,
    pub log: Vec<Line<'static>>,
    pub map_area: Rect,
    pub strip_area: Rect,
    /// The map's per-cell layer stacks, rebuilt when the pane resizes.
    pub raster: Option<Raster>,
    /// The cell last left-clicked: clicking it again steps down its stack,
    /// and the elevator shows its stack when the mouse is elsewhere.
    pub last_click: Option<(u16, u16)>,
    pub quit: bool,
    pub sink: Box<dyn Sink>,
    /// A real pd is behind the sink: poll it for `state`.
    pub live: bool,
    pub last_poll: Option<std::time::Instant>,
    /// pd's stage number, from the poll.
    pub stagenum: Option<i32>,
    /// The last poll failed with this; logged once until it recovers.
    pub poll_err: Option<String>,
    pub tab: Tab,
    /// Where each tab's label sits on the bar, for clicks.
    pub tab_hits: Vec<(Tab, u16, u16)>,
    pub squad: Squad,
    /// pd's weapon names by weaponnum, from `list weapons`.
    pub weapons: HashMap<i32, String>,
    pub roster: Roster,
    /// The last `squad` poll failed with this.
    pub squad_err: Option<String>,
}

impl App {
    #[cfg(test)]
    pub fn new(deck: Deck, stage: Stage, sink: Box<dyn Sink>) -> App {
        Self::with_roster(deck, stage, sink, Roster::default())
    }

    pub fn with_roster(deck: Deck, stage: Stage, sink: Box<dyn Sink>, roster: Roster) -> App {
        // dry: a made-up squad, like the made-up chrs a stage dump gets
        let (squad, weapons) = crate::squad::fake_squad();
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
            view: MapView {
                ghosts: true,
                focus_y,
                band: BAND,
                ..Default::default()
            },
            log: Vec::new(),
            map_area: Rect::default(),
            strip_area: Rect::default(),
            raster: None,
            last_click: None,
            quit: false,
            sink,
            live: false,
            last_poll: None,
            stagenum: None,
            poll_err: None,
            tab: deck.first_tab(),
            tab_hits: Vec::new(),
            squad,
            weapons,
            roster,
            squad_err: None,
        };
        app.note(format!(
            "stage {}: {} rooms, {} pads",
            app.stage.name,
            app.stage.rooms.len(),
            app.stage.pads.len()
        ));
        app
    }

    /// Ask pd where everyone is and put them on the map. Pages until the
    /// reply stops saying `more`. The chrs are replaced wholesale: pd is the
    /// truth, and a chr that is gone from the reply is gone.
    pub fn poll_state(&mut self) {
        self.last_poll = Some(std::time::Instant::now());
        let mut chrs = Vec::new();
        let mut from = 0usize;
        let mut header = None;
        for _ in 0..POLL_PAGES {
            let line = if from == 0 {
                "state".to_string()
            } else {
                format!("state from {from}")
            };
            match self.sink.send(&line) {
                Ok(text) => {
                    if self.poll_err.take().is_some() {
                        self.note("state: pd is answering again");
                    }
                    let page = parse_state(&text);
                    if page.stagenum.is_none() && page.chrs.is_empty() {
                        // not in a stage, or not allowed: say it once
                        let why = text.lines().next().unwrap_or("no answer").to_string();
                        if self.poll_err.as_deref() != Some(why.as_str()) {
                            self.note(format!("state: {why}"));
                            self.poll_err = Some(why);
                        }
                        return;
                    }
                    if header.is_none() {
                        header = Some((page.stagenum, page.count));
                    }
                    chrs.extend(page.chrs);
                    match page.more {
                        Some(n) if n > from => from = n,
                        _ => break,
                    }
                }
                Err(e) => {
                    if self.poll_err.as_deref() != Some(e.as_str()) {
                        self.note(format!("state: {e}"));
                        self.poll_err = Some(e);
                    }
                    return;
                }
            }
        }
        if let Some((stagenum, count)) = header {
            if stagenum != self.stagenum {
                self.note(format!(
                    "state: pd is on stage {} with {} chrs",
                    stagenum.map(|n| format!("0x{n:02x}")).unwrap_or("?".into()),
                    count.unwrap_or(chrs.len())
                ));
                self.stagenum = stagenum;
            }
        }
        self.stage.chrs = chrs;
    }

    /// Time for another poll?
    pub fn poll_due(&self) -> bool {
        self.live && self.last_poll.is_none_or(|t| t.elapsed() >= POLL)
    }

    /// Poll for the tab on screen, and only that tab: a hidden tab costs pd
    /// nothing.
    pub fn poll(&mut self) {
        match self.tab {
            Tab::Map => self.poll_state(),
            Tab::Squad => self.poll_squad(),
        }
    }

    /// Going live: forget the made-up squad and fetch pd's weapon names.
    pub fn go_live(&mut self) {
        self.live = true;
        self.stage.chrs.clear();
        self.squad = Squad::default();
        self.weapons.clear();
        let mut from = 0usize;
        for _ in 0..POLL_PAGES {
            let line = if from == 0 {
                "list weapons".to_string()
            } else {
                format!("list weapons from {from}")
            };
            match self.sink.send(&line) {
                Ok(text) => match parse_weapons(&text, &mut self.weapons) {
                    Some(n) if n > from => from = n,
                    _ => break,
                },
                Err(e) => {
                    self.note(format!("list weapons: {e}"));
                    break;
                }
            }
        }
    }

    /// Ask pd for my side. One page, one frame. A reply that is not a squad
    /// (not in a stage, not allowed) keeps the last squad and says why once.
    pub fn poll_squad(&mut self) {
        self.last_poll = Some(std::time::Instant::now());
        let res = self.sink.send("squad");
        let why = match res {
            Ok(text) => match parse_squad(&text) {
                Some(sq) => {
                    if self.squad_err.take().is_some() {
                        self.note("squad: pd is answering again");
                    }
                    self.squad = sq;
                    return;
                }
                None => text.lines().next().unwrap_or("no answer").to_string(),
            },
            Err(e) => e,
        };
        if self.squad_err.as_deref() != Some(why.as_str()) {
            self.note(format!("squad: {why}"));
            self.squad_err = Some(why);
        }
    }

    pub fn set_tab(&mut self, tab: Tab) {
        if self.tab != tab {
            self.tab = tab;
            // the new tab polls at once rather than a beat late
            self.last_poll = None;
        }
    }

    /// The selected chr, if it is one the map may order.
    fn selected_pawn(&self) -> Option<u16> {
        match self.view.selected {
            Some(Hit::Chr(n)) => self
                .stage
                .chrs
                .iter()
                .find(|c| c.chrnum == n && c.side == Side::Mine)
                .map(|c| c.chrnum),
            _ => None,
        }
    }

    fn note(&mut self, s: impl Into<String>) {
        self.log.push(Line::from(Span::styled(
            s.into(),
            Style::default().fg(Color::DarkGray),
        )));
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
            (KeyCode::Char('q'), _) | (KeyCode::Char('c'), KeyModifiers::CONTROL) => {
                self.quit = true
            }
            (KeyCode::Char('1'), _) | (KeyCode::F(1), _) => self.set_tab(Tab::Squad),
            (KeyCode::Char('2'), _) | (KeyCode::F(2), _) => self.set_tab(Tab::Map),
            _ if self.tab != Tab::Map => {}
            (KeyCode::Char('g'), _) => self.view.ghosts = !self.view.ghosts,
            (KeyCode::Esc, _) => self.view.selected = None,
            _ => self.key_view(k),
        }
    }

    fn key_view(&mut self, k: KeyEvent) {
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
            KeyCode::Char('w') => match self.selected_pawn() {
                Some(n) => self.exec(format!("order 0x{n:02x} wait")),
                None => self.note("w: select one of your chrs first"),
            },
            KeyCode::Char('r') => match self.selected_pawn() {
                Some(n) => self.exec(format!("order 0x{n:02x} release")),
                None => self.note("r: select one of your chrs first"),
            },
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
            self.raster
                .as_ref()
                .is_some_and(|ra| !ra.at(c, r).is_empty())
        });
        over.or(self.last_click)
    }

    fn step_layer(&mut self, down: bool) {
        let Some((c, r)) = self.inspected() else {
            return;
        };
        let Some(raster) = &self.raster else { return };
        if let Some(l) = self.view.step(raster.at(c, r), down) {
            self.view.focus_y = l.y;
        }
    }

    fn mouse(&mut self, m: MouseEvent) {
        if let MouseEventKind::Down(MouseButton::Left) = m.kind {
            if let Some(&(tab, _, _)) = self
                .tab_hits
                .iter()
                .find(|&&(_, x0, x1)| m.row == 0 && m.column >= x0 && m.column < x1)
            {
                self.set_tab(tab);
                return;
            }
        }
        if self.tab != Tab::Map {
            return;
        }
        let Some(raster) = self.raster.as_ref() else {
            return;
        };
        let on_map = map::on_map(self.map_area, m.column, m.row);
        let strip_y = Elevator::y_at(raster, &self.view, self.strip_area, m.row)
            .filter(|_| map::on_map(self.strip_area, m.column, m.row));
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
                } else if let Some(y) = hit
                    .and_then(|h| height::y_of(&self.stage, raster, &self.view, h, m.column, m.row))
                {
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
                // a room is somewhere on the floor: send the point clicked
                let anchor = match hit {
                    Some(Hit::Room(_)) => {
                        height::floor_point(&self.stage, raster, &self.view, m.column, m.row)
                            .map(|(x, y, z)| format!("pos {x:.0} {y:.0} {z:.0}"))
                    }
                    Some(h) => Some(h.anchor()),
                    None => None,
                };
                if let Some(anchor) = anchor {
                    self.right_click(&anchor);
                }
            }
            MouseEventKind::ScrollUp if on_map || strip_y.is_some() => self.view.focus_y += SCRUB,
            MouseEventKind::ScrollDown if on_map || strip_y.is_some() => self.view.focus_y -= SCRUB,
            _ => {}
        }
    }

    /// Right click: with one of my pawns selected, send it there; with
    /// nothing (or myself) selected, teleport there. The verbs are the
    /// proposed console grammar; the pd side does not have them yet.
    fn right_click(&mut self, anchor: &str) {
        let sel_chr = match self.view.selected {
            Some(Hit::Chr(n)) => self.stage.chrs.iter().find(|c| c.chrnum == n),
            _ => None,
        };
        match sel_chr.map(|c| (c.chrnum, c.side)) {
            Some((n, Side::Mine)) => {
                let line = format!("order 0x{n:02x} goto {anchor}");
                self.exec(line);
            }
            Some((n, side)) => {
                self.note(format!("chr 0x{n:02x} is {side:?}, not mine; no order"));
            }
            None => {
                let line = format!("teleport {anchor}");
                self.exec(line);
            }
        }
    }

    pub fn draw(&mut self, f: &mut Frame<'_>) {
        let full = f.area();
        let parts = Layout::default()
            .direction(Direction::Vertical)
            .constraints([Constraint::Length(1), Constraint::Min(1)])
            .split(full);
        self.draw_tabs(f, parts[0]);
        match self.tab {
            Tab::Squad => self.draw_squad(f, parts[1]),
            Tab::Map => self.draw_map(f, parts[1]),
        }
    }

    /// The bar: one label per tab, the shown one lit. Labels shorten on a
    /// narrow terminal so the bar never wraps.
    fn draw_tabs(&mut self, f: &mut Frame<'_>, area: Rect) {
        let narrow = area.width < 60;
        let lit = Style::default()
            .fg(Color::Black)
            .bg(Color::Rgb(240, 200, 90))
            .add_modifier(Modifier::BOLD);
        let unlit = Style::default().fg(Color::Rgb(240, 200, 90));
        let mut spans = Vec::new();
        let mut x = area.x;
        self.tab_hits.clear();
        for (i, t) in Tab::ALL.iter().enumerate() {
            let label = format!(" {} {} ", i + 1, t.label(narrow));
            let w = label.chars().count() as u16;
            self.tab_hits.push((*t, x, x + w));
            spans.push(Span::styled(
                label,
                if *t == self.tab { lit } else { unlit },
            ));
            spans.push(Span::raw(" "));
            x += w + 1;
        }
        let title = self.deck.title();
        if !narrow && (x - area.x) as usize + title.len() + 1 < area.width as usize {
            let pad = area.width as usize - (x - area.x) as usize - title.len() - 1;
            spans.push(Span::raw(" ".repeat(pad)));
            spans.push(Span::styled(title, Style::default().fg(Color::DarkGray)));
        }
        f.render_widget(Paragraph::new(Line::from(spans)), area);
    }

    fn draw_squad(&mut self, f: &mut Frame<'_>, area: Rect) {
        let rows = Layout::default()
            .direction(Direction::Vertical)
            .constraints([Constraint::Min(1), Constraint::Length(1)])
            .split(area);
        let empty = if self.live {
            "no squad yet: waiting on pd"
        } else {
            "no squad"
        };
        f.render_widget(
            SquadGrid {
                squad: &self.squad,
                roster: &self.roster,
                weapons: &self.weapons,
                empty,
            },
            rows[0],
        );
        let mut status = vec![];
        let dim = Style::default().fg(Color::DarkGray);
        match (&self.squad_err, self.live) {
            (Some(e), _) => status.push(Span::styled(
                format!("squad: {e}"),
                Style::default().fg(Color::Yellow),
            )),
            (None, false) => status.push(Span::styled("dry: a made-up squad", dim)),
            (None, true) => status.push(Span::styled(
                format!(
                    "frame {}",
                    self.squad
                        .frame
                        .map(|n| n.to_string())
                        .unwrap_or("-".into())
                ),
                dim,
            )),
        }
        if self.roster.source.is_none() && rows[1].width > 70 {
            status.push(Span::styled("  · no roster.ini, default colours", dim));
        }
        f.render_widget(Paragraph::new(Line::from(status)), rows[1]);
    }

    fn draw_map(&mut self, f: &mut Frame<'_>, area: Rect) {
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
                Constraint::Percentage(48),
                Constraint::Length(8),
                Constraint::Min(4),
            ])
            .split(cols[1]);
        self.strip_area = side[0];
        if self.raster.as_ref().map(|r| r.area) != Some(map::inner(rows[0])) {
            self.raster = Some(Raster::build(&self.stage, rows[0]));
        }

        let raster = self.raster.as_ref().unwrap();
        let stack = self
            .inspected()
            .map(|(c, r)| raster.at(c, r))
            .unwrap_or(&[]);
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
        f.render_widget(self.help_line(), rows[1]);
        f.render_widget(self.selection_pane(), side[1]);
        f.render_widget(self.log_pane(side[2]), side[2]);
    }

    fn help_line(&self) -> Paragraph<'_> {
        let k =
            |s: &'static str| Span::styled(s, Style::default().fg(Color::Black).bg(Color::Gray));
        let t = |s: &'static str| Span::raw(s);
        Paragraph::new(Line::from(vec![
            k("L"),
            t(" centre "),
            k("L again/Tab"),
            t(" next layer "),
            k("wheel ↑↓"),
            t(" scrub "),
            k("+ -"),
            t(" zone "),
            k("."),
            t(" me "),
            k("R"),
            t(" order/teleport "),
            k("w r"),
            t(" hold/release "),
            k("g"),
            t(" ghosts "),
            k("q"),
            t(" quit"),
        ]))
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
                        Span::styled(
                            c.name.clone(),
                            Style::default().add_modifier(Modifier::BOLD),
                        ),
                        Span::raw(format!("  chr 0x{:02x}", c.chrnum)),
                    ]));
                    lines.push(Line::from(format!("{:?}  {}", c.side, c.act.label())));
                    lines.push(Line::from(format!(
                        "room 0x{:02x}  ({:.0}, {:.0}, {:.0})",
                        c.room, c.pos.x, c.pos.y, c.pos.z
                    )));
                    lines.push(Line::from(""));
                    if c.side == Side::Mine {
                        let st = match c.order {
                            Some('o') => "under orders",
                            Some('w') => "holding",
                            _ => "on its ailist",
                        };
                        lines.push(Line::from(Span::styled(
                            format!("{st}: right-click queues a goto"),
                            Style::default().fg(Color::Green),
                        )));
                        lines.push(Line::from(Span::styled(
                            "w hold when done · r release",
                            Style::default().fg(Color::DarkGray),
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

    use crate::stage::fake_stage;
    use crossterm::event::KeyModifiers;

    fn click(app: &mut App, col: u16, row: u16) {
        app.handle(Event::Mouse(MouseEvent {
            kind: MouseEventKind::Down(MouseButton::Left),
            column: col,
            row,
            modifiers: KeyModifiers::NONE,
        }));
    }

    #[test]
    fn clicking_a_stacked_spot_twice_goes_down_a_layer() {
        let mut app = App::new(Deck::Dev, fake_stage(), Box::new(DryRun));
        let _ = render_to_buffer(&mut app, 100, 30);
        // a cell over both storeys of the fake building
        let raster = app.raster.as_ref().unwrap();
        let a = raster.area;
        let (col, row) = (a.x..a.x + a.width)
            .flat_map(|c| (a.y..a.y + a.height).map(move |r| (c, r)))
            .find(|&(c, r)| raster.at(c, r).len() == 2)
            .expect("a stacked cell");
        let (lo, hi) = (raster.at(col, row)[0].y, raster.at(col, row)[1].y);
        app.view.focus_y = hi;
        click(&mut app, col, row);
        assert_eq!(app.view.focus_y, hi, "first click centres on what is shown");
        click(&mut app, col, row);
        assert_eq!(app.view.focus_y, lo, "second click goes down");
        click(&mut app, col, row);
        assert_eq!(app.view.focus_y, hi, "and wraps to the top");
    }
}
