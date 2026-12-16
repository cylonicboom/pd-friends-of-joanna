//! The `state` poll: who is where, read from pd's console verb of the same
//! name (port/src/net/netconworld.c) and turned into the chrs the map draws.
//!
//! The reply is lines, paged under the intercom's 4K datagram:
//!
//! ```text
//! stage <num> me <playernum|-1> chrs <count>
//! c <chrnum> <x> <y> <z> <room> <action> <side>[<order>]
//! more <N>          only when the page stopped short; ask again `from N`
//! ```
//!
//! `side` is `p<N>` for player N, else `f` friend, `h` hostile, `n`
//! non-combatant, judged by pd against the asking player. `order` is `o`
//! (running orders) or `w` (holding after a wait).
//!
//! Which chrs count as `Mine` - the ones the map lets you order - follows
//! what pd will accept: a friend that is not a player. That is pd's
//! placeholder for the campaign's control model, mirrored here, not decided
//! here.

use crate::stage::{Act, Chr, Side, V3};

/// What one `state` page said.
#[derive(Debug, Default)]
pub struct StatePage {
    pub stagenum: Option<i32>,
    pub me: Option<i32>,
    pub count: Option<usize>,
    pub chrs: Vec<Chr>,
    /// `from` for the next page, when this one stopped short.
    pub more: Option<usize>,
}

/// pd's ACT_* numbers (constants.h) for the actions the map names.
pub fn act_of(n: i32) -> Act {
    match n {
        1 => Act::Stand,
        4 | 5 => Act::Dead,
        8..=10 => Act::Attack,
        14 => Act::Patrol,
        15 => Act::GoPos,
        _ => Act::Other(format!("act {n}")),
    }
}

pub fn parse_state(text: &str) -> StatePage {
    let mut page = StatePage::default();
    let mut me: Option<i32> = None;
    for line in text.lines() {
        let w: Vec<&str> = line.split_whitespace().collect();
        match w.as_slice() {
            ["stage", s, "me", m, "chrs", c] => {
                page.stagenum = s.parse().ok();
                me = m.parse().ok();
                page.me = me;
                page.count = c.parse().ok();
            }
            ["more", n] => page.more = n.parse().ok(),
            ["c", num, x, y, z, room, act, side] => {
                let (Ok(num), Ok(x), Ok(y), Ok(z), Ok(room), Ok(act)) = (
                    num.parse::<i64>(),
                    x.parse::<f32>(),
                    y.parse::<f32>(),
                    z.parse::<f32>(),
                    room.parse::<i32>(),
                    act.parse::<i32>(),
                ) else {
                    continue;
                };
                let (side, name, order) = match side.as_bytes() {
                    [b'p', rest @ ..] => {
                        let pn: i32 = std::str::from_utf8(rest)
                            .ok()
                            .and_then(|s| s.parse().ok())
                            .unwrap_or(-1);
                        let s = if Some(pn) == me {
                            Side::Me
                        } else {
                            Side::Friend
                        };
                        (s, format!("player {}", pn + 1), None)
                    }
                    [c, rest @ ..] => {
                        let s = match c {
                            b'f' => Side::Mine,
                            b'n' => Side::Neutral,
                            _ => Side::Hostile,
                        };
                        let order = rest.first().map(|b| *b as char);
                        (s, format!("chr {num}"), order)
                    }
                    [] => continue,
                };
                page.chrs.push(Chr {
                    chrnum: num as u16,
                    name,
                    pos: V3::new(x, y, z),
                    room: room.max(0) as u16,
                    act: act_of(act),
                    side,
                    order,
                });
            }
            _ => {}
        }
    }
    page
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_page_from_a51() {
        // two lines of a real reply from a host on Infiltration, plus a page break
        let text = "stage 47 me 0 chrs 45\nc 2 -402 106 4485 25 15 fo\nc 5045 -3726 173 2291 32 1 p0\nc 7 1 2 3 4 1 hw\nmore 9";
        let p = parse_state(text);
        assert_eq!(p.stagenum, Some(47));
        assert_eq!(p.count, Some(45));
        assert_eq!(p.more, Some(9));
        assert_eq!(p.chrs.len(), 3);
        assert_eq!(p.chrs[0].side, Side::Mine);
        assert_eq!(p.chrs[0].order, Some('o'));
        assert_eq!(p.chrs[0].act, Act::GoPos);
        assert_eq!(p.chrs[1].side, Side::Me);
        assert_eq!(p.chrs[1].chrnum, 5045);
        assert_eq!(p.chrs[2].side, Side::Hostile);
        assert_eq!(p.chrs[2].order, Some('w'));
    }
}
