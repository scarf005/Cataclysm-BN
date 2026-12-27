//! Scans over the flat per-level grids of a tile map. A grid stores whole columns: the square
//! `(x, y)` is at `x * height + y`. Nothing here knows a game, so any engine can call it.

mod draft;
pub mod ffi;
pub mod fields;
pub mod squad;

use std::cmp::Ordering;
use std::collections::HashMap;
use std::hash::{BuildHasherDefault, Hasher};

/// Marks with 1 the squares whose light level is one of `clear`, a bit set of levels below 32, and
/// the rest with 0.
pub fn mark_clear(lights: &[u32], clear: u32, seen: &mut [u8]) {
    #[cfg(target_arch = "x86_64")]
    if is_x86_feature_detected!("avx2") {
        // SAFETY: the processor has AVX2.
        return unsafe { mark_clear_avx2(lights, clear, seen) };
    }
    mark_clear_each(lights, clear, seen);
}

/// `mark_clear_each` with a shift for each of eight squares at once, which x86-64 alone lacks.
#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx2")]
fn mark_clear_avx2(lights: &[u32], clear: u32, seen: &mut [u8]) {
    mark_clear_each(lights, clear, seen);
}

#[inline(always)]
fn mark_clear_each(lights: &[u32], clear: u32, seen: &mut [u8]) {
    for (seen, &light) in seen.iter_mut().zip(lights) {
        *seen = u8::from(light < 32) & (clear.wrapping_shr(light) & 1) as u8;
    }
}

/// Sets to 1 the squares of `changed` where `before` and `after` differ, and their four neighbours.
/// Squares that are already set stay set. The grids are `height` squares high and of one size.
pub fn mark_changed(before: &[u8], after: &[u8], height: usize, changed: &mut [u8]) {
    if height == 0 {
        return;
    }
    let columns = before.chunks_exact(height).zip(after.chunks_exact(height));
    for (x, (before, after)) in columns.enumerate() {
        // A step of the player changes few columns.
        if before == after {
            continue;
        }
        for y in (0..height).filter(|&y| before[y] != after[y]) {
            let at = x * height + y;
            let above = (y > 0).then(|| at - 1);
            let below = (y + 1 < height).then_some(at + 1);
            let around = [
                Some(at),
                above,
                below,
                at.checked_sub(height),
                Some(at + height),
            ];
            for at in around.into_iter().flatten() {
                if let Some(square) = changed.get_mut(at) {
                    *square = 1;
                }
            }
        }
    }
}

/// A square of a map: x, y and level. Lists of squares are in the order of level, x and y.
pub type Square = [i32; 3];

fn rank([x, y, level]: Square) -> i64 {
    (i64::from(level) << 40) + (i64::from(x) << 20) + i64::from(y)
}

/// Counts the squares of a grid that are 1, where the others are 0.
pub fn count_marked(grid: &[u8]) -> usize {
    #[cfg(target_arch = "x86_64")]
    if is_x86_feature_detected!("avx2") {
        // SAFETY: the processor has AVX2.
        return unsafe { count_marked_avx2(grid) };
    }
    count_marked_each(grid)
}

/// `count_marked_each` over 32 squares at once.
#[cfg(target_arch = "x86_64")]
#[target_feature(enable = "avx2")]
fn count_marked_avx2(grid: &[u8]) -> usize {
    count_marked_each(grid)
}

#[inline(always)]
fn count_marked_each(grid: &[u8]) -> usize {
    // As many as a byte can count.
    grid.chunks(255)
        .map(|part| usize::from(part.iter().sum::<u8>()))
        .sum()
}

/// Lists the squares of one level that are 1 in its grid, where the others are 0, and returns how
/// many they are. `squares` has room for them all.
pub fn list_marked(grid: &[u8], height: usize, level: i32, squares: &mut [Square]) -> usize {
    let mut listed = 0;
    for (x, column) in grid.chunks_exact(height.max(1)).enumerate() {
        for part in 0..column.len().div_ceil(8) {
            for_each_mark(marks_at(column, part), |offset| {
                squares[listed] = [x as i32, (part * 8 + offset) as i32, level];
                listed += 1;
            });
        }
    }
    listed
}

/// Lists the squares of one level that only one of two grids of the same size marks, in the order
/// of `list_marked`: those of `before` in `left`, those of `after` in `arrived`. Returns how many
/// went to each; both have room for every square their grid marks.
pub fn list_differences(
    [before, after]: [&[u8]; 2],
    height: usize,
    level: i32,
    [left, arrived]: [&mut [Square]; 2],
) -> (usize, usize) {
    let (mut gone, mut come) = (0, 0);
    let columns = before
        .chunks_exact(height.max(1))
        .zip(after.chunks_exact(height.max(1)));
    for (x, (old, new)) in columns.enumerate() {
        if old == new {
            continue;
        }
        for part in 0..old.len().div_ceil(8) {
            let (was, is) = (marks_at(old, part), marks_at(new, part));
            for_each_mark(was & !is, |offset| {
                left[gone] = [x as i32, (part * 8 + offset) as i32, level];
                gone += 1;
            });
            for_each_mark(is & !was, |offset| {
                arrived[come] = [x as i32, (part * 8 + offset) as i32, level];
                come += 1;
            });
        }
    }
    (gone, come)
}

/// The marks of the eight squares from `part * 8` on as the bytes of a number, 0 past the end.
fn marks_at(column: &[u8], part: usize) -> u64 {
    let marks = &column[part * 8..];
    match marks.first_chunk() {
        Some(&eight) => u64::from_le_bytes(eight),
        None => marks
            .iter()
            .rev()
            .fold(0, |number, &mark| number << 8 | u64::from(mark)),
    }
}

/// Calls `each` with the offset of every mark that `marks_at` gave.
fn for_each_mark(mut marks: u64, mut each: impl FnMut(usize)) {
    while marks != 0 {
        each(marks.trailing_zeros() as usize / 8);
        marks &= marks - 1;
    }
}

/// Splits what differs between two lists of squares: those only `before` holds go to `left`, those
/// only `after` holds to `arrived`. Returns how many went to each; both have room for the whole list
/// they are taken from.
pub fn split_changes(
    before: &[Square],
    after: &[Square],
    left: &mut [Square],
    arrived: &mut [Square],
) -> (usize, usize) {
    let (mut old, mut new) = (0, 0);
    let (mut gone, mut come) = (0, 0);
    while let (Some(&old_square), Some(&new_square)) = (before.get(old), after.get(new)) {
        match rank(old_square).cmp(&rank(new_square)) {
            Ordering::Equal => (old, new) = (old + 1, new + 1),
            Ordering::Less => {
                left[gone] = old_square;
                (gone, old) = (gone + 1, old + 1);
            }
            Ordering::Greater => {
                arrived[come] = new_square;
                (come, new) = (come + 1, new + 1);
            }
        }
    }
    let (last_gone, last_come) = (&before[old..], &after[new..]);
    left[gone..][..last_gone.len()].copy_from_slice(last_gone);
    arrived[come..][..last_come.len()].copy_from_slice(last_come);
    (gone + last_gone.len(), come + last_come.len())
}

/// Lists the indexes of `keys` with those of equal keys together: the groups in the order their keys
/// first come in, and each group in its own order. `order` has room for as many as there are keys.
pub fn group_equal(keys: &[u64], order: &mut [u32]) {
    let mut groups = HashMap::with_hasher(BuildHasherDefault::<KeyHasher>::default());
    // Where the next index of each group goes, which first counts the keys of the group.
    let mut starts: Vec<u32> = Vec::new();
    let group_of: Vec<u32> = keys
        .iter()
        .map(|&key| {
            let group = *groups.entry(key).or_insert_with(|| {
                starts.push(0);
                starts.len() as u32 - 1
            });
            starts[group as usize] += 1;
            group
        })
        .collect();
    let mut first = 0;
    for start in &mut starts {
        first += std::mem::replace(start, first);
    }
    for (index, group) in group_of.into_iter().enumerate() {
        let at = &mut starts[group as usize];
        order[*at as usize] = index as u32;
        *at += 1;
    }
}

/// Mixes one number, such as an address, whose lowest bits are often all the same.
#[derive(Default)]
struct KeyHasher(u64);

impl Hasher for KeyHasher {
    fn write(&mut self, bytes: &[u8]) {
        for &byte in bytes {
            self.write_u64(u64::from(byte));
        }
    }
    fn write_u64(&mut self, key: u64) {
        let mixed = (self.0 ^ key).wrapping_mul(0x9e37_79b9_7f4a_7c15);
        self.0 = mixed ^ mixed >> 32;
    }
    fn finish(&self) -> u64 {
        self.0
    }
}

/// Sorts squares that are packed as numbers: the rank of the square, then whatever the caller keeps
/// with it, such as its index in a list.
pub fn sort_packed(squares: &mut [u64]) {
    squares.sort_unstable();
}

/// The most bytes `write_squares` writes for a square.
pub const SQUARE_TEXT: usize = "[-2147483648,-2147483648,-2147483648],".len();

/// Writes the squares as JSON arrays with commas between them and returns how many bytes they take.
/// `text` has room for `SQUARE_TEXT` bytes a square.
pub fn write_squares(squares: &[Square], text: &mut [u8]) -> usize {
    assert!(text.len() >= squares.len() * SQUARE_TEXT);
    let mut at = 0;
    for (index, square) in squares.iter().enumerate() {
        if index > 0 {
            text[at] = b',';
            at += 1;
        }
        for (part, &number) in square.iter().enumerate() {
            text[at] = if part == 0 { b'[' } else { b',' };
            at = write_number(number, text, at + 1);
        }
        text[at] = b']';
        at += 1;
    }
    at
}

/// Writes the digits of a number from `at` on and returns where they end.
fn write_number(number: i32, text: &mut [u8], mut at: usize) -> usize {
    if number < 0 {
        text[at] = b'-';
        at += 1;
    }
    let mut rest = number.unsigned_abs();
    let end = at + rest.checked_ilog10().unwrap_or(0) as usize + 1;
    for digit in text[at..end].iter_mut().rev() {
        *digit = b'0' + (rest % 10) as u8;
        rest /= 10;
    }
    end
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn marks_only_the_given_light_levels() {
        let mut seen = [9; 6];
        mark_clear(&[0, 1, 3, 4, 6, 40], 1 << 1 | 1 << 3 | 1 << 4, &mut seen);
        assert_eq!(seen, [0, 1, 1, 1, 0, 0]);
    }

    #[test]
    fn marks_long_grids_as_single_squares() {
        let lights: Vec<u32> = (0..1003).map(|n| n * 7 % 45).collect();
        let mut seen = vec![9; lights.len()];
        mark_clear(&lights, 0x1234_5678, &mut seen);
        for (&light, &seen) in lights.iter().zip(&seen) {
            assert_eq!(
                seen == 1,
                light < 32 && 0x1234_5678 >> light & 1 == 1,
                "light {light}"
            );
        }
    }

    #[test]
    fn marks_a_change_and_its_neighbours() {
        let before = [0; 12];
        let mut after = before;
        after[5] = 1;
        let mut changed = [0; 12];
        mark_changed(&before, &after, 4, &mut changed);
        assert_eq!(changed, [0, 1, 0, 0, 1, 1, 1, 0, 0, 1, 0, 0]);
    }

    #[test]
    fn counts_more_than_a_byte_holds() {
        let grid: Vec<u8> = (0..1003).map(|n| u8::from(n % 3 != 0)).collect();
        assert_eq!(count_marked(&grid), 668);
        assert_eq!(count_marked(&[1; 600]), 600);
        assert_eq!(count_marked(&[]), 0);
    }

    #[test]
    fn lists_marked_squares_in_order() {
        let mut grid = [0; 40];
        for at in [0, 9, 10, 19, 39] {
            grid[at] = 1;
        }
        let mut squares = [[0; 3]; 6];
        assert_eq!(list_marked(&grid, 10, -2, &mut squares), 5);
        let listed = [[0, 0, -2], [0, 9, -2], [1, 0, -2], [1, 9, -2], [3, 9, -2]];
        assert_eq!(squares[..5], listed);
    }

    #[test]
    fn lists_what_only_one_grid_marks() {
        let height = 11;
        let grid = |marks: &[usize]| {
            let mut grid = vec![0; 3 * height];
            marks.iter().for_each(|&at| grid[at] = 1);
            grid
        };
        let (before, after) = (grid(&[0, 7, 10, 25, 32]), grid(&[0, 8, 10, 12, 32]));
        let (mut left, mut arrived) = ([[9; 3]; 5], [[9; 3]; 5]);
        let counts = list_differences([&before, &after], height, -2, [&mut left, &mut arrived]);
        assert_eq!(counts, (2, 2));
        assert_eq!(left[..2], [[0, 7, -2], [2, 3, -2]]);
        assert_eq!(arrived[..2], [[0, 8, -2], [1, 1, -2]]);
    }

    #[test]
    fn groups_equal_keys_in_the_order_they_first_come_in() {
        let mut order = [9; 7];
        group_equal(&[64, 0, 64, 1 << 40, 0, 64, 8], &mut order);
        assert_eq!(order, [0, 2, 5, 1, 4, 3, 6]);
        group_equal(&[], &mut []);
    }

    #[test]
    fn splits_what_left_from_what_arrived() {
        let before = [[5, 1, -1], [5, 2, -1], [0, 0, 0], [3, 0, 0]];
        let after = [[5, 2, -1], [5, 3, -1], [0, 0, 0], [2, 9, 0], [0, 0, 1]];
        let (mut left, mut arrived) = ([[0; 3]; 4], [[0; 3]; 5]);
        let counts = split_changes(&before, &after, &mut left, &mut arrived);
        assert_eq!(counts, (2, 3));
        assert_eq!(left[..2], [[5, 1, -1], [3, 0, 0]]);
        assert_eq!(arrived[..3], [[5, 3, -1], [2, 9, 0], [0, 0, 1]]);
        assert_eq!(split_changes(&[], &after, &mut [], &mut arrived), (0, 5));
        assert_eq!(
            split_changes(&before, &before, &mut left, &mut arrived),
            (0, 0)
        );
    }

    #[test]
    fn writes_squares_as_json() {
        let write = |squares: &[Square]| {
            let mut text = vec![0; squares.len() * SQUARE_TEXT];
            let bytes = write_squares(squares, &mut text);
            String::from_utf8(text[..bytes].to_vec()).unwrap()
        };
        assert_eq!(write(&[]), "");
        assert_eq!(write(&[[0, -1, 10]]), "[0,-1,10]");
        assert_eq!(
            write(&[[i32::MIN; 3], [i32::MAX, 99, 100]]),
            "[-2147483648,-2147483648,-2147483648],[2147483647,99,100]"
        );
    }

    #[test]
    fn sorts_by_the_upper_bits_first() {
        let mut squares = [2 << 32, 1 << 32 | 1, 5 << 32 | 2, 1 << 32];
        sort_packed(&mut squares);
        assert_eq!(squares, [1 << 32, 1 << 32 | 1, 2 << 32, 5 << 32 | 2]);
    }

    #[test]
    fn neighbours_stay_inside_the_grid() {
        let before = [0; 12];
        let mut after = before;
        after[3] = 1;
        after[8] = 1;
        let mut changed = [0; 12];
        mark_changed(&before, &after, 4, &mut changed);
        assert_eq!(changed, [0, 0, 1, 1, 1, 0, 0, 1, 1, 1, 0, 0]);
    }
}
