#pragma once

#include <cstdint>

// The C interface of the `squad` module of the exp-grid crate: what a drafted squad member does on
// its turn. Call it only after the mandatory safety actions.
extern "C" {
/// What a drafted member does this turn.
enum exp_squad_action : std::uint8_t {
    /// Stays on its square and does not attack.
    EXP_SQUAD_HOLD = 0,
    /// Takes the next step to its post.
    EXP_SQUAD_ADVANCE = 1,
    /// Looks for a new way to its post.
    EXP_SQUAD_RETRY = 2,
    /// Attacks an adjacent hostile from its square, and never follows it.
    EXP_SQUAD_DEFEND = 3,
};
/// What a drafted member knows on its turn.
struct exp_squad_facts {
    /// It stands on the square it was sent to.
    bool at_post;
    /// It has no way to its post at the moment.
    bool blocked;
    /// It is time to look for a way again. Only read while `blocked`.
    bool retry_due;
    /// A hostile stands next to it.
    bool adjacent_hostile;
};
/// Returns an `exp_squad_action`. The same facts always give the same action.
auto exp_squad_decide(exp_squad_facts facts) -> std::uint8_t;
}
