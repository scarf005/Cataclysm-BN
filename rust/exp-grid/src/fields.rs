//! One turn of what lies on the squares of a map and changes by itself: fire, smoke, gas, sparks.
//!
//! The map is a set of blocks of 12 × 12 squares that the caller hands over as they are asked for.
//! A turn changes the fields of the blocks in place and lists what else has to happen to the map,
//! such as a floor that burnt away. Nothing here knows a game, so any engine can call it. The same
//! blocks, rules and seed always give the same result.

pub mod ffi;
mod fire;
mod sparks;
mod spread;

use std::collections::{BTreeSet, HashMap, HashSet};

/// The squares along one side of a block.
pub const SIDE: i32 = 12;
/// The squares of a block, in the order `y * SIDE + x`.
pub const SQUARES: usize = (SIDE * SIDE) as usize;
/// The highest level of the map, and how far down the lowest one is.
const HIGHEST: i32 = 10;
const LOWEST: i32 = -10;

const MINUTE: i32 = 60;
const DAY: i32 = 24 * 60 * MINUTE;

/// The eight squares around one, row by row.
const AROUND: [(i32, i32); 8] = [
    (-1, -1),
    (0, -1),
    (1, -1),
    (-1, 0),
    (1, 0),
    (-1, 1),
    (0, 1),
    (1, 1),
];

/// What a square is like, as bits of a number.
pub mod square {
    /// Nothing walks through it.
    pub const BLOCKED: u32 = 1 << 0;
    /// Gas passes it even so.
    pub const PERMEABLE: u32 = 1 << 1;
    pub const WATER: u32 = 1 << 2;
    /// Nothing holds up what is on it.
    pub const NO_FLOOR: u32 = 1 << 3;
    /// Heavy gas sinks through it.
    pub const OPEN_BELOW: u32 = 1 << 4;
    pub const PIT: u32 = 1 << 5;
    /// A fire in it stays in it.
    pub const CONTAINER: u32 = 1 << 6;
    /// Whether the terrain burns, burns slowly or burns down to ashes.
    pub const TERRAIN_BURNS: u32 = 1 << 7;
    pub const TERRAIN_SLOW: u32 = 1 << 8;
    pub const TERRAIN_ASHES: u32 = 1 << 9;
    /// The same of the furniture.
    pub const FURNITURE_BURNS: u32 = 1 << 10;
    pub const FURNITURE_SLOW: u32 = 1 << 11;
    pub const FURNITURE_ASHES: u32 = 1 << 12;
    pub const TERRAIN_FUNGUS: u32 = 1 << 13;
    pub const FURNITURE_FUNGUS: u32 = 1 << 14;
    /// Something on it burns.
    pub const FUEL_ITEMS: u32 = 1 << 15;

    pub(crate) const TERRAIN_FIRE: u32 = TERRAIN_BURNS | TERRAIN_SLOW | TERRAIN_ASHES;
    pub(crate) const FURNITURE_FIRE: u32 = FURNITURE_BURNS | FURNITURE_SLOW | FURNITURE_ASHES;
}

/// What a kind of field is like.
#[derive(Clone, Debug, Default)]
pub struct Kind {
    pub name: String,
    /// The turns in which half of the fields lose a level, or 0 for fields that last.
    pub half_life: i32,
    /// The chance in percent that a gas moves in a turn.
    pub spread: i32,
    /// The turns that a gas ages when it moves in the open.
    pub outdoor_aging: i32,
    /// The turns that the field ages in water each turn.
    pub water_aging: i32,
    pub strongest: i32,
    pub gas: bool,
    pub dangerous: bool,
    pub conducts: bool,
    /// A fire next to it turns it into fire.
    pub flammable: bool,
    /// Adding to a field of this kind makes it last longer instead of making it stronger.
    pub adds_time: bool,
    pub has_fire: bool,
    /// The kind that the field throws around itself.
    pub throws: Option<u16>,
    /// What each level does, from level 1.
    pub levels: Vec<Level>,
}

#[derive(Clone, Copy, Debug, Default)]
pub struct Level {
    /// One chance in this many to grow a level, in a turn when `upgrade_every` turns pass.
    pub upgrade_chance: i32,
    pub upgrade_every: i32,
    pub radiation: (i32, i32),
}

/// The kinds of a game. The ones that behave in their own way are found by name.
#[derive(Debug, Default)]
pub struct Rules {
    kinds: Vec<Kind>,
    special: Special,
}

#[derive(Clone, Copy, Debug, Default)]
struct Special {
    fire: Option<u16>,
    web: Option<u16>,
    puddles: [Option<u16>; 2],
    electricity: Option<u16>,
    fire_vent: Option<u16>,
    flame_burst: Option<u16>,
    incendiary: Option<u16>,
    gas_remover: Option<u16>,
    shock_vent: Option<u16>,
    acid_vent: Option<u16>,
    push_items: Option<u16>,
    bees: Option<u16>,
    fungicidal_gas: Option<u16>,
    /// The kinds that kill a swarm on their square.
    smoking_out: [Option<u16>; 18],
}

impl Rules {
    pub fn new(kinds: Vec<Kind>) -> Self {
        let find = |name: &str| {
            let at = kinds.iter().position(|kind| kind.name == name)?;
            u16::try_from(at).ok()
        };
        let special = Special {
            fire: find("fd_fire"),
            web: find("fd_web"),
            puddles: ["fd_water", "fd_soapy_water"].map(find),
            electricity: find("fd_electricity"),
            fire_vent: find("fd_fire_vent"),
            flame_burst: find("fd_flame_burst"),
            incendiary: find("fd_incendiary"),
            gas_remover: find("fd_gas_remover"),
            shock_vent: find("fd_shock_vent"),
            acid_vent: find("fd_acid_vent"),
            push_items: find("fd_push_items"),
            bees: find("fd_bees"),
            fungicidal_gas: find("fd_fungicidal_gas"),
            smoking_out: [
                "fd_web",
                "fd_fire",
                "fd_smoke",
                "fd_toxic_gas",
                "fd_tear_gas",
                "fd_relax_gas",
                "fd_nuke_gas",
                "fd_gas_vent",
                "fd_smoke_vent",
                "fd_fungicidal_gas",
                "fd_insecticidal_gas",
                "fd_fire_vent",
                "fd_flame_burst",
                "fd_electricity",
                "fd_fatigue",
                "fd_shock_vent",
                "fd_plasma",
                "fd_laser",
            ]
            .map(find),
        };
        Self { kinds, special }
    }

    fn kind(&self, kind: u16) -> &Kind {
        &self.kinds[usize::from(kind)]
    }
}

/// A field on a square.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Field {
    pub kind: u16,
    /// At least 1, also for a field that is out.
    pub level: i32,
    /// In turns. 0 marks a field that was just made and does nothing yet.
    pub age: i32,
    /// A field that is out stays until it is looked at again.
    pub alive: bool,
    /// Sparks that already ran through a conductor do not do it again.
    pub conducted: bool,
    /// What the caller knows about the square for this field: for a fire, the turns that the items
    /// which it burns this turn feed it, and for a field that pushes items, how many wait.
    pub feed: f32,
}

impl Field {
    pub(crate) fn new(kind: u16, level: i32, age: i32) -> Self {
        Self {
            kind,
            level,
            age,
            alive: level > 0,
            conducted: false,
            feed: 0.0,
        }
    }
}

/// A block as the turn works on it.
#[derive(Clone, Debug)]
pub struct Block {
    pub facts: [u32; SQUARES],
    /// The fields of each square, in the order of their kinds.
    pub fields: Vec<Vec<Field>>,
    /// The squares that have fields, in the order in which they are processed.
    pub order: Vec<u8>,
    listed: [bool; SQUARES],
    /// The squares whose fields the caller has to take back.
    pub changed: [bool; SQUARES],
    /// Whether time passes here. A field that reaches such a block takes part in the same turn.
    pub active: bool,
}

impl Default for Block {
    fn default() -> Self {
        Self {
            facts: [0; SQUARES],
            fields: vec![Vec::new(); SQUARES],
            order: Vec::new(),
            listed: [false; SQUARES],
            changed: [false; SQUARES],
            active: false,
        }
    }
}

impl Block {
    /// Puts a field on a square as it is, for a caller that hands over a block.
    pub fn place(&mut self, square: usize, field: Field) {
        self.list(square);
        let fields = &mut self.fields[square];
        match fields.binary_search_by_key(&field.kind, |field| field.kind) {
            Ok(at) => fields[at] = field,
            Err(at) => fields.insert(at, field),
        }
    }

    fn list(&mut self, square: usize) {
        if !self.listed[square] {
            self.listed[square] = true;
            self.order.push(square as u8);
        }
    }
}

/// Where a block is: x and y count blocks, z counts levels. A turn goes through them in this order.
pub type BlockPos = [i32; 3];

/// The map that a turn reads.
pub trait Ground {
    /// The block at a place, if the caller has one. It is asked for once a turn. `due` says that
    /// the turn processes it, so the fuel of its fires has to be known.
    fn load(&mut self, at: BlockPos, due: bool) -> Option<Block>;
}

/// What the turn does to a square besides its fields.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Effect {
    /// The terrain is now bare dirt.
    TerrainToDirt,
    FurnitureGone,
    FurnitureToAsh,
    Radiation(i32),
    /// One item that waits to be pushed moves to another square.
    Push(BlockPos, usize),
}

#[derive(Clone, Copy, Debug)]
pub struct Clock {
    /// The turn of the calendar.
    pub turn: i32,
    /// How many turns this one stands for.
    pub turns: i32,
}

/// A square of a block.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct At {
    block: usize,
    square: usize,
}

struct World<'a> {
    ground: &'a mut dyn Ground,
    rules: &'a Rules,
    clock: Clock,
    seed: u64,
    listed: HashSet<BlockPos>,
    /// The blocks that the turn still has to process, and the one that it is at.
    queue: BTreeSet<BlockPos>,
    current: BlockPos,
    index: HashMap<BlockPos, Option<usize>>,
    blocks: Vec<(BlockPos, Block)>,
    effects: Vec<(BlockPos, usize, Effect)>,
}

/// The numbers that chance takes. A splitmix64 sequence.
struct Dice(u64);

impl Dice {
    fn next(&mut self) -> u64 {
        self.0 = self.0.wrapping_add(0x9e37_79b9_7f4a_7c15);
        let mut value = self.0;
        value = (value ^ (value >> 30)).wrapping_mul(0xbf58_476d_1ce4_e5b9);
        value = (value ^ (value >> 27)).wrapping_mul(0x94d0_49bb_1331_11eb);
        value ^ (value >> 31)
    }

    /// From `low` to `high`, both included.
    fn range(&mut self, low: i32, high: i32) -> i32 {
        if high <= low {
            return low;
        }
        let span = (i64::from(high) - i64::from(low) + 1) as u64;
        low + (self.next() % span) as i32
    }

    /// True once in `chance` times. Always for 1 or less.
    fn one_in(&mut self, chance: i32) -> bool {
        chance <= 1 || self.range(0, chance - 1) == 0
    }

    /// A whole number near `value` that is `value` on average.
    fn round(&mut self, value: f32) -> i32 {
        let whole = value.floor();
        let part = value - whole;
        whole as i32
            + i32::from((self.next() >> 40) as f32 / (1u64 << 24) as f32 <= part && part > 0.0)
    }
}

impl World<'_> {
    fn block(&mut self, at: BlockPos) -> Option<usize> {
        if let Some(&found) = self.index.get(&at) {
            return found;
        }
        let found = self
            .ground
            .load(at, self.listed.contains(&at))
            .map(|block| {
                if block.active && at > self.current {
                    self.queue.insert(at);
                }
                self.blocks.push((at, block));
                self.blocks.len() - 1
            });
        self.index.insert(at, found);
        found
    }

    /// The square a few squares and levels away, if the map has it.
    fn near(&mut self, from: At, (dx, dy): (i32, i32), dz: i32) -> Option<At> {
        let square = from.square as i32;
        let (x, y) = (square % SIDE + dx, square / SIDE + dy);
        let [bx, by, bz] = self.blocks[from.block].0;
        let (ox, oy) = (x.div_euclid(SIDE), y.div_euclid(SIDE));
        let block = if ox == 0 && oy == 0 && dz == 0 {
            from.block
        } else {
            self.block([bx + ox, by + oy, bz + dz])?
        };
        Some(At {
            block,
            square: (y.rem_euclid(SIDE) * SIDE + x.rem_euclid(SIDE)) as usize,
        })
    }

    fn level(&self, at: At) -> i32 {
        self.blocks[at.block].0[2]
    }

    fn facts(&self, at: At) -> u32 {
        self.blocks[at.block].1.facts[at.square]
    }

    fn is(&self, at: At, bits: u32) -> bool {
        self.facts(at) & bits != 0
    }

    fn fields(&self, at: At) -> &[Field] {
        &self.blocks[at.block].1.fields[at.square]
    }

    fn find(&self, at: At, kind: Option<u16>) -> Option<Field> {
        let kind = kind?;
        self.fields(at)
            .iter()
            .find(|field| field.kind == kind)
            .copied()
    }

    /// Changes a field that is there.
    fn change(&mut self, at: At, kind: Option<u16>, with: impl FnOnce(&mut Field)) -> bool {
        let block = &mut self.blocks[at.block].1;
        let Some(field) = kind.and_then(|kind| {
            let fields = &mut block.fields[at.square];
            fields.iter_mut().find(|field| field.kind == kind)
        }) else {
            return false;
        };
        with(field);
        block.changed[at.square] = true;
        true
    }

    /// Sets the level of a field. 0 and less puts it out.
    fn set_level(&mut self, at: At, kind: Option<u16>, level: i32) {
        let strongest = kind.map_or(1, |kind| self.rules.kind(kind).strongest);
        self.change(at, kind, |field| {
            field.alive = level > 0;
            field.level = level.clamp(1, strongest.max(1));
        });
    }

    fn set_age(&mut self, at: At, kind: Option<u16>, age: i32) {
        self.change(at, kind, |field| field.age = age);
    }

    fn add_age(&mut self, at: At, kind: Option<u16>, turns: i32) {
        self.change(at, kind, |field| {
            field.age = field.age.saturating_add(turns)
        });
    }

    /// Adds a field to a square. A field of the same kind that is there grows stronger or lasts
    /// longer, as its kind says. Returns whether the field is new.
    fn add(&mut self, at: At, kind: Option<u16>, level: i32, age: i32) -> bool {
        let Some(kind) = kind else {
            return false;
        };
        let rules = self.rules;
        let found = rules.kind(kind);
        let electricity = rules.special.electricity == Some(kind);
        if let Some(old) = self.find(at, Some(kind)) {
            // A new discharge from outside runs through a conductor again.
            if electricity && age <= 0 && old.conducted {
                self.change(at, Some(kind), |field| {
                    field.conducted = false;
                    field.age = age;
                });
            }
            if !found.adds_time {
                self.set_level(at, Some(kind), old.level + level);
            } else if age < found.half_life {
                self.add_age(at, Some(kind), age - found.half_life);
            }
            return false;
        }
        let block = &mut self.blocks[at.block].1;
        let level = level.clamp(1, found.strongest.max(1));
        block.place(at.square, Field::new(kind, level, age));
        block.changed[at.square] = true;
        true
    }

    fn remove(&mut self, at: At, kind: u16) {
        let block = &mut self.blocks[at.block].1;
        block.fields[at.square].retain(|field| field.kind != kind);
        block.changed[at.square] = true;
    }

    fn effect(&mut self, at: At, effect: Effect) {
        let lost = match effect {
            Effect::TerrainToDirt => square::TERRAIN_FIRE | square::TERRAIN_FUNGUS,
            Effect::FurnitureGone | Effect::FurnitureToAsh => {
                square::FURNITURE_FIRE | square::FURNITURE_FUNGUS
            }
            Effect::Radiation(_) | Effect::Push(..) => 0,
        };
        self.blocks[at.block].1.facts[at.square] &= !lost;
        self.effects
            .push((self.blocks[at.block].0, at.square, effect));
    }

    /// Whether `every` turns have passed within this turn.
    fn passed(&self, every: i32) -> bool {
        let Clock { turn, turns } = self.clock;
        every > 0 && turn / every != (turn - turns) / every
    }

    /// The chance of one field, which no other field shares.
    fn dice(&self, at: At, kind: u16) -> Dice {
        let [x, y, z] = self.blocks[at.block].0;
        let mut dice = Dice(self.seed);
        for part in [x, y, z, at.square as i32, i32::from(kind)] {
            dice.0 = dice.next() ^ part as u64;
        }
        dice
    }

    /// Processes the fields of one square. Returns whether fire was among them.
    fn square(&mut self, at: At) -> bool {
        if self.fields(at).is_empty() {
            return false;
        }
        self.blocks[at.block].1.changed[at.square] = true;
        let mut burning = false;
        let mut next = 0;
        // A field may add others to its own square. Those of a later kind are looked at, too.
        while let Some(field) = self.fields(at).iter().find(|f| f.kind >= next).copied() {
            next = field.kind + 1;
            if !field.alive {
                self.remove(at, field.kind);
                continue;
            }
            burning |= self.rules.kind(field.kind).has_fire;
            self.field(at, field);
        }
        burning
    }

    fn field(&mut self, at: At, field: Field) {
        let rules = self.rules;
        let id = field.kind;
        let kind = Some(id);
        let found = rules.kind(id);
        let mut dice = self.dice(at, id);
        // A field that was just made only ages.
        let fresh = field.age == 0;

        let level = kind_level(found, field.level);
        if !fresh
            && level.upgrade_chance > 0
            && dice.one_in(level.upgrade_chance)
            && self.passed(level.upgrade_every)
        {
            self.set_level(at, kind, field.level + 1);
        }
        let ground = self.facts(at);
        if ground & square::WATER != 0 {
            self.add_age(at, kind, found.water_aging);
        }
        if !fresh {
            let special = rules.special;
            if kind == special.fire {
                self.fire(at, &mut dice);
            }
            if found.gas && found.spread > 0 {
                self.gas(at, id, &mut dice);
            }
            if kind == special.fungicidal_gas {
                self.fungicide(at, id, &mut dice);
            }
            if kind == special.electricity {
                self.electricity(at, &mut dice);
            }
            self.device(at, id, &mut dice);
            let now = self.find(at, kind);
            let level = now.map_or_else(Level::default, |now| kind_level(found, now.level));
            let (low, high) = level.radiation;
            if high > 0 {
                let dose = dice.range(low, high);
                self.effect(at, Effect::Radiation(dose));
            }
            self.throw(at, id);
        }
        self.decay(at, id, &mut dice);
    }

    /// Ages a field and lets half of those of its half-life lose a level.
    fn decay(&mut self, at: At, id: u16, dice: &mut Dice) {
        let kind = Some(id);
        self.add_age(at, kind, self.clock.turns);
        let half_life = self.rules.kind(id).half_life;
        let Some(field) = self.find(at, kind) else {
            return;
        };
        if half_life > 0
            && field.age > 0
            && dice.range(1, field.age) + dice.range(1, field.age) > half_life
        {
            self.set_age(at, kind, 0);
            self.set_level(at, kind, field.level - 1);
        }
        if self.find(at, kind).is_some_and(|field| !field.alive) {
            self.remove(at, id);
        }
    }
}

fn kind_level(kind: &Kind, level: i32) -> Level {
    let at = usize::try_from(level - 1).unwrap_or(0);
    kind.levels
        .get(at)
        .or(kind.levels.last())
        .copied()
        .unwrap_or_default()
}

/// A block that the turn read, with what it did to it.
pub struct Outcome {
    pub blocks: Vec<(BlockPos, Block)>,
    pub effects: Vec<(BlockPos, usize, Effect)>,
    /// The blocks that were processed, and whether fire was on each.
    pub processed: Vec<(BlockPos, bool)>,
}

/// Processes one turn of the listed blocks, which are those with fields, and of the active blocks
/// that their fields reach before the turn has passed them.
pub fn turn(
    ground: &mut dyn Ground,
    (rules, clock, seed): (&Rules, Clock, u64),
    due: &[BlockPos],
) -> Outcome {
    let mut world = World {
        ground,
        rules,
        clock,
        seed,
        listed: due.iter().copied().collect(),
        queue: due.iter().copied().collect(),
        current: [i32::MIN; 3],
        index: HashMap::new(),
        blocks: Vec::new(),
        effects: Vec::new(),
    };
    let mut processed = Vec::new();
    while let Some(at) = world.queue.pop_first() {
        world.current = at;
        let Some(block) = world.block(at) else {
            continue;
        };
        // Squares that get fields while the block is processed wait for the next turn.
        let order = world.blocks[block].1.order.clone();
        let burning = order.into_iter().fold(false, |burning, square| {
            let square = usize::from(square);
            world.square(At { block, square }) || burning
        });
        processed.push((at, burning));
    }
    Outcome {
        blocks: world.blocks,
        effects: world.effects,
        processed,
    }
}

#[cfg(test)]
mod tests;
