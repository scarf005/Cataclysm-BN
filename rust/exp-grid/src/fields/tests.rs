use super::*;

const KINDS: [&str; 6] = [
    "fd_fire",
    "fd_water",
    "fd_fuel",
    "fd_smoke",
    "fd_electricity",
    "fd_blood",
];

fn kind(name: &str) -> u16 {
    KINDS.iter().position(|&found| found == name).unwrap() as u16
}

fn rules() -> Rules {
    let kinds = KINDS.map(|name| Kind {
        name: name.to_string(),
        strongest: 3,
        has_fire: name == "fd_fire",
        flammable: name == "fd_fuel",
        conducts: name == "fd_water",
        gas: name == "fd_smoke",
        spread: if name == "fd_smoke" { 100 } else { 0 },
        half_life: match name {
            "fd_smoke" => 0,
            "fd_blood" => 100,
            _ => 100_000,
        },
        ..Kind::default()
    });
    Rules::new(kinds.into())
}

/// Blocks around the origin, with the fields that a turn left on them.
#[derive(Default)]
struct Map {
    blocks: HashMap<BlockPos, Block>,
    loaded: Vec<BlockPos>,
}

impl Map {
    /// All squares with the same facts.
    fn new(facts: u32) -> Self {
        let mut map = Self::default();
        for x in -1..=1 {
            for y in -1..=1 {
                for z in -1..=1 {
                    let block = Block {
                        facts: [facts; SQUARES],
                        active: true,
                        ..Block::default()
                    };
                    map.blocks.insert([x, y, z], block);
                }
            }
        }
        map
    }

    fn put(&mut self, square: usize, name: &str, level: i32) {
        let block = self.blocks.get_mut(&HOME).unwrap();
        block.place(square, Field::new(kind(name), level, 1));
    }

    fn alive(&self, name: &str) -> impl Iterator<Item = &Field> {
        let wanted = kind(name);
        let fields = self.blocks.values().flat_map(|block| &block.fields);
        fields
            .flatten()
            .filter(move |f| f.kind == wanted && f.alive)
    }

    fn count(&self, name: &str) -> usize {
        self.alive(name).count()
    }

    fn levels(&self, name: &str) -> i32 {
        self.alive(name).map(|field| field.level).sum()
    }

    fn run(&mut self, turns: i32, seed: u64) -> Vec<Effect> {
        let rules = rules();
        let mut effects = Vec::new();
        for turn in 1..=turns {
            let due: Vec<BlockPos> = self
                .blocks
                .iter()
                .filter(|(_, block)| !block.order.is_empty())
                .map(|(&at, _)| at)
                .collect();
            let clock = Clock { turn, turns: 1 };
            let chance = (&rules, clock, seed ^ (turn as u64) << 20);
            let outcome = super::turn(self, chance, &due);
            for (pos, mut block) in outcome.blocks {
                block
                    .order
                    .retain(|&s| !block.fields[usize::from(s)].is_empty());
                block.listed = [false; SQUARES];
                for &s in &block.order {
                    block.listed[usize::from(s)] = true;
                }
                block.changed = [false; SQUARES];
                self.blocks.insert(pos, block);
            }
            effects.extend(outcome.effects.iter().map(|&(_, _, effect)| effect));
        }
        effects
    }
}

impl Ground for Map {
    fn load(&mut self, at: BlockPos, _due: bool) -> Option<Block> {
        self.loaded.push(at);
        self.blocks.get(&at).cloned()
    }
}

/// A square in the middle of a block.
const MIDDLE: usize = 6 * 12 + 6;
const HOME: BlockPos = [0, 0, 0];

#[test]
fn fire_spreads_over_fuel_and_into_the_next_block() {
    let mut map = Map::new(square::TERRAIN_BURNS);
    map.put(MIDDLE, "fd_fire", 3);
    let effects = map.run(300, 7);
    assert!(map.count("fd_fire") > SQUARES);
    assert!(effects.contains(&Effect::TerrainToDirt));
}

#[test]
fn fire_stays_on_squares_that_do_not_burn_and_in_containers() {
    for facts in [0, square::TERRAIN_BURNS | square::CONTAINER] {
        let mut map = Map::new(facts);
        map.put(MIDDLE, "fd_fire", 1);
        map.run(100, 7);
        assert_eq!(map.count("fd_fire"), 1, "facts {facts}");
    }
}

#[test]
fn a_full_puddle_puts_a_fire_out_and_shrinks() {
    let mut map = Map::new(0);
    map.put(MIDDLE, "fd_fire", 3);
    map.put(MIDDLE, "fd_water", 3);
    map.run(1, 7);
    assert_eq!((map.count("fd_fire"), map.levels("fd_water")), (0, 2));
}

#[test]
fn fire_lights_spilled_fuel_next_to_it() {
    let mut map = Map::new(0);
    map.put(MIDDLE, "fd_fire", 1);
    map.put(MIDDLE + 1, "fd_fuel", 2);
    map.run(1, 7);
    assert_eq!((map.count("fd_fire"), map.count("fd_fuel")), (2, 0));
}

#[test]
fn fire_over_nothing_falls_a_level() {
    let mut map = Map::new(square::NO_FLOOR);
    map.put(MIDDLE, "fd_fire", 2);
    map.run(1, 7);
    let below = &map.blocks[&[0, 0, -1]];
    assert_eq!(below.fields[MIDDLE][0].kind, kind("fd_fire"));
}

#[test]
fn gas_drifts_without_getting_more_or_less() {
    let mut map = Map::new(0);
    map.put(MIDDLE, "fd_smoke", 3);
    map.put(MIDDLE + 1, "fd_smoke", 3);
    map.run(20, 7);
    assert_eq!((map.levels("fd_smoke"), map.count("fd_smoke")), (6, 6));
}

#[test]
fn walls_keep_gas_in_unless_it_passes_them() {
    for (facts, moves) in [
        (square::BLOCKED, false),
        (square::BLOCKED | square::PERMEABLE, true),
    ] {
        let mut map = Map::new(facts);
        map.put(MIDDLE, "fd_smoke", 3);
        map.run(5, 7);
        assert_eq!(map.count("fd_smoke") > 1, moves);
    }
}

#[test]
fn a_spark_fills_a_conductor() {
    let mut map = Map::new(0);
    for square in 0..36 {
        map.put(square, "fd_water", 3);
    }
    map.put(0, "fd_electricity", 3);
    map.run(1, 7);
    assert_eq!(map.count("fd_electricity"), 36);
}

#[test]
fn fields_of_a_half_life_mostly_go_within_it() {
    let left = (0..200)
        .filter(|&seed| {
            let mut map = Map::new(0);
            map.put(MIDDLE, "fd_blood", 1);
            map.run(100, seed);
            map.count("fd_blood") > 0
        })
        .count();
    // Each turn draws twice from 1 to the age, which halves the field before its half-life.
    assert!(left < 100, "{left}");
}

#[test]
fn the_same_seed_gives_the_same_turns() {
    let run = |seed| {
        let mut map = Map::new(square::TERRAIN_BURNS);
        map.put(MIDDLE, "fd_fire", 3);
        map.run(100, seed);
        [HOME, [1, 0, 0], [0, -1, 0]].map(|pos| map.blocks[&pos].fields.clone())
    };
    assert_eq!(run(3), run(3));
    assert_ne!(run(3), run(4));
}

#[test]
fn a_turn_reads_each_block_once() {
    let mut map = Map::new(square::TERRAIN_BURNS);
    map.put(0, "fd_fire", 3);
    map.put(1, "fd_fire", 3);
    let clock = Clock { turn: 1, turns: 1 };
    super::turn(&mut map, (&rules(), clock, 1), &[HOME]);
    let mut loaded = map.loaded.clone();
    loaded.sort_unstable();
    loaded.dedup();
    assert_eq!(loaded.len(), map.loaded.len());
}

#[test]
fn fields_that_reach_a_later_block_take_part_there_if_time_passes_in_it() {
    let processed = |active: bool| {
        let mut map = Map::new(square::TERRAIN_BURNS);
        map.blocks.get_mut(&[1, 0, 0]).unwrap().active = active;
        map.put(SIDE as usize - 1, "fd_fire", 3);
        (0..50)
            .filter(|&seed| {
                let clock = Clock { turn: 1, turns: 1 };
                let outcome = super::turn(&mut map, (&rules(), clock, seed), &[HOME]);
                outcome.processed.iter().any(|&(at, _)| at == [1, 0, 0])
            })
            .count()
    };
    assert_eq!((processed(true), processed(false)), (50, 0));
}
