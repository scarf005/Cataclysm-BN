//! Gas that drifts, and fields that throw their kind around themselves.

use super::{AROUND, At, Dice, LOWEST, SIDE, World, square};

impl World<'_> {
    /// Whether a gas of this level can move to a square.
    fn takes_gas(&self, at: At, id: u16, level: i32) -> bool {
        let thicker = self.find(at, Some(id)).is_some_and(|f| f.level >= level);
        let ground = self.facts(at);
        !thicker && (ground & square::BLOCKED == 0 || ground & square::PERMEABLE != 0)
    }

    /// Moves one level of a gas, and the share of its age that goes with it.
    fn move_gas(&mut self, from: At, to: At, id: u16) {
        let kind = Some(id);
        let Some(source) = self.find(from, kind) else {
            return;
        };
        let share = source.age / source.level;
        if let Some(target) = self.find(to, kind) {
            self.set_level(to, kind, target.level + 1);
            self.add_age(to, kind, share);
        } else if self.add(to, kind, 1, 0) {
            self.set_age(to, kind, share);
        } else {
            return;
        }
        self.set_level(from, kind, source.level - 1);
        self.set_age(from, kind, source.age - share);
    }

    /// A gas sinks where it can, and otherwise drifts to a thinner square next to it.
    pub(super) fn gas(&mut self, at: At, id: u16, dice: &mut Dice) {
        let kind = Some(id);
        let found = self.rules.kind(id);
        let Some(mine) = self.find(at, kind).filter(|mine| mine.alive) else {
            return;
        };
        if mine.level <= 1 || dice.range(1, 100) > found.spread {
            return;
        }
        let below = if self.level(at) > LOWEST && self.is(at, square::OPEN_BELOW) {
            self.near(at, (0, 0), -1)
                .filter(|&below| self.takes_gas(below, id, mine.level))
        } else {
            None
        };
        let target = below.or_else(|| {
            let start = dice.range(0, 7) as usize;
            (0..AROUND.len()).find_map(|step| {
                let near = self.near(at, AROUND[(start + step) % AROUND.len()], 0)?;
                self.takes_gas(near, id, mine.level).then_some(near)
            })
        });
        if let Some(target) = target {
            self.move_gas(at, target, id);
        }
        if found.outdoor_aging > 0 {
            self.add_age(at, kind, found.outdoor_aging);
        }
    }

    /// Covers the square of the block around a field with the kind that it throws, out to one
    /// square less than its level.
    pub(super) fn throw(&mut self, at: At, id: u16) {
        let Some(thrown) = self.rules.kind(id).throws else {
            return;
        };
        let Some(mine) = self.find(at, Some(id)) else {
            return;
        };
        let reach = mine.level - 1;
        let (x, y) = (at.square as i32 % SIDE, at.square as i32 / SIDE);
        for x in x - reach..=x + reach {
            for y in y - reach..=y + reach {
                if !(0..SIDE).contains(&x) || !(0..SIDE).contains(&y) {
                    continue;
                }
                let square = (y * SIDE + x) as usize;
                let near = At { square, ..at };
                if let Some(found) = self.find(near, Some(thrown)) {
                    if found.level < mine.level {
                        self.set_level(near, Some(thrown), found.level + 1);
                    }
                } else {
                    self.add(near, Some(thrown), mine.level, 0);
                }
            }
        }
    }

    /// A swarm leaves for every free square around it, unless something on its own kills it.
    pub(super) fn swarm(&mut self, at: At, dice: &mut Dice) {
        let bees = self.rules.special.bees;
        let killers = self.rules.special.smoking_out;
        if killers.iter().any(|&kind| self.find(at, kind).is_some()) {
            self.set_level(at, bees, 0);
            return;
        }
        let start = dice.range(0, 7) as usize;
        for step in 0..AROUND.len() {
            let Some(near) = self.near(at, AROUND[(start + step) % AROUND.len()], 0) else {
                continue;
            };
            let Some(mine) = self.find(at, bees) else {
                return;
            };
            if self.find(near, bees).is_none() {
                self.add(near, bees, mine.level, mine.age);
                self.set_level(at, bees, 0);
            }
        }
    }
}
