//! The squad tab: one card per member of your side, read from pd's `squad`
//! verb (port/src/net/netconworld.c). The reply is one page, never paged:
//!
//! ```text
//! squad <frame> me <playernum|-1> side <c|a|->
//! s <playernum|-> <chrnum> <role> <body> <head> <wR> <wL> <aR> <aL> <cR> <cL> <health> <shield>
//! ```
//!
//! role is `b` operative, `c` coop, `a` anti, `u` an ai buddy. `w` is a
//! weaponnum, -1 for an empty hand; `a` the rounds loaded and `c` the clip,
//! `-` where pd does not track them (buddies, empty hands). health and
//! shield are per mille. The side is pd's call: an anti gets the antis,
//! anyone else the operative, the coops and the ai buddies.
//!
//! Who a card is - its colour and its label - is the roster's (roster.rs),
//! looked up by head, body or slot. Nothing about who anyone is lives here.

use std::collections::HashMap;

use ratatui::buffer::Buffer;
use ratatui::layout::Rect;
use ratatui::style::{Color, Modifier, Style};
use ratatui::widgets::{Block, BorderType, Borders, Widget};

use crate::roster::{Chips, Roster};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Role {
    Operative,
    Coop,
    Anti,
    Buddy,
}

impl Role {
    fn of(c: &str) -> Option<Role> {
        Some(match c {
            "b" => Role::Operative,
            "c" => Role::Coop,
            "a" => Role::Anti,
            "u" => Role::Buddy,
            _ => return None,
        })
    }

    pub fn label(self) -> &'static str {
        match self {
            Role::Operative => "operative",
            Role::Coop => "coop",
            Role::Anti => "anti",
            Role::Buddy => "buddy",
        }
    }
}

/// One hand: what it holds, and its rounds when pd tracks them.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct Hand {
    /// pd's weaponnum, None for an empty hand.
    pub weapon: Option<i32>,
    /// (loaded, clip); None for a buddy or a gun with no clip.
    pub rounds: Option<(i32, i32)>,
}

#[derive(Debug, Clone, PartialEq)]
pub struct Member {
    pub playernum: Option<i32>,
    pub chrnum: i64,
    pub role: Role,
    pub body: i32,
    pub head: i32,
    pub right: Hand,
    pub left: Hand,
    /// 0..=1000
    pub health: i32,
    /// 0..=1000
    pub shield: i32,
}

impl Member {
    pub fn is_player(&self) -> bool {
        self.playernum.is_some()
    }
}

#[derive(Debug, Default, Clone)]
pub struct Squad {
    pub frame: Option<i64>,
    pub me: Option<i32>,
    pub members: Vec<Member>,
}

impl Squad {
    pub fn is_me(&self, m: &Member) -> bool {
        m.playernum.is_some() && m.playernum == self.me
    }
}

fn opt(s: &str) -> Option<i32> {
    if s == "-" {
        None
    } else {
        s.parse().ok()
    }
}

fn hand(w: &str, a: &str, c: &str) -> Hand {
    let weapon = w.parse::<i32>().ok().filter(|&n| n > 0);
    let rounds = match (opt(a), opt(c)) {
        (Some(a), Some(c)) if c > 0 => Some((a.clamp(0, c), c)),
        _ => None,
    };
    Hand { weapon, rounds }
}

pub fn parse_squad(text: &str) -> Option<Squad> {
    let mut sq = Squad::default();
    let mut header = false;
    for line in text.lines() {
        let w: Vec<&str> = line.split_whitespace().collect();
        match w.as_slice() {
            ["squad", f, "me", m, "side", _] => {
                header = true;
                sq.frame = f.parse().ok();
                sq.me = m.parse().ok().filter(|&n: &i32| n >= 0);
            }
            ["s", pn, chr, role, body, head, wr, wl, ar, al, cr, cl, hp, sh] => {
                let (Some(role), Ok(chrnum)) = (Role::of(role), chr.parse::<i64>()) else {
                    continue;
                };
                sq.members.push(Member {
                    playernum: opt(pn),
                    chrnum,
                    role,
                    body: body.parse().unwrap_or(-1),
                    head: head.parse().unwrap_or(-1),
                    right: hand(wr, ar, cr),
                    left: hand(wl, al, cl),
                    health: hp.parse::<i32>().unwrap_or(0).clamp(0, 1000),
                    shield: sh.parse::<i32>().unwrap_or(0).clamp(0, 1000),
                });
            }
            _ => {}
        }
    }
    header.then_some(sq)
}

/// `list weapons`: `w <num> <name...>`, paged like every catalog.
pub fn parse_weapons(text: &str, into: &mut HashMap<i32, String>) -> Option<usize> {
    let mut more = None;
    for line in text.lines() {
        let mut it = line.splitn(3, ' ');
        match (it.next(), it.next(), it.next()) {
            (Some("w"), Some(n), name) => {
                if let Ok(n) = n.parse() {
                    into.insert(n, name.unwrap_or("").trim().to_string());
                }
            }
            (Some("more"), Some(n), _) => more = n.parse().ok(),
            _ => {}
        }
    }
    more
}

/// A made-up squad for running with no pd: four players, two buddies, so
/// the layouts can be looked at. The guns are arbitrary vanilla ones.
pub fn fake_squad() -> (Squad, HashMap<i32, String>) {
    let p = |pn: i32, role, hp, sh, r: (i32, i32, i32), l: Option<(i32, i32, i32)>| Member {
        playernum: Some(pn),
        chrnum: 5000 + pn as i64,
        role,
        body: -1,
        head: -1,
        right: Hand {
            weapon: Some(r.0),
            rounds: Some((r.1, r.2)),
        },
        left: l
            .map(|l| Hand {
                weapon: Some(l.0),
                rounds: Some((l.1, l.2)),
            })
            .unwrap_or_default(),
        health: hp,
        shield: sh,
    };
    let b = |chr: i64, hp, w: i32| Member {
        playernum: None,
        chrnum: chr,
        role: Role::Buddy,
        body: -1,
        head: -1,
        right: Hand {
            weapon: Some(w),
            rounds: None,
        },
        left: Hand::default(),
        health: hp,
        shield: 0,
    };
    let squad = Squad {
        frame: Some(0),
        me: Some(0),
        members: vec![
            p(
                0,
                Role::Operative,
                1000,
                750,
                (0x0a, 23, 32),
                Some((0x0a, 9, 32)),
            ),
            p(1, Role::Coop, 620, 0, (0x0f, 30, 30), None),
            p(2, Role::Coop, 180, 250, (0x0e, 4, 50), None),
            p(3, Role::Coop, 0, 0, (0x11, 0, 30), None),
            b(0x2a, 900, 0x10),
            b(0x2b, 450, 0x14),
        ],
    };
    let names = [
        (0x0a, "CMP150"),
        (0x0e, "Laptop Gun"),
        (0x0f, "Dragon"),
        (0x10, "K7 Avenger"),
        (0x11, "AR34"),
        (0x14, "Reaper"),
    ]
    .into_iter()
    .map(|(n, s)| (n, s.to_string()))
    .collect();
    (squad, names)
}

// ---------------------------------------------------------------- drawing

/// How much room a card gets, and so how much it shows.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Form {
    /// The sketch: rails, chip rows, health and shield bars, weapon blocks.
    Full,
    /// A bordered card with one or two dense lines.
    Compact,
    /// One unbordered line.
    Line,
}

/// Minimum outer sizes for each form.
const FULL_W: u16 = 30;
const FULL_H: u16 = 8;
/// Past this a full card only grows empty space; the grid stops here.
const FULL_MAX_H: u16 = 11;
const COMPACT_H: u16 = 3;

/// Columns, card height and form for `n` cards in `area`: as many columns
/// as fit a full card (at most 3), then the tallest form that fits every
/// card without scrolling.
pub fn layout(area: Rect, n: usize) -> (u16, u16, Form) {
    let n = n.max(1) as u16;
    let cols = (area.width / FULL_W).clamp(1, 3).min(n);
    let rows = n.div_ceil(cols);
    let card_h = (area.height / rows).clamp(1, FULL_MAX_H);
    let form = if card_h >= FULL_H {
        Form::Full
    } else if card_h >= COMPACT_H {
        Form::Compact
    } else {
        Form::Line
    };
    // a single line per member reads better as one list than as columns
    if form == Form::Line {
        return (1, 1, Form::Line);
    }
    (cols, card_h, form)
}

/// A colour that reads against a dark terminal: dark colours (indigo, say)
/// are lifted toward white for glyphs, kept as they are for fills.
pub fn lift(c: Color) -> Color {
    match c {
        Color::Rgb(r, g, b) => {
            let lum = 0.2126 * r as f32 + 0.7152 * g as f32 + 0.0722 * b as f32;
            if lum >= 110.0 {
                return c;
            }
            let t = ((110.0 - lum) / 110.0).clamp(0.0, 1.0) * 0.6;
            let mix = |x: u8| (x as f32 + (255.0 - x as f32) * t) as u8;
            Color::Rgb(mix(r), mix(g), mix(b))
        }
        other => other,
    }
}

/// Text that reads on top of a fill of `c`.
pub fn ink_on(c: Color) -> Color {
    match c {
        Color::Rgb(r, g, b) => {
            let lum = 0.2126 * r as f32 + 0.7152 * g as f32 + 0.0722 * b as f32;
            if lum >= 140.0 {
                Color::Rgb(20, 20, 24)
            } else {
                Color::Rgb(240, 240, 244)
            }
        }
        _ => Color::Black,
    }
}

const DIM: Color = Color::DarkGray;

fn bar(buf: &mut Buffer, x: u16, y: u16, w: u16, mille: i32, fg: Color) {
    bar_with(buf, x, y, w, mille, fg, ("█", "░"));
}

/// The shield: a lower-half bar, so it never reads as a second health bar.
fn shield_bar(buf: &mut Buffer, x: u16, y: u16, w: u16, mille: i32, fg: Color) {
    bar_with(buf, x, y, w, mille, fg, ("▄", "▁"));
}

fn bar_with(buf: &mut Buffer, x: u16, y: u16, w: u16, mille: i32, fg: Color, glyphs: (&str, &str)) {
    let filled = ((w as i32 * mille + 500) / 1000).clamp(0, w as i32) as u16;
    for i in 0..w {
        let (sym, col) = if i < filled {
            (glyphs.0, fg)
        } else {
            (glyphs.1, DIM)
        };
        buf[(x + i, y)].set_symbol(sym).set_fg(col);
    }
}

/// A vertical gauge, filled from the bottom.
fn rail(buf: &mut Buffer, x: u16, y: u16, h: u16, frac: Option<f32>, fg: Color) {
    for i in 0..h {
        let from_bottom = h - 1 - i;
        let full = frac.is_some_and(|f| (from_bottom as f32 + 0.5) < f * h as f32);
        let (sym, col) = match (frac, full) {
            (None, _) => ("│", DIM),
            (Some(_), true) => ("┃", fg),
            (Some(_), false) => ("│", DIM),
        };
        buf[(x, y + i)].set_symbol(sym).set_fg(col);
    }
}

/// A row of rounds: one glyph per round while they fit, else scaled.
fn chips(buf: &mut Buffer, x: u16, y: u16, w: u16, rounds: (i32, i32), fg: Color, style: Chips) {
    let (loaded, clip) = rounds;
    if w == 0 || clip <= 0 {
        return;
    }
    let slots = (clip as u16).min(w);
    let lit = ((loaded as i64 * slots as i64 + clip as i64 - 1) / clip as i64)
        .clamp(0, slots as i64) as u16;
    let (on, off) = style.glyphs();
    for i in 0..slots {
        let (sym, col) = if i < lit { (on, fg) } else { (off, DIM) };
        buf[(x + i, y)].set_symbol(sym).set_fg(col);
    }
}

fn put(buf: &mut Buffer, x: u16, y: u16, w: u16, s: &str, style: Style) {
    for (cx, ch) in (x..x + w).zip(s.chars()) {
        buf[(cx, y)].set_char(ch).set_style(style);
    }
}

pub struct SquadGrid<'a> {
    pub squad: &'a Squad,
    pub roster: &'a Roster,
    pub weapons: &'a HashMap<i32, String>,
    /// Shown instead of the grid when there is nothing to draw.
    pub empty: &'a str,
}

impl SquadGrid<'_> {
    fn weapon(&self, h: Hand) -> String {
        match h.weapon {
            None => "-".into(),
            Some(n) => self
                .weapons
                .get(&n)
                .cloned()
                .unwrap_or_else(|| format!("wep {n}")),
        }
    }

    fn rounds(h: Hand) -> String {
        h.rounds
            .map(|(a, c)| format!("{a}/{c}"))
            .unwrap_or_default()
    }

    fn title(&self, m: &Member) -> String {
        let who = self
            .roster
            .name(m)
            .map(str::to_string)
            .unwrap_or_else(|| match m.playernum {
                Some(pn) => format!("P{}", pn + 1),
                None => format!("chr 0x{:02x}", m.chrnum),
            });
        let me = if self.squad.is_me(m) { " · me" } else { "" };
        format!(" {who} {}{me} ", m.role.label())
    }

    fn card(&self, m: &Member, area: Rect, form: Form, buf: &mut Buffer) {
        let colour = self.roster.colour(m);
        let glyph = lift(colour);
        let dead = m.health == 0 && m.is_player();
        let edge = if dead { DIM } else { glyph };
        let mut title_style = Style::default().fg(edge).add_modifier(Modifier::BOLD);
        if self.squad.is_me(m) {
            title_style = Style::default()
                .fg(ink_on(colour))
                .bg(colour)
                .add_modifier(Modifier::BOLD);
        }

        if form == Form::Line {
            self.line(m, area, buf, glyph, title_style);
            return;
        }

        let block = Block::default()
            .borders(Borders::ALL)
            .border_type(if self.squad.is_me(m) {
                BorderType::Thick
            } else {
                BorderType::Rounded
            })
            .border_style(Style::default().fg(edge))
            .title(ratatui::text::Span::styled(self.title(m), title_style));
        let inner = block.inner(area);
        block.render(area, buf);
        if inner.width < 4 || inner.height == 0 {
            return;
        }

        match form {
            Form::Compact => self.compact(m, inner, buf, glyph),
            _ => self.full(m, inner, buf, glyph, dead),
        }
    }

    /// The sketch. Left rail and right divider are the two hands' rounds,
    /// health across the top, shield across the bottom, a chip row per hand,
    /// the guns in the right column.
    fn full(&self, m: &Member, a: Rect, buf: &mut Buffer, fg: Color, dead: bool) {
        let side_w = (a.width / 3).clamp(8, 16).min(a.width.saturating_sub(6));
        let mid_x = a.x + 2;
        let mid_w = a.width.saturating_sub(side_w + 4);
        let div_x = a.x + 2 + mid_w + 1;
        let col_x = div_x + 2;
        let col_w = a.x + a.width - col_x;
        let bot = a.y + a.height - 1;
        let frac = |h: Hand| h.rounds.map(|(l, c)| l as f32 / c as f32);
        let label = Style::default().fg(DIM);

        // left rail: left hand; divider: right hand
        rail(buf, a.x, a.y, a.height, frac(m.left), fg);
        rail(buf, div_x, a.y, a.height, frac(m.right), fg);

        bar(
            buf,
            mid_x,
            a.y,
            mid_w,
            m.health,
            if m.health < 250 {
                Color::Rgb(230, 90, 90)
            } else {
                fg
            },
        );
        if a.height >= 2 {
            shield_bar(buf, mid_x, bot, mid_w, m.shield, fg);
        }

        let rows_free = a.height.saturating_sub(2);
        if dead {
            if rows_free >= 1 {
                put(buf, mid_x, a.y + 1 + rows_free / 2, mid_w, "down", label);
            }
        } else if m.is_player() {
            if let (Some(r), true) = (m.right.rounds, rows_free >= 1) {
                chips(
                    buf,
                    mid_x,
                    a.y + 2.min(rows_free),
                    mid_w,
                    r,
                    fg,
                    self.roster.chips,
                );
            }
            if let (Some(l), true) = (m.left.rounds, rows_free >= 2) {
                chips(
                    buf,
                    mid_x,
                    bot.saturating_sub(2).max(a.y + 2),
                    mid_w,
                    l,
                    fg,
                    self.roster.chips,
                );
            }
        } else if rows_free >= 1 {
            put(
                buf,
                mid_x,
                a.y + 1 + rows_free / 2,
                mid_w,
                "ammo untracked",
                label,
            );
        }

        // the guns: right hand on top, left hand below
        let gun = |buf: &mut Buffer, y: u16, h: Hand| {
            put(
                buf,
                col_x,
                y,
                col_w,
                &self.weapon(h),
                Style::default().fg(fg).add_modifier(Modifier::BOLD),
            );
            if y + 1 < a.y + a.height {
                put(buf, col_x, y + 1, col_w, &Self::rounds(h), label);
            }
        };
        gun(buf, a.y, m.right);
        if m.left.weapon.is_some() && a.height >= 4 {
            gun(buf, a.y + a.height / 2, m.left);
        }
        let hp = format!("{}%", m.health / 10);
        if a.height >= 3 {
            put(buf, col_x, bot, col_w, &hp, label);
        }
    }

    /// One or two lines inside a border: health and shield as one short bar
    /// each, the guns as text.
    fn compact(&self, m: &Member, a: Rect, buf: &mut Buffer, fg: Color) {
        let bw = (a.width / 4).clamp(4, 12);
        bar(
            buf,
            a.x,
            a.y,
            bw,
            m.health,
            if m.health < 250 {
                Color::Rgb(230, 90, 90)
            } else {
                fg
            },
        );
        shield_bar(buf, a.x + bw + 1, a.y, bw / 2, m.shield, fg);
        let x = a.x + bw + 1 + bw / 2 + 1;
        let w = (a.x + a.width).saturating_sub(x);
        let mut guns = format!("{} {}", self.weapon(m.right), Self::rounds(m.right));
        if m.left.weapon.is_some() {
            guns.push_str(&format!(
                " · {} {}",
                self.weapon(m.left),
                Self::rounds(m.left)
            ));
        }
        put(buf, x, a.y, w, guns.trim(), Style::default().fg(fg));
        // a second line, when there is one: the rounds as chips, hand by hand
        if a.height >= 2 && m.is_player() && m.health > 0 {
            let half = a.width / 2;
            if let Some(r) = m.right.rounds {
                chips(
                    buf,
                    a.x,
                    a.y + 1,
                    half.saturating_sub(1),
                    r,
                    fg,
                    self.roster.chips,
                );
            }
            if let Some(l) = m.left.rounds {
                chips(
                    buf,
                    a.x + half,
                    a.y + 1,
                    a.width - half,
                    l,
                    fg,
                    self.roster.chips,
                );
            }
        }
    }

    fn line(&self, m: &Member, a: Rect, buf: &mut Buffer, fg: Color, title: Style) {
        buf[(a.x, a.y)]
            .set_symbol("▌")
            .set_fg(self.roster.colour(m));
        let t = self.title(m);
        let tw = (t.chars().count() as u16).min(a.width.saturating_sub(1));
        put(buf, a.x + 1, a.y, tw, &t, title);
        let x = a.x + 1 + tw + 1;
        if x + 6 > a.x + a.width {
            return;
        }
        bar(buf, x, a.y, 6, m.health, fg);
        let gx = x + 7;
        let w = (a.x + a.width).saturating_sub(gx);
        let g = format!("{} {}", self.weapon(m.right), Self::rounds(m.right));
        put(buf, gx, a.y, w, g.trim(), Style::default().fg(fg));
    }
}

impl Widget for SquadGrid<'_> {
    fn render(self, area: Rect, buf: &mut Buffer) {
        let members = &self.squad.members;
        if members.is_empty() {
            put(
                buf,
                area.x + 1,
                area.y,
                area.width.saturating_sub(1),
                self.empty,
                Style::default().fg(DIM),
            );
            return;
        }
        let (cols, card_h, form) = layout(area, members.len());
        let card_w = area.width / cols;
        for (i, m) in members.iter().enumerate() {
            let (c, r) = (i as u16 % cols, i as u16 / cols);
            let y = area.y + r * card_h;
            if y + card_h > area.y + area.height {
                break;
            }
            let w = if c == cols - 1 {
                area.width - c * card_w
            } else {
                card_w
            };
            self.card(m, Rect::new(area.x + c * card_w, y, w, card_h), form, buf);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_squad_page() {
        let text = "squad 812 me 1 side c\n\
                    s 0 5045 b 92 31 10 -1 23 - 32 - 1000 750\n\
                    s 1 5046 c 92 31 15 15 30 12 30 30 620 0\n\
                    s - 42 u 7 8 16 -1 - - - - 900 0";
        let sq = parse_squad(text).expect("a header");
        assert_eq!(sq.frame, Some(812));
        assert_eq!(sq.me, Some(1));
        assert_eq!(sq.members.len(), 3);
        let op = &sq.members[0];
        assert_eq!(op.role, Role::Operative);
        assert_eq!(
            op.right,
            Hand {
                weapon: Some(10),
                rounds: Some((23, 32))
            }
        );
        assert_eq!(op.left, Hand::default());
        assert!(sq.is_me(&sq.members[1]));
        assert_eq!(sq.members[1].left.rounds, Some((12, 30)));
        let bud = &sq.members[2];
        assert_eq!(bud.role, Role::Buddy);
        assert_eq!(bud.playernum, None);
        assert_eq!(bud.right.rounds, None);
    }

    #[test]
    fn a_refusal_is_not_a_squad() {
        assert!(parse_squad("not in a stage").is_none());
        let sq = parse_squad("squad 3 me -1 side -").unwrap();
        assert_eq!(sq.me, None);
        assert!(sq.members.is_empty());
    }

    #[test]
    fn layout_follows_the_terminal() {
        assert_eq!(
            layout(Rect::new(0, 0, 132, 36), 6),
            (3, FULL_MAX_H, Form::Full)
        );
        assert_eq!(
            layout(Rect::new(0, 0, 90, 38), 6),
            (3, FULL_MAX_H, Form::Full)
        );
        let (cols, _, form) = layout(Rect::new(0, 0, 48, 78), 6);
        assert_eq!((cols, form), (1, Form::Full));
        let (cols, _, form) = layout(Rect::new(0, 0, 48, 30), 6);
        assert_eq!((cols, form), (1, Form::Compact));
        assert_eq!(layout(Rect::new(0, 0, 48, 10), 6).2, Form::Line);
    }

    #[test]
    fn dark_colours_are_lifted_for_glyphs() {
        let indigo = Color::Rgb(60, 50, 120);
        assert_ne!(lift(indigo), indigo);
        let mint = Color::Rgb(170, 230, 200);
        assert_eq!(lift(mint), mint);
        assert_eq!(ink_on(indigo), Color::Rgb(240, 240, 244));
    }
}
