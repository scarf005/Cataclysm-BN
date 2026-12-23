//! The C interface of `fields`, declared for C++ in `exp_fields.h`.

use super::{Block, BlockPos, Clock, Effect, Field, Ground, Kind, Level, Outcome, Rules, SQUARES};
use std::ffi::c_void;
use std::slice::from_raw_parts;

/// A kind of field. Matches `exp_field_kind`.
#[repr(C)]
pub struct KindIn {
    name: *const u8,
    name_length: usize,
    levels: *const LevelIn,
    level_count: usize,
    half_life: i32,
    spread: i32,
    outdoor_aging: i32,
    water_aging: i32,
    strongest: i32,
    /// The kind it throws, or -1.
    throws: i32,
    gas: bool,
    dangerous: bool,
    conducts: bool,
    flammable: bool,
    adds_time: bool,
    has_fire: bool,
}

/// Matches `exp_field_level`.
#[repr(C)]
pub struct LevelIn {
    upgrade_chance: i32,
    upgrade_every: i32,
    radiation_low: i32,
    radiation_high: i32,
}

/// A field of a square. Matches `exp_field`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct FieldIn {
    square: u8,
    alive: bool,
    conducted: bool,
    kind: u16,
    level: i32,
    age: i32,
    feed: f32,
}

/// Matches `exp_field_block`.
#[repr(C)]
pub struct BlockIn {
    facts: [u32; SQUARES],
    /// In the order in which the squares are processed, those of one square together.
    fields: *const FieldIn,
    field_count: usize,
    active: bool,
}

/// Matches `exp_field_request`.
#[repr(C)]
pub struct RequestIn {
    at: BlockPos,
    due: bool,
}

type Load = unsafe extern "C" fn(*mut c_void, *const RequestIn, *mut BlockIn) -> bool;

struct Caller {
    context: *mut c_void,
    load: Load,
}

impl Ground for Caller {
    fn load(&mut self, at: BlockPos, due: bool) -> Option<Block> {
        let mut given = BlockIn {
            facts: [0; SQUARES],
            fields: std::ptr::null(),
            field_count: 0,
            active: false,
        };
        // SAFETY: the caller of `exp_fields_turn` promises that `load` may be called with these.
        let request = RequestIn { at, due };
        if !unsafe { (self.load)(self.context, &request, &mut given) } {
            return None;
        }
        let mut block = Block {
            facts: given.facts,
            active: given.active,
            ..Block::default()
        };
        if given.field_count > 0 {
            // SAFETY: `load` filled in a list that lasts until it is called again.
            for found in unsafe { from_raw_parts(given.fields, given.field_count) } {
                let field = Field {
                    kind: found.kind,
                    level: found.level,
                    age: found.age,
                    alive: found.alive,
                    conducted: found.conducted,
                    feed: found.feed,
                };
                block.place(usize::from(found.square), field);
            }
        }
        Some(block)
    }
}

/// The fields that a square has after the turn. Matches `exp_field_square`.
#[repr(C)]
pub struct SquareOut {
    block: [i32; 3],
    square: u32,
    first: u32,
    count: u32,
}

/// Matches `exp_field_effect`. `what` is 0 for dirt, 1 for furniture gone, 2 for ash, 3 for
/// radiation of `dose`, and 4 for a push to `to_block` and `to_square`.
#[repr(C)]
pub struct EffectOut {
    block: [i32; 3],
    square: u32,
    what: u32,
    dose: i32,
    to_block: [i32; 3],
    to_square: u32,
}

/// Matches `exp_field_processed`.
#[repr(C)]
pub struct ProcessedOut {
    block: [i32; 3],
    burning: bool,
}

/// What a turn did. Matches `exp_fields_result`.
#[repr(C)]
pub struct ResultOut {
    squares: *const SquareOut,
    square_count: usize,
    fields: *const FieldIn,
    field_count: usize,
    effects: *const EffectOut,
    effect_count: usize,
    processed: *const ProcessedOut,
    processed_count: usize,
}

/// The memory behind a `ResultOut`, which is its first member.
#[repr(C)]
struct Owned {
    out: ResultOut,
    squares: Vec<SquareOut>,
    fields: Vec<FieldIn>,
    effects: Vec<EffectOut>,
    processed: Vec<ProcessedOut>,
}

fn flatten(outcome: Outcome) -> Box<Owned> {
    let (mut squares, mut fields) = (Vec::new(), Vec::new());
    for (block, found) in &outcome.blocks {
        let changed = found.order.iter().map(|&square| usize::from(square));
        for square in changed.filter(|&square| found.changed[square]) {
            let list = &found.fields[square];
            squares.push(SquareOut {
                block: *block,
                square: square as u32,
                first: fields.len() as u32,
                count: list.len() as u32,
            });
            fields.extend(list.iter().map(|field| FieldIn {
                square: square as u8,
                alive: field.alive,
                conducted: field.conducted,
                kind: field.kind,
                level: field.level,
                age: field.age,
                feed: 0.0,
            }));
        }
    }
    let effects = outcome.effects.iter().map(|&(block, square, effect)| {
        let mut out = EffectOut {
            block,
            square: square as u32,
            what: 0,
            dose: 0,
            to_block: [0; 3],
            to_square: 0,
        };
        match effect {
            Effect::TerrainToDirt => {}
            Effect::FurnitureGone => out.what = 1,
            Effect::FurnitureToAsh => out.what = 2,
            Effect::Radiation(dose) => (out.what, out.dose) = (3, dose),
            Effect::Push(to, to_square) => {
                (out.what, out.to_block, out.to_square) = (4, to, to_square as u32);
            }
        }
        out
    });
    let mut owned = Box::new(Owned {
        out: ResultOut {
            squares: std::ptr::null(),
            square_count: 0,
            fields: std::ptr::null(),
            field_count: 0,
            effects: std::ptr::null(),
            effect_count: 0,
            processed: std::ptr::null(),
            processed_count: 0,
        },
        squares,
        fields,
        effects: effects.collect(),
        processed: (outcome.processed.iter())
            .map(|&(block, burning)| ProcessedOut { block, burning })
            .collect(),
    });
    owned.out = ResultOut {
        squares: owned.squares.as_ptr(),
        square_count: owned.squares.len(),
        fields: owned.fields.as_ptr(),
        field_count: owned.fields.len(),
        effects: owned.effects.as_ptr(),
        effect_count: owned.effects.len(),
        processed: owned.processed.as_ptr(),
        processed_count: owned.processed.len(),
    };
    owned
}

/// # Safety
/// `kinds` points to `count` kinds, whose names and levels point to as many as they say.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn exp_fields_rules(kinds: *const KindIn, count: usize) -> *mut Rules {
    // SAFETY: as above.
    let kinds = unsafe { from_raw_parts(kinds, count) }.iter().map(|kind| {
        // SAFETY: as above.
        let (name, levels) = unsafe {
            (
                from_raw_parts(kind.name, kind.name_length),
                from_raw_parts(kind.levels, kind.level_count),
            )
        };
        Kind {
            name: String::from_utf8_lossy(name).into_owned(),
            half_life: kind.half_life,
            spread: kind.spread,
            outdoor_aging: kind.outdoor_aging,
            water_aging: kind.water_aging,
            strongest: kind.strongest,
            gas: kind.gas,
            dangerous: kind.dangerous,
            conducts: kind.conducts,
            flammable: kind.flammable,
            adds_time: kind.adds_time,
            has_fire: kind.has_fire,
            throws: u16::try_from(kind.throws).ok(),
            levels: levels
                .iter()
                .map(|level| Level {
                    upgrade_chance: level.upgrade_chance,
                    upgrade_every: level.upgrade_every,
                    radiation: (level.radiation_low, level.radiation_high),
                })
                .collect(),
        }
    });
    Box::into_raw(Box::new(Rules::new(kinds.collect())))
}

/// # Safety
/// `rules` came from `exp_fields_rules` and is not used again.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn exp_fields_free_rules(rules: *mut Rules) {
    // SAFETY: as above.
    drop(unsafe { Box::from_raw(rules) });
}

/// The arguments of a turn. Matches `exp_fields_turn_input`.
#[repr(C)]
pub struct TurnIn {
    rules: *const Rules,
    due: *const BlockPos,
    due_count: usize,
    context: *mut c_void,
    load: Load,
    seed: u64,
    turn: i32,
    turns: i32,
}

/// # Safety
/// `input.rules` came from `exp_fields_rules`, `input.due` points to `input.due_count` places, and
/// `input.load` may be called with `input.context`, a request and a block to fill in.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn exp_fields_turn(input: &TurnIn) -> *mut ResultOut {
    // SAFETY: as above.
    let (rules, due) = unsafe {
        (
            &*input.rules,
            if input.due_count == 0 {
                &[][..]
            } else {
                from_raw_parts(input.due, input.due_count)
            },
        )
    };
    let mut caller = Caller {
        context: input.context,
        load: input.load,
    };
    let clock = Clock {
        turn: input.turn,
        turns: input.turns,
    };
    let outcome = super::turn(&mut caller, (rules, clock, input.seed), due);
    Box::into_raw(flatten(outcome)).cast()
}

/// # Safety
/// `result` came from `exp_fields_turn` and is not used again.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn exp_fields_free(result: *mut ResultOut) {
    // SAFETY: a `ResultOut` of this crate is the first member of its `Owned`.
    drop(unsafe { Box::from_raw(result.cast::<Owned>()) });
}
