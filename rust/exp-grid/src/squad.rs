pub use crate::draft::{Action, Facts, decide};

/// `decide` for C.
#[unsafe(no_mangle)]
pub extern "C" fn exp_squad_decide(facts: Facts) -> u8 {
    decide(facts) as u8
}

#[cfg(test)]
mod tests {
    use super::*;
    use Action::{Advance, Defend, Hold, Retry};

    /// Every combination of at_post, blocked, retry_due and adjacent_hostile, counted in binary.
    const EXPECTED: [Action; 16] = [
        Advance, Advance, Advance, Advance, // on the way, free
        Hold, Defend, Retry, Defend, // on the way, blocked
        Hold, Defend, Hold, Defend, // at the post
        Hold, Defend, Hold, Defend, // at the post, blocked
    ];

    fn facts(bits: usize) -> Facts {
        Facts {
            at_post: bits & 8 != 0,
            blocked: bits & 4 != 0,
            retry_due: bits & 2 != 0,
            adjacent_hostile: bits & 1 != 0,
        }
    }

    #[test]
    fn every_combination_has_its_action() {
        for (bits, expected) in EXPECTED.into_iter().enumerate() {
            assert_eq!(decide(facts(bits)), expected, "{:?}", facts(bits));
        }
    }

    #[test]
    fn the_c_function_returns_the_same_actions() {
        let call: extern "C" fn(Facts) -> u8 = exp_squad_decide;
        for (bits, expected) in EXPECTED.into_iter().enumerate() {
            assert_eq!(call(facts(bits)), expected as u8, "{:?}", facts(bits));
        }
    }

    #[test]
    fn the_header_has_the_same_numbers_and_field_order() {
        let header = include_str!("../exp_squad.h");
        for (name, action) in [
            ("HOLD", Hold),
            ("ADVANCE", Advance),
            ("RETRY", Retry),
            ("DEFEND", Defend),
        ] {
            let line = format!("EXP_SQUAD_{name} = {},", action as u8);
            assert!(header.contains(&line), "{line}");
        }
        let fields: Vec<_> = header
            .lines()
            .filter_map(|line| line.trim().strip_prefix("bool "))
            .collect();
        assert_eq!(
            fields,
            ["at_post;", "blocked;", "retry_due;", "adjacent_hostile;"]
        );
        assert_eq!(std::mem::size_of::<Facts>(), 4);
        assert_eq!(std::mem::offset_of!(Facts, at_post), 0);
        assert_eq!(std::mem::offset_of!(Facts, blocked), 1);
        assert_eq!(std::mem::offset_of!(Facts, retry_due), 2);
        assert_eq!(std::mem::offset_of!(Facts, adjacent_hostile), 3);
    }
}
