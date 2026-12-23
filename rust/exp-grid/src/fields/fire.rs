//! How a fire feeds, grows, spreads and moves between levels.

use super::{AROUND, At, DAY, Dice, Effect, HIGHEST, LOWEST, MINUTE, World, square};

/// A fire is 1 to this hot.
const HOTTEST: i32 = 3;
/// How much of its age a strong fire hands to another in one step.
const SHARED: i32 = 5 * MINUTE;

/// Whether the terrain or the furniture of a square is of a sort that burns.
const ANY_FIRE: u32 = square::TERRAIN_FIRE | square::FURNITURE_FIRE;
const BURNS: u32 = square::TERRAIN_BURNS | square::FURNITURE_BURNS;
const SLOW: u32 = square::TERRAIN_SLOW | square::FURNITURE_SLOW;
const ASHES: u32 = square::TERRAIN_ASHES | square::FURNITURE_ASHES;

impl World<'_> {
    fn flame(&self, at: At) -> Option<super::Field> {
        self.find(at, self.rules.special.fire)
    }

    fn set_flame(&mut self, at: At, level: i32) {
        self.set_level(at, self.rules.special.fire, level);
    }

    /// Ages the fire on a square. A young fire is a strong one.
    fn age_flame(&mut self, at: At, turns: i32) {
        self.add_age(at, self.rules.special.fire, turns);
    }

    /// A puddle that fills its square puts a fire out and shrinks.
    fn douse(&mut self, at: At) -> bool {
        for puddle in self.rules.special.puddles {
            let Some(found) = self.find(at, puddle) else {
                continue;
            };
            if found.level >= self.rules.kind(found.kind).strongest {
                self.set_level(at, puddle, found.level - 1);
                return true;
            }
        }
        false
    }

    /// Turns spilled fuel on a square into fire. `age` is that of the fire which reached it: one
    /// that was just made starts at 0.
    pub(super) fn ignite_fuel(&mut self, at: At, age: i32) -> bool {
        let rules = self.rules;
        let fuels = || {
            let fields = self.fields(at).iter();
            fields.filter(|f| rules.kind(f.kind).flammable)
        };
        let Some(strength) = fuels().map(|f| f.level).max() else {
            return false;
        };
        let spilled: Vec<u16> = fuels().map(|f| f.kind).collect();
        let fire = rules.special.fire;
        let strongest = fire.map_or(1, |fire| rules.kind(fire).strongest);
        let level = strength.max(2).min(strongest);
        let fed = -10 * MINUTE * strength;
        let lit = if let Some(found) = self.flame(at) {
            self.set_flame(at, found.level.max(level));
            self.age_flame(at, fed);
            true
        } else {
            self.add(at, fire, level, if age == 0 { 0 } else { fed })
        };
        for kind in spilled {
            self.remove(at, kind);
        }
        lit
    }

    pub(super) fn fire(&mut self, at: At, dice: &mut Dice) {
        let fire = self.rules.special.fire;
        let Some(found) = self.flame(at) else {
            return;
        };
        self.set_age(at, fire, found.age.max(-DAY));
        if self.douse(at) {
            self.set_flame(at, 0);
            self.set_age(at, fire, 0);
            return;
        }
        // The items burn before the fire changes, and feed it.
        let fed = found.feed * self.clock.turns as f32;
        self.ignite_fuel(at, found.age.max(-DAY));
        let ground = self.facts(at);
        let spreads = ground & square::CONTAINER == 0;
        let open = ground & square::NO_FLOOR != 0;
        let on_fuel = !open && spreads && ground & ANY_FIRE != 0;

        self.consume(at, dice.round(fed), on_fuel, dice);

        let Some(now) = self.flame(at) else {
            return;
        };
        if spreads && self.level(at) < HIGHEST && now.level == HOTTEST {
            self.rise(at);
        }
        let in_pit = spreads && ground & square::PIT != 0;
        self.grow(at, (spreads, in_pit), dice);
        if spreads {
            self.spread_fire(at, in_pit, dice);
        }
        if open && self.level(at) > LOWEST {
            self.drop_fire(at, dice);
        }
    }

    /// Feeds the fire from its square, which may burn away under it.
    fn consume(&mut self, at: At, from_items: i32, on_fuel: bool, dice: &mut Dice) {
        let turns = self.clock.turns;
        let Some(level) = self.flame(at).map(|fire| fire.level) else {
            return;
        };
        let ground = self.facts(at);
        let mut fed = from_items;
        if on_fuel {
            if ground & square::WATER != 0 {
                self.age_flame(at, 4 * MINUTE * turns);
            }
            // What a fire takes and how soon it eats through depends on how the square burns.
            let consumed = |dice: &mut Dice| level > 1 && dice.one_in(200 - level * 50);
            let (terrain, furniture) = (
                ground & square::TERRAIN_FIRE,
                ground & square::FURNITURE_FIRE,
            );
            let sorts = terrain | furniture;
            let burnt = if sorts & BURNS != 0 {
                fed += turns * (5 - level);
                consumed(dice).then_some(furniture & BURNS != 0)
            } else if sorts & SLOW != 0 && dice.one_in(3) {
                fed += turns * (4 - level);
                consumed(dice).then_some(furniture & SLOW != 0)
            } else if terrain & ASHES != 0 {
                fed += turns * (5 - level);
                consumed(dice).then_some(false)
            } else if furniture & ASHES != 0 {
                fed += turns * (5 - level);
                if consumed(dice) {
                    self.effect(at, Effect::FurnitureToAsh);
                }
                None
            } else {
                None
            };
            // The furniture goes first and leaves the floor under it.
            match burnt {
                Some(true) => self.effect(at, Effect::FurnitureGone),
                Some(false) => self.effect(at, Effect::TerrainToDirt),
                None => {}
            }
        }
        if fed != 0 {
            self.age_flame(at, -fed);
        } else if on_fuel {
            self.age_flame(at, 10 * level * turns);
        }
    }

    /// The hottest fire lights the level above through an opening or a floor that burns.
    fn rise(&mut self, at: At) {
        let Some(above) = self.near(at, (0, 0), 1) else {
            return;
        };
        if self.is(above, square::NO_FLOOR | square::TERRAIN_FIRE) {
            if self.flame(above).is_some() {
                self.age_flame(above, -2);
            } else {
                self.add(above, self.rules.special.fire, 1, 0);
            }
        }
    }

    fn same_pit(&self, at: At, in_pit: bool) -> bool {
        self.is(at, square::PIT) == in_pit
    }

    /// A strong fire shares its age with the fires around it. A young weak one grows with them.
    fn grow(&mut self, at: At, (spreads, in_pit): (bool, bool), dice: &mut Dice) {
        let fire = self.rules.special.fire;
        let Some(found) = self.flame(at) else {
            return;
        };
        if spreads && found.level > 1 && dice.one_in(3) {
            let start = dice.range(0, 7) as usize;
            for step in 1..=AROUND.len() {
                let Some(mine) = self.flame(at).filter(|mine| mine.age < 0) else {
                    return;
                };
                let Some(near) = self.near(at, AROUND[(start + step) % AROUND.len()], 0) else {
                    continue;
                };
                let Some(other) = self.flame(near) else {
                    continue;
                };
                if (other.level <= mine.level || other.age > mine.age)
                    && self.same_pit(near, in_pit)
                {
                    if other.level < 2 {
                        self.set_flame(near, other.level + 1);
                    }
                    self.age_flame(near, -SHARED);
                    self.age_flame(at, SHARED);
                }
            }
            return;
        }
        if found.age >= 0 || found.level >= HOTTEST {
            return;
        }
        let mut most = 1;
        if found.age < -500 * MINUTE {
            most = HOTTEST;
        } else {
            let around = AROUND
                .iter()
                .filter(|&&step| {
                    let near = self.near(at, step, 0);
                    near.is_some_and(|near| self.flame(near).is_some())
                })
                .count();
            most += i32::from(around >= 3) + i32::from(around >= 7);
            if found.age < -50 * MINUTE {
                most = most.max(2);
            }
        }
        if found.level < most {
            let level = found.level + 1;
            self.set_flame(at, level);
            self.set_age(at, fire, found.age + 10 * MINUTE * level);
        }
    }

    fn spread_fire(&mut self, at: At, in_pit: bool, dice: &mut Dice) {
        let special = self.rules.special;
        // Spilled fuel around the fire always catches.
        for step in AROUND {
            let Some(near) = self.near(at, step, 0) else {
                continue;
            };
            if self.flame(near).is_none()
                && self.same_pit(near, in_pit)
                && self.ignite_fuel(near, 0)
            {
                self.age_flame(at, MINUTE);
            }
        }
        let start = dice.range(0, 7) as usize;
        for step in 1..=AROUND.len() {
            let Some(near) = self.near(at, AROUND[(start + step) % AROUND.len()], 0) else {
                continue;
            };
            let Some(mine) = self.flame(at) else {
                return;
            };
            if self.flame(near).is_some() || !self.same_pit(near, in_pit) {
                continue;
            }
            let web = self.find(near, special.web).is_some();
            if dice.one_in(mine.level * 2) {
                continue;
            }
            let mut chance = 25 * (mine.level - 1);
            if web {
                chance = 50 + chance / 2;
            }
            let ground = self.facts(near);
            let power = mine.level + i32::from(dice.one_in(5));
            if dice.range(1, 100) >= chance || !(web || ground & ANY_FIRE != 0) {
                continue;
            }
            let catches = (power >= 3 && mine.age < 0 && dice.one_in(20))
                || (power >= 2 && ground & BURNS != 0 && dice.one_in(2))
                || (power >= 2 && ground & ASHES != 0 && dice.one_in(2))
                || (power >= 3 && ground & SLOW != 0 && dice.one_in(5))
                || web
                || (ground & square::FUEL_ITEMS != 0 && dice.one_in(5));
            if catches {
                if self.add(near, special.fire, 1, 0) {
                    self.set_age(near, special.fire, 2 * MINUTE);
                    self.age_flame(at, MINUTE);
                }
                if web {
                    self.set_level(near, special.web, 0);
                }
            }
        }
    }

    /// A fire with nothing under it falls a level, where it joins the fire that is there.
    fn drop_fire(&mut self, at: At, dice: &mut Dice) {
        let Some(below) = self.near(at, (0, 0), -1) else {
            return;
        };
        let Some(mine) = self.flame(at) else {
            return;
        };
        let Some(other) = self.flame(below) else {
            if self.add(below, self.rules.special.fire, 1, 0) {
                self.set_flame(at, mine.level - 1);
            }
            return;
        };
        let mut level = mine.level.max(other.level);
        if level < HOTTEST && mine.level == other.level {
            level += 1;
        }
        if other.level < HOTTEST || dice.one_in(10) {
            self.set_flame(at, mine.level - 1);
        }
        self.set_flame(below, level);
    }
}
