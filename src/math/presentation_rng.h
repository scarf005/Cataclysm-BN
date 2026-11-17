#pragma once

/// Call this instead of rng() for randomness that only changes what is drawn or played, such as
/// rain drops or a sound variant. Values come from a separate engine, so a redraw or a larger
/// screen cannot change the game or a replay.
/// Returns a number from `lo` to `hi`, both included, and swaps them when `lo > hi`.
/// Example: `presentation_rng(1, 5)` returns 1, 2, 3, 4 or 5.
auto presentation_rng(int lo, int hi) -> int;
