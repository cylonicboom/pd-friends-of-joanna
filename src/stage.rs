//! The stage catalog as the TUI sees it: what `list rooms`, `list pads` and
//! the `state` poll will hand over once those verbs exist on the pd side.
//!
//! STATUS: the pd verbs are not built yet (board card for the TUI). Shapes
//! here are what the map needs; the serde names are the proposal for the
//! JSON pd will emit. `--fake` fills them from [`fake_stage`] so the widget
//! can be built and looked at before the verbs land.
//!
//! Coordinates are pd's: x/z is the floor plane, y is up. The map draws
//! x across and z down (so the picture matches the overlay's pad window).

use serde::{Deserialize, Serialize};

#[derive(Debug, Clone, Copy, PartialEq, Serialize, Deserialize, Default)]
pub struct V3 {
    pub x: f32,
    pub y: f32,
    pub z: f32,
}

impl V3 {
    pub const fn new(x: f32, y: f32, z: f32) -> Self {
        Self { x, y, z }
    }
}

/// One collision tile: a floor polygon on the x/z plane at about height `y`.
/// This is what `Show tiles` draws in the overlay; the map fills them.
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Tile {
    pub y: f32,
    /// Vertices as `[x, z]`, in order round the polygon.
    pub v: Vec<[f32; 2]>,
}

/// One room: `g_Rooms[n]` bbox plus its tiles. pd has no floor concept and
/// neither does the TUI: the map colours tiles by height (see `height.rs`).
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Room {
    pub id: u16,
    pub bbmin: V3,
    pub bbmax: V3,
    #[serde(default)]
    pub tiles: Vec<Tile>,
}

impl Room {
    pub fn mid_y(&self) -> f32 {
        (self.bbmin.y + self.bbmax.y) * 0.5
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Pad {
    pub id: u16,
    pub pos: V3,
    pub room: u16,
}

/// What a chr is doing, as the `state` poll reports it. Vanilla's action
/// names; the TUI shows them, it does not interpret them.
#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
pub enum Act {
    Stand,
    GoPos,
    Patrol,
    Attack,
    Dead,
    Other(String),
}

impl Act {
    pub fn label(&self) -> &str {
        match self {
            Act::Stand => "stand",
            Act::GoPos => "gopos",
            Act::Patrol => "patrol",
            Act::Attack => "attack",
            Act::Dead => "dead",
            Act::Other(s) => s,
        }
    }
}

/// Who owns a chr from the viewer's seat. `Mine` is the hook the campaign's
/// control model fills in; the TUI only draws it differently and lets
/// orders target it. What makes a pawn "mine" is not decided here.
#[derive(Debug, Clone, Copy, Serialize, Deserialize, PartialEq, Eq)]
pub enum Side {
    Me,
    Mine,
    Friend,
    Hostile,
    Neutral,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Chr {
    pub chrnum: u16,
    pub name: String,
    pub pos: V3,
    pub room: u16,
    pub act: Act,
    pub side: Side,
    /// pd's order state for this chr: `o` running orders, `w` holding.
    #[serde(default)]
    pub order: Option<char>,
}

#[derive(Debug, Clone, Serialize, Deserialize, Default)]
pub struct Stage {
    pub name: String,
    pub rooms: Vec<Room>,
    pub pads: Vec<Pad>,
    pub chrs: Vec<Chr>,
}

impl Stage {
    pub fn load(path: &std::path::Path) -> anyhow::Result<Stage> {
        let text = std::fs::read_to_string(path)?;
        Ok(serde_json::from_str(&text)?)
    }

    /// Drop a few made-up chrs onto real pads so a loaded stage has
    /// something to select and order around before the `state` poll exists.
    pub fn with_fake_chrs(mut self) -> Stage {
        if !self.pads.is_empty() {
            let n = self.pads.len();
            let picks = [
                (0usize, "player 1", Act::Stand, Side::Me),
                (3, "player 2", Act::Stand, Side::Friend),
                (7, "pawn a", Act::GoPos, Side::Mine),
                (12, "pawn b", Act::Stand, Side::Mine),
                (20, "guard", Act::Patrol, Side::Hostile),
                (33, "guard", Act::Patrol, Side::Hostile),
                (41, "guard", Act::Stand, Side::Hostile),
                (58, "guard", Act::Attack, Side::Hostile),
                (64, "scientist", Act::Stand, Side::Neutral),
                (71, "guard", Act::Dead, Side::Hostile),
            ];
            for (i, (pi, name, act, side)) in picks.iter().enumerate() {
                let p = &self.pads[(pi * 7) % n];
                self.chrs.push(Chr {
                    chrnum: i as u16,
                    name: name.to_string(),
                    pos: V3::new(p.pos.x + 15.0, p.pos.y, p.pos.z + 10.0),
                    room: p.room,
                    act: act.clone(),
                    side: *side,
                    order: None,
                });
            }
        }
        self
    }

    pub fn room(&self, id: u16) -> Option<&Room> {
        self.rooms.iter().find(|r| r.id == id)
    }

    /// Bounding box of every room, on the floor plane: (minx, minz, maxx, maxz).
    pub fn extent(&self) -> (f32, f32, f32, f32) {
        let mut e = (f32::MAX, f32::MAX, f32::MIN, f32::MIN);
        for r in &self.rooms {
            e.0 = e.0.min(r.bbmin.x);
            e.1 = e.1.min(r.bbmin.z);
            e.2 = e.2.max(r.bbmax.x);
            e.3 = e.3.max(r.bbmax.z);
        }
        if self.rooms.is_empty() {
            (0.0, 0.0, 1.0, 1.0)
        } else {
            e
        }
    }
}

/// A stage that looks enough like a two-storey building with a stairwell to
/// exercise stacked layers, a tall room, pads and a handful of chrs. Nothing
/// here is a real stage's geometry; the numbers are made up.
pub fn fake_stage() -> Stage {
    let r = |id: u16, x0: f32, z0: f32, x1: f32, z1: f32, y0: f32, y1: f32| Room {
        id,
        bbmin: V3::new(x0, y0, z0),
        bbmax: V3::new(x1, y1, z1),
        tiles: vec![Tile {
            y: y0,
            v: vec![[x0, z0], [x1, z0], [x1, z1], [x0, z1]],
        }],
    };
    // ground floor y 0..280, upper floor y 300..580, stairwell 0..580
    let rooms = vec![
        r(0x01, 0.0, 0.0, 600.0, 400.0, 0.0, 280.0),     // lobby
        r(0x02, 600.0, 0.0, 900.0, 250.0, 0.0, 280.0),   // front desk
        r(0x03, 600.0, 250.0, 900.0, 400.0, 0.0, 280.0), // security
        r(0x04, 0.0, 400.0, 350.0, 800.0, 0.0, 280.0),   // garage
        r(0x05, 350.0, 400.0, 900.0, 800.0, 0.0, 280.0), // loading bay
        r(0x06, 900.0, 0.0, 1100.0, 800.0, 0.0, 580.0),  // stairwell, straddles
        r(0x07, 0.0, 0.0, 500.0, 400.0, 300.0, 580.0),   // offices
        r(0x08, 500.0, 0.0, 900.0, 400.0, 300.0, 580.0), // server room
        r(0x09, 0.0, 400.0, 900.0, 800.0, 300.0, 580.0), // open plan
        r(0x0a, 1100.0, 200.0, 1400.0, 600.0, 300.0, 580.0), // roof access
    ];
    let p = |id: u16, x: f32, y: f32, z: f32, room: u16| Pad {
        id,
        pos: V3::new(x, y, z),
        room,
    };
    let pads = vec![
        p(0x00, 80.0, 0.0, 60.0, 0x01),
        p(0x01, 300.0, 0.0, 200.0, 0x01),
        p(0x02, 520.0, 0.0, 340.0, 0x01),
        p(0x03, 750.0, 0.0, 120.0, 0x02),
        p(0x04, 750.0, 0.0, 330.0, 0x03),
        p(0x05, 150.0, 0.0, 600.0, 0x04),
        p(0x06, 600.0, 0.0, 600.0, 0x05),
        p(0x07, 1000.0, 0.0, 100.0, 0x06),
        p(0x08, 1000.0, 300.0, 700.0, 0x06),
        p(0x09, 200.0, 300.0, 200.0, 0x07),
        p(0x0a, 700.0, 300.0, 200.0, 0x08),
        p(0x0b, 450.0, 300.0, 600.0, 0x09),
        p(0x0c, 1250.0, 300.0, 400.0, 0x0a),
    ];
    let c =
        |chrnum: u16, name: &str, x: f32, y: f32, z: f32, room: u16, act: Act, side: Side| Chr {
            chrnum,
            name: name.to_string(),
            pos: V3::new(x, y, z),
            room,
            act,
            side,
            order: None,
        };
    let chrs = vec![
        c(
            0x00,
            "player 1",
            120.0,
            0.0,
            90.0,
            0x01,
            Act::Stand,
            Side::Me,
        ),
        c(
            0x01,
            "player 2",
            160.0,
            0.0,
            130.0,
            0x01,
            Act::Stand,
            Side::Friend,
        ),
        c(
            0x10,
            "pawn a",
            340.0,
            0.0,
            230.0,
            0x01,
            Act::GoPos,
            Side::Mine,
        ),
        c(
            0x11,
            "pawn b",
            560.0,
            0.0,
            560.0,
            0x05,
            Act::Stand,
            Side::Mine,
        ),
        c(
            0x20,
            "guard",
            760.0,
            0.0,
            300.0,
            0x03,
            Act::Patrol,
            Side::Hostile,
        ),
        c(
            0x21,
            "guard",
            980.0,
            0.0,
            180.0,
            0x06,
            Act::Patrol,
            Side::Hostile,
        ),
        c(
            0x22,
            "guard",
            650.0,
            300.0,
            150.0,
            0x08,
            Act::Stand,
            Side::Hostile,
        ),
        c(
            0x23,
            "guard",
            1230.0,
            300.0,
            450.0,
            0x0a,
            Act::Attack,
            Side::Hostile,
        ),
        c(
            0x30,
            "civilian",
            250.0,
            300.0,
            650.0,
            0x09,
            Act::Stand,
            Side::Neutral,
        ),
        c(
            0x24,
            "guard",
            420.0,
            0.0,
            700.0,
            0x05,
            Act::Dead,
            Side::Hostile,
        ),
    ];
    Stage {
        name: "fake".into(),
        rooms,
        pads,
        chrs,
    }
}
