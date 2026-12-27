//! What a drafted squad member does on its turn, after the mandatory safety actions.
//! Shared with the pinned engine under MIT OR Apache-2.0. Keep both copies byte-identical.

/// What a drafted member knows on its turn.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Facts {
    /// It stands on the square it was sent to.
    pub at_post: bool,
    /// It has no way to its post at the moment.
    pub blocked: bool,
    /// It is time to look for a way again. Only read while `blocked`.
    pub retry_due: bool,
    /// A hostile stands next to it.
    pub adjacent_hostile: bool,
}

/// What a drafted member does this turn.
#[repr(u8)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Action {
    /// Stays on its square and does not attack.
    Hold = 0,
    /// Takes the next step to its post.
    Advance = 1,
    /// Looks for a new way to its post.
    Retry = 2,
    /// Attacks an adjacent hostile from its square, and never follows it.
    Defend = 3,
}

/// Picks the action of the first rule that fits.
pub const fn decide(facts: Facts) -> Action {
    if facts.adjacent_hostile && (facts.at_post || facts.blocked) {
        Action::Defend
    } else if facts.at_post {
        Action::Hold
    } else if !facts.blocked {
        Action::Advance
    } else if facts.retry_due {
        Action::Retry
    } else {
        Action::Hold
    }
}
