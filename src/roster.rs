//! Who a squad card is: its colour and its label, from a small ini file
//! that lives with the player, not in this repo.
//!
//! ```ini
//! # ~/.config/fojo-tui/roster.ini, or --roster <path>
//! chips = ticks            # dots | ticks | squares | blocks
//!
//! [head 31]                # most specific: the head a member wears
//! colour = #8ee6e6
//! name = ...
//!
//! [body 92]
//! colour = #ffb38a
//!
//! [slot 2]                 # a player slot (playernum), 0-based
//! colour = #c9b6f2
//! ```
//!
//! A member takes the first of head, body, slot that the file names; with
//! no match it gets the default palette by slot, and a buddy gets grey.
//! `name` is optional and replaces `P1` / `chr 0x2a` in the card title.

use std::collections::HashMap;
use std::path::{Path, PathBuf};

use ratatui::style::Color;

use crate::squad::Member;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Chips {
    Dots,
    #[default]
    Ticks,
    Squares,
    Blocks,
}

impl Chips {
    pub fn glyphs(self) -> (&'static str, &'static str) {
        match self {
            Chips::Dots => ("●", "○"),
            Chips::Ticks => ("▮", "▯"),
            Chips::Squares => ("■", "□"),
            Chips::Blocks => ("█", "░"),
        }
    }

    fn of(s: &str) -> Option<Chips> {
        Some(match s {
            "dots" => Chips::Dots,
            "ticks" => Chips::Ticks,
            "squares" => Chips::Squares,
            "blocks" => Chips::Blocks,
            _ => return None,
        })
    }
}

#[derive(Debug, Clone, Default)]
struct Entry {
    colour: Option<Color>,
    name: Option<String>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
enum Key {
    Head(i32),
    Body(i32),
    Slot(i32),
}

#[derive(Debug, Clone, Default)]
pub struct Roster {
    entries: HashMap<Key, Entry>,
    pub chips: Chips,
    /// Where it was read from, for the status line.
    pub source: Option<PathBuf>,
}

/// The palette a slot gets when the roster says nothing: the six pens of
/// the squad tab's sketch, in slot order.
const DEFAULT: [Color; 6] = [
    Color::Rgb(184, 166, 226),
    Color::Rgb(134, 200, 206),
    Color::Rgb(246, 168, 196),
    Color::Rgb(240, 166, 112),
    Color::Rgb(224, 92, 168),
    Color::Rgb(180, 210, 140),
];
const BUDDY: Color = Color::Rgb(150, 154, 162);

pub fn parse_colour(s: &str) -> Option<Color> {
    let h = s.trim().strip_prefix('#')?;
    if h.len() != 6 {
        return None;
    }
    let n = u32::from_str_radix(h, 16).ok()?;
    Some(Color::Rgb((n >> 16) as u8, (n >> 8) as u8, n as u8))
}

impl Roster {
    pub fn parse(text: &str) -> Roster {
        let mut r = Roster::default();
        let mut cur: Option<Key> = None;
        for raw in text.lines() {
            let line = raw.trim();
            if line.is_empty() || line.starts_with('#') || line.starts_with(';') {
                continue;
            }
            if let Some(sec) = line.strip_prefix('[').and_then(|l| l.split(']').next()) {
                let mut w = sec.split_whitespace();
                cur = match (w.next(), w.next().and_then(|n| n.parse().ok())) {
                    (Some("head"), Some(n)) => Some(Key::Head(n)),
                    (Some("body"), Some(n)) => Some(Key::Body(n)),
                    (Some("slot"), Some(n)) => Some(Key::Slot(n)),
                    _ => None,
                };
                continue;
            }
            let Some((k, v)) = line.split_once('=') else {
                continue;
            };
            // a value may open with '#' (a colour); a comment is a later ` #`
            let v = v.trim();
            let v = match v.get(1..).and_then(|rest| rest.find(" #")) {
                Some(i) => v[..i + 1].trim(),
                None => v,
            };
            let k = k.trim();
            match cur {
                None if k == "chips" => r.chips = Chips::of(v).unwrap_or_default(),
                None => {}
                Some(key) => {
                    let e = r.entries.entry(key).or_default();
                    match k {
                        "colour" | "color" => e.colour = parse_colour(v),
                        "name" if !v.is_empty() => e.name = Some(v.to_string()),
                        _ => {}
                    }
                }
            }
        }
        r
    }

    /// `--roster`, else `$XDG_CONFIG_HOME/fojo-tui/roster.ini`, else
    /// `~/.config/fojo-tui/roster.ini`, else nothing (the default palette).
    pub fn load(explicit: Option<&Path>) -> anyhow::Result<Roster> {
        let path = match explicit {
            Some(p) => Some(p.to_path_buf()),
            None => std::env::var_os("XDG_CONFIG_HOME")
                .map(PathBuf::from)
                .or_else(|| std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".config")))
                .map(|d| d.join("fojo-tui").join("roster.ini"))
                .filter(|p| p.exists()),
        };
        let Some(path) = path else {
            return Ok(Roster::default());
        };
        let text = std::fs::read_to_string(&path)
            .map_err(|e| anyhow::anyhow!("reading {}: {e}", path.display()))?;
        let mut r = Roster::parse(&text);
        r.source = Some(path);
        Ok(r)
    }

    fn entry(&self, m: &Member) -> Option<&Entry> {
        let slot = m.playernum.map(Key::Slot);
        [Some(Key::Head(m.head)), Some(Key::Body(m.body)), slot]
            .into_iter()
            .flatten()
            .filter_map(|k| self.entries.get(&k))
            .find(|e| e.colour.is_some() || e.name.is_some())
    }

    pub fn colour(&self, m: &Member) -> Color {
        let slot = m.playernum;
        let key_colour = [
            Some(Key::Head(m.head)),
            Some(Key::Body(m.body)),
            slot.map(Key::Slot),
        ]
        .into_iter()
        .flatten()
        .find_map(|k| self.entries.get(&k).and_then(|e| e.colour));
        key_colour.unwrap_or_else(|| match slot {
            Some(pn) => DEFAULT[pn.rem_euclid(DEFAULT.len() as i32) as usize],
            None => BUDDY,
        })
    }

    pub fn name(&self, m: &Member) -> Option<&str> {
        self.entry(m).and_then(|e| e.name.as_deref())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::squad::{Hand, Role};

    fn member(pn: Option<i32>, body: i32, head: i32) -> Member {
        Member {
            playernum: pn,
            chrnum: 1,
            role: if pn.is_some() {
                Role::Coop
            } else {
                Role::Buddy
            },
            body,
            head,
            right: Hand::default(),
            left: Hand::default(),
            health: 1000,
            shield: 0,
        }
    }

    #[test]
    fn head_beats_body_beats_slot() {
        let r = Roster::parse(
            "chips = dots\n\
             [slot 1]\ncolour = #010203\nname = slot one\n\
             [body 9]\ncolour = #0a0b0c\n\
             [head 4]\ncolour = #102030  # trailing comment\n",
        );
        assert_eq!(r.chips, Chips::Dots);
        assert_eq!(r.colour(&member(Some(1), 0, 0)), Color::Rgb(1, 2, 3));
        assert_eq!(r.name(&member(Some(1), 0, 0)), Some("slot one"));
        assert_eq!(r.colour(&member(Some(1), 9, 0)), Color::Rgb(10, 11, 12));
        assert_eq!(r.colour(&member(Some(1), 9, 4)), Color::Rgb(16, 32, 48));
    }

    #[test]
    fn no_roster_is_the_default_palette() {
        let r = Roster::default();
        assert_eq!(r.colour(&member(Some(0), 0, 0)), DEFAULT[0]);
        assert_eq!(r.colour(&member(Some(7), 0, 0)), DEFAULT[1]);
        assert_eq!(r.colour(&member(None, 0, 0)), BUDDY);
        assert_eq!(r.name(&member(Some(0), 0, 0)), None);
    }
}
