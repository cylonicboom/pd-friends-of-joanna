//! Floors: the TUI's own bucketing of rooms by y. pd never learns about
//! these; the map filters the room list before drawing.
//!
//! A stage's floors live in `floors.ini`, one section per stage:
//!
//! ```ini
//! [villa]
//! floor.ground = -50:300
//! floor.upper  = 300:
//! room.0x1a    = ground,upper   ; a stairwell shows on both
//! ```
//!
//! When a stage has no section, [`Floors::guess`] seeds one from the gaps
//! in room mid-heights, and the map pane dials it in from there (nudge the
//! bounds, watch rooms hop, save). The ini stays hand-editable.

use std::collections::BTreeMap;
use std::fmt::Write as _;

use crate::stage::{Room, Stage};

#[derive(Debug, Clone, PartialEq)]
pub struct Floor {
    pub name: String,
    pub lo: f32,
    /// `None` = open-ended upward.
    pub hi: Option<f32>,
}

impl Floor {
    pub fn contains(&self, y: f32) -> bool {
        y >= self.lo && self.hi.map_or(true, |h| y < h)
    }
}

#[derive(Debug, Clone, Default, PartialEq)]
pub struct Floors {
    pub floors: Vec<Floor>,
    /// Rooms pinned to floors by name, overriding the y test.
    pub pins: BTreeMap<u16, Vec<String>>,
}

/// Two rooms whose mid-heights differ by more than this start a new floor.
/// Rooms in one storey of a PD stage sit within a few tens of units of
/// each other; storeys are a few hundred apart.
pub const GAP: f32 = 150.0;

impl Floors {
    /// Seed a floor set from the stage's rooms. Rooms are bucketed on
    /// mid-height, a new floor opens at every gap wider than [`GAP`], and
    /// the boundary between two floors is the midpoint of the gap. Rooms
    /// whose own bbox spans a boundary get pinned to every floor they cross
    /// so stairwells show on both.
    pub fn guess(stage: &Stage) -> Floors {
        // tall rooms (stairwells, lift shafts) straddle by nature; they get
        // pinned afterwards and must not pull two storeys into one cluster
        let is_tall = |r: &Room| r.bbmax.y - r.bbmin.y > GAP * 2.0;
        let mut mids: Vec<f32> = stage
            .rooms
            .iter()
            .filter(|r| !is_tall(r))
            .map(Room::mid_y)
            .collect();
        if mids.is_empty() {
            mids = stage.rooms.iter().map(Room::mid_y).collect();
        }
        mids.sort_by(|a, b| a.partial_cmp(b).unwrap());
        mids.dedup();
        if mids.is_empty() {
            return Floors::default();
        }
        // cluster
        let mut clusters: Vec<Vec<f32>> = vec![vec![mids[0]]];
        for &m in &mids[1..] {
            let last = *clusters.last().unwrap().last().unwrap();
            if m - last > GAP {
                clusters.push(vec![m]);
            } else {
                clusters.last_mut().unwrap().push(m);
            }
        }
        let mut floors = Vec::new();
        for (i, c) in clusters.iter().enumerate() {
            let lo = if i == 0 {
                f32::NEG_INFINITY
            } else {
                let prev_hi = *clusters[i - 1].last().unwrap();
                (prev_hi + c[0]) * 0.5
            };
            let hi = if i + 1 == clusters.len() {
                None
            } else {
                let next_lo = clusters[i + 1][0];
                Some((c.last().unwrap() + next_lo) * 0.5)
            };
            floors.push(Floor {
                name: format!("f{}", i + 1),
                lo,
                hi,
            });
        }
        // snap the lowest floor to the lowest room so the ini has a number
        if let Some(f) = floors.first_mut() {
            f.lo = stage
                .rooms
                .iter()
                .map(|r| r.bbmin.y)
                .fold(f32::MAX, f32::min)
                .floor();
        }
        let mut out = Floors {
            floors,
            pins: BTreeMap::new(),
        };
        for r in &stage.rooms {
            let crossed: Vec<String> = out
                .floors
                .iter()
                .filter(|f| {
                    let f_hi = f.hi.unwrap_or(f32::INFINITY);
                    r.bbmin.y < f_hi && r.bbmax.y > f.lo
                })
                .map(|f| f.name.clone())
                .collect();
            if crossed.len() > 1 {
                out.pins.insert(r.id, crossed);
            }
        }
        out
    }

    /// Which floor indexes a room shows on.
    pub fn floors_of(&self, room: &Room) -> Vec<usize> {
        if let Some(names) = self.pins.get(&room.id) {
            return self
                .floors
                .iter()
                .enumerate()
                .filter(|(_, f)| names.contains(&f.name))
                .map(|(i, _)| i)
                .collect();
        }
        let y = room.mid_y();
        self.floors
            .iter()
            .enumerate()
            .filter(|(_, f)| f.contains(y))
            .map(|(i, _)| i)
            .collect()
    }

    pub fn on_floor(&self, room: &Room, idx: usize) -> bool {
        self.floors_of(room).contains(&idx)
    }

    /// Whether one tile of `room` draws on floor `idx`: a pinned room's
    /// tiles all follow the pin; otherwise the tile's own height decides,
    /// so a ramp room shows the part of itself that is on this floor.
    pub fn tile_on_floor(&self, room: &Room, tile_y: f32, idx: usize) -> bool {
        if self.pins.contains_key(&room.id) {
            return self.on_floor(room, idx);
        }
        self.floor_at(tile_y) == Some(idx)
    }

    /// Floor index for a point in the world, by y. Used to place chrs and
    /// pads, which have no bbox to straddle with.
    pub fn floor_at(&self, y: f32) -> Option<usize> {
        self.floors.iter().position(|f| f.contains(y))
    }

    /// Move the boundary *below* floor `idx` by `dy`. Floor 0's lower bound
    /// is the stage's floor and does not move; moving a boundary moves the
    /// floor below's `hi` too, so the ranges stay contiguous.
    pub fn nudge_lo(&mut self, idx: usize, dy: f32) {
        if idx == 0 || idx >= self.floors.len() {
            return;
        }
        let lo = self.floors[idx].lo + dy;
        self.floors[idx].lo = lo;
        self.floors[idx - 1].hi = Some(lo);
    }

    /// Move the boundary *above* floor `idx` by `dy`.
    pub fn nudge_hi(&mut self, idx: usize, dy: f32) {
        if idx + 1 >= self.floors.len() {
            return;
        }
        self.nudge_lo(idx + 1, dy);
    }

    pub fn to_ini_section(&self, stage: &str) -> String {
        let mut s = String::new();
        let _ = writeln!(s, "[{stage}]");
        for f in &self.floors {
            let lo = if f.lo.is_finite() {
                format!("{}", f.lo.round() as i64)
            } else {
                String::new()
            };
            let hi = f.hi.map(|h| format!("{}", h.round() as i64)).unwrap_or_default();
            let _ = writeln!(s, "floor.{} = {lo}:{hi}", f.name);
        }
        for (room, names) in &self.pins {
            let _ = writeln!(s, "room.0x{room:02x} = {}", names.join(","));
        }
        s
    }

    /// Parse the section for `stage` out of an ini text. `None` when the
    /// stage has no section.
    pub fn from_ini(text: &str, stage: &str) -> Option<Floors> {
        let mut in_section = false;
        let mut found = false;
        let mut out = Floors::default();
        for raw in text.lines() {
            let line = raw.split(';').next().unwrap_or("").trim();
            if line.is_empty() {
                continue;
            }
            if let Some(name) = line.strip_prefix('[').and_then(|l| l.strip_suffix(']')) {
                in_section = name.trim() == stage;
                found |= in_section;
                continue;
            }
            if !in_section {
                continue;
            }
            let Some((k, v)) = line.split_once('=') else { continue };
            let (k, v) = (k.trim(), v.trim());
            if let Some(name) = k.strip_prefix("floor.") {
                let (lo, hi) = v.split_once(':').unwrap_or((v, ""));
                let lo = lo.trim().parse().unwrap_or(f32::NEG_INFINITY);
                let hi = hi.trim().parse().ok();
                out.floors.push(Floor {
                    name: name.to_string(),
                    lo,
                    hi,
                });
            } else if let Some(room) = k.strip_prefix("room.") {
                let id = parse_num(room);
                if let Some(id) = id {
                    out.pins
                        .insert(id, v.split(',').map(|s| s.trim().to_string()).collect());
                }
            }
        }
        found.then_some(out)
    }
}

fn parse_num(s: &str) -> Option<u16> {
    let s = s.trim();
    if let Some(h) = s.strip_prefix("0x") {
        u16::from_str_radix(h, 16).ok()
    } else {
        s.parse().ok()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::stage::fake_stage;

    #[test]
    fn guess_finds_two_floors_and_pins_the_stairwell() {
        let st = fake_stage();
        let f = Floors::guess(&st);
        assert_eq!(f.floors.len(), 2, "{f:?}");
        assert_eq!(f.pins.get(&0x06).map(|v| v.len()), Some(2));
        assert!(f.on_floor(st.room(0x01).unwrap(), 0));
        assert!(!f.on_floor(st.room(0x01).unwrap(), 1));
        assert!(f.on_floor(st.room(0x07).unwrap(), 1));
    }

    #[test]
    fn ini_round_trips() {
        let st = fake_stage();
        let f = Floors::guess(&st);
        let text = f.to_ini_section("fake");
        let back = Floors::from_ini(&text, "fake").unwrap();
        assert_eq!(back.floors.len(), f.floors.len());
        assert_eq!(back.pins, f.pins);
        assert!(Floors::from_ini(&text, "villa").is_none());
    }

    #[test]
    fn nudging_keeps_ranges_contiguous() {
        let mut f = Floors::guess(&fake_stage());
        let before = f.floors[1].lo;
        f.nudge_lo(1, 25.0);
        assert_eq!(f.floors[1].lo, before + 25.0);
        assert_eq!(f.floors[0].hi, Some(before + 25.0));
    }
}
