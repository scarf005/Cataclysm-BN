//! Electricity, and the fields that act like devices: vents, bursts, incendiaries and the like.

use super::{AROUND, At, Dice, Effect, MINUTE, World, square};
use std::collections::{HashSet, VecDeque};

impl World<'_> {
    fn conducting_level(&self, at: At) -> i32 {
        let conducting = self.fields(at).iter().filter(|field| {
            let kind = self.rules.kind(field.kind);
            kind.conducts
        });
        conducting.map(|field| field.level).max().unwrap_or(0)
    }

    fn passable(&self, at: At) -> bool {
        !self.is(at, square::BLOCKED)
    }

    /// A discharge next to a conductor fills the whole of it at once.
    fn conduct(&mut self, at: At) {
        let electricity = self.rules.special.electricity;
        let Some(source) = self.find(at, electricity) else {
            return;
        };
        if source.conducted {
            return;
        }
        let mut seen = HashSet::new();
        let mut waiting = VecDeque::new();
        let start = std::iter::once((0, 0)).chain(AROUND);
        for step in start {
            if let Some(near) = self.near(at, step, 0)
                && self.conducting_level(near) > 0
                && seen.insert((near.block, near.square))
            {
                waiting.push_back(near);
            }
        }
        if waiting.is_empty() {
            return;
        }
        self.change(at, electricity, |field| field.conducted = true);
        while let Some(next) = waiting.pop_front() {
            if self.find(next, electricity).is_none() {
                self.add(next, electricity, source.level, 0);
            }
            if let Some(found) = self.find(next, electricity) {
                self.set_level(next, electricity, found.level.max(source.level));
                self.change(next, electricity, |field| {
                    field.age = 0;
                    field.conducted = true;
                });
            }
            for step in AROUND {
                if let Some(near) = self.near(next, step, 0)
                    && self.conducting_level(near) > 0
                    && seen.insert((near.block, near.square))
                {
                    waiting.push_back(near);
                }
            }
        }
    }

    /// Gives one level of a spark to a square.
    fn spark(&mut self, from: At, to: At) {
        let electricity = self.rules.special.electricity;
        let Some(mine) = self.find(from, electricity) else {
            return;
        };
        self.add(to, electricity, 1, mine.age + 1);
        self.set_level(from, electricity, mine.level - 1);
    }

    pub(super) fn electricity(&mut self, at: At, dice: &mut Dice) {
        self.conduct(at);
        let electricity = self.rules.special.electricity;
        let Some(mine) = self.find(at, electricity) else {
            return;
        };
        if mine.conducted || dice.one_in(5) {
            return;
        }
        let step = |dice: &mut Dice| (dice.range(-1, 1), dice.range(-1, 1));
        // Out of a wall the charge leaks into the open squares next to it.
        if !self.passable(at) && mine.level > 1 {
            let mut tries = 0;
            while tries < 10
                && (self.find(at, electricity))
                    .is_some_and(|mine| mine.age < 5 * MINUTE && mine.level > 1)
            {
                let to = step(dice);
                let near = (to != (0, 0))
                    .then(|| self.near(at, to, 0))
                    .flatten()
                    .filter(|&near| self.passable(near));
                if let Some(near) = near {
                    self.spark(at, near);
                    tries = 0;
                } else {
                    tries += 1;
                }
            }
            return;
        }
        // It goes to ground through walls and conductors, or else jumps to any square.
        let mut grounds: Vec<(i32, i32)> = AROUND
            .into_iter()
            .filter(|&to| {
                let near = self.near(at, to, 0);
                near.is_some_and(|near| !self.passable(near) || self.conducting_level(near) > 0)
            })
            .collect();
        if grounds.is_empty() {
            let to = step(dice);
            let near = self.near(at, to, 0).filter(|&near| self.passable(near));
            if let Some(near) = near {
                match self.find(near, electricity) {
                    Some(found) if found.level < 3 => {
                        self.set_level(near, electricity, found.level + 1);
                        self.weaken(at, electricity);
                    }
                    _ => {
                        let age = self.find(at, electricity).map_or(0, |mine| mine.age);
                        self.add(near, electricity, 1, age + 1);
                    }
                }
            }
            self.weaken(at, electricity);
        }
        while !grounds.is_empty()
            && self
                .find(at, electricity)
                .is_some_and(|mine| mine.level > 1)
        {
            let chosen = dice.range(0, grounds.len() as i32 - 1) as usize;
            let to = grounds.swap_remove(chosen);
            if let Some(near) = self.near(at, to, 0) {
                self.spark(at, near);
            }
        }
    }

    fn weaken(&mut self, at: At, kind: Option<u16>) {
        if let Some(found) = self.find(at, kind) {
            self.set_level(at, kind, found.level - 1);
        }
    }

    pub(super) fn fungicide(&mut self, at: At, id: u16, dice: &mut Dice) {
        let Some(mine) = self.find(at, Some(id)) else {
            return;
        };
        let chance = 10 / mine.level;
        if self.is(at, square::TERRAIN_FUNGUS) && dice.one_in(chance) {
            self.effect(at, Effect::TerrainToDirt);
        }
        if self.is(at, square::FURNITURE_FUNGUS) && dice.one_in(chance) {
            self.effect(at, Effect::FurnitureGone);
        }
    }

    /// What a field does that is neither fire, gas nor electricity.
    pub(super) fn device(&mut self, at: At, id: u16, dice: &mut Dice) {
        let special = self.rules.special;
        let kind = Some(id);
        let Some(mine) = self.find(at, kind) else {
            return;
        };
        if kind == special.fire_vent {
            if mine.level > 1 {
                if dice.one_in(3) {
                    self.set_level(at, kind, mine.level - 1);
                }
            } else {
                self.add(at, special.flame_burst, 1, mine.age);
                self.set_level(at, kind, 0);
            }
        } else if kind == special.flame_burst {
            self.set_level(at, kind, mine.level - 1);
        } else if kind == special.incendiary {
            self.incendiary(at, dice);
        } else if kind == special.gas_remover {
            self.remove_gas(at, dice);
        } else if kind == special.shock_vent {
            if mine.level > 1 {
                if dice.one_in(5) {
                    self.set_level(at, kind, mine.level - 1);
                }
            } else {
                self.set_level(at, kind, 3);
                self.bolts(at, dice);
            }
        } else if kind == special.acid_vent {
            // It only charges and runs down. Its spray waits for acid of level 0 on a square,
            // which no field has.
            if mine.level == 1 {
                self.set_level(at, kind, 3);
            } else if mine.age >= MINUTE {
                self.set_level(at, kind, mine.level - 1);
                self.set_age(at, kind, 0);
            }
        } else if kind == special.push_items {
            self.push(at, mine.feed as i32, dice);
        } else if kind == special.bees {
            self.swarm(at, dice);
        }
    }

    fn incendiary(&mut self, at: At, dice: &mut Dice) {
        let fire = self.rules.special.fire;
        let to = (dice.range(-1, 1), dice.range(-1, 1));
        let Some(near) = self.near(at, to, 0) else {
            return;
        };
        if self.is(near, square::TERRAIN_FIRE | square::FURNITURE_FIRE) {
            self.add(near, fire, 1, 0);
        }
        if self.is(near, square::FUEL_ITEMS) {
            self.add(near, fire, 1, 0);
        }
        self.ignite_fuel(near, 0);
    }

    fn remove_gas(&mut self, at: At, dice: &mut Dice) {
        let to = (dice.range(-1, 1), dice.range(-1, 1));
        let Some(near) = self.near(at, to, 0) else {
            return;
        };
        let gases: Vec<u16> = self
            .fields(near)
            .iter()
            .map(|field| field.kind)
            .filter(|&kind| {
                let kind = self.rules.kind(kind);
                kind.gas && kind.dangerous
            })
            .collect();
        for gas in gases {
            self.remove(near, gas);
        }
    }

    /// Lines of sparks that wander off the vent.
    fn bolts(&mut self, at: At, dice: &mut Dice) {
        let electricity = self.rules.special.electricity;
        for _ in 0..dice.range(3, 6) {
            let mut way = (0, 0);
            while way == (0, 0) {
                way = (dice.range(-1, 1), dice.range(-1, 1));
            }
            let mut to = (0, 0);
            for _ in 0..dice.range(4, 12) {
                to = (to.0 + way.0, to.1 + way.1);
                if let Some(near) = self.near(at, to, 0) {
                    let level = dice.range(2, 3);
                    self.add(near, electricity, level, 0);
                }
                let turn = |part: i32, dice: &mut Dice| match (dice.one_in(4), part) {
                    (false, _) => part,
                    (true, 0) => dice.range(0, 1) * 2 - 1,
                    (true, _) => 0,
                };
                way = (turn(way.0, dice), turn(way.1, dice));
            }
        }
    }

    /// Moves waiting items along the squares that push them.
    fn push(&mut self, at: At, waiting: i32, dice: &mut Dice) {
        let push = self.rules.special.push_items;
        for _ in 0..waiting {
            let mut ways = Vec::with_capacity(AROUND.len());
            for to in AROUND {
                if let Some(near) = self.near(at, to, 0)
                    && self.find(near, push).is_some()
                {
                    ways.push(near);
                }
            }
            if ways.is_empty() {
                return;
            }
            let near = ways[dice.range(0, ways.len() as i32 - 1) as usize];
            let to = self.blocks[near.block].0;
            self.effect(at, Effect::Push(to, near.square));
        }
    }
}
