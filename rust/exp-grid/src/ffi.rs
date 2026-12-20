//! The C interface, declared for C++ in `exp_grid.h`.

use crate::Square;
use std::slice::{from_raw_parts, from_raw_parts_mut};

/// # Safety
/// `lights` and `seen` each point to `squares` values, and do not overlap.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn exp_grid_mark_clear(
    lights: *const u32,
    squares: usize,
    clear: u32,
    seen: *mut u8,
) {
    let (lights, seen) = unsafe {
        (
            from_raw_parts(lights, squares),
            from_raw_parts_mut(seen, squares),
        )
    };
    crate::mark_clear(lights, clear, seen);
}

/// # Safety
/// `before`, `after` and `changed` each point to `squares` values, and `changed` overlaps neither.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn exp_grid_mark_changed(
    before: *const u8,
    after: *const u8,
    squares: usize,
    height: usize,
    changed: *mut u8,
) {
    let (before, after, changed) = unsafe {
        (
            from_raw_parts(before, squares),
            from_raw_parts(after, squares),
            from_raw_parts_mut(changed, squares),
        )
    };
    crate::mark_changed(before, after, height, changed);
}

/// The slice of a C array, whose pointer may be null when it is empty.
unsafe fn list<'a, T>(values: *const T, count: usize) -> &'a [T] {
    if count == 0 {
        return &[];
    }
    unsafe { from_raw_parts(values, count) }
}

/// `list` of an array to write to.
unsafe fn list_mut<'a, T>(values: *mut T, count: usize) -> &'a mut [T] {
    if count == 0 {
        return &mut [];
    }
    unsafe { from_raw_parts_mut(values, count) }
}

/// # Safety
/// `grid` points to `squares` values, or to anything when `squares` is 0.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn exp_grid_count_marked(grid: *const u8, squares: usize) -> usize {
    crate::count_marked(unsafe { list(grid, squares) })
}

/// The grid of one level.
#[repr(C)]
pub struct Level {
    grid: *const u8,
    squares: usize,
    height: usize,
    level: i32,
}

/// # Safety
/// `level.grid` points to `level.squares` values and `squares` to `room` others.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn exp_grid_list_marked(
    level: &Level,
    squares: *mut Square,
    room: usize,
) -> usize {
    let (grid, squares) = unsafe { (list(level.grid, level.squares), list_mut(squares, room)) };
    crate::list_marked(grid, level.height, level.level, squares)
}

/// # Safety
/// `before` and the grid of `after` each point to as many values as `after.squares` says, `left`
/// points to `*left_count` values and `arrived` to `*arrived_count`, and no two of them overlap.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn exp_grid_list_differences(
    before: *const u8,
    after: *const Level,
    left: *mut Square,
    left_count: *mut usize,
    arrived: *mut Square,
    arrived_count: *mut usize,
) {
    let level = unsafe { &*after };
    let grids = unsafe { [list(before, level.squares), list(level.grid, level.squares)] };
    let (left_count, arrived_count) = unsafe { (&mut *left_count, &mut *arrived_count) };
    let lists = unsafe {
        [
            list_mut(left, *left_count),
            list_mut(arrived, *arrived_count),
        ]
    };
    (*left_count, *arrived_count) =
        crate::list_differences(grids, level.height, level.level, lists);
}

/// # Safety
/// `keys` and `order` each point to `count` values, and do not overlap.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn exp_grid_group_equal(keys: *const u64, count: usize, order: *mut u32) {
    let (keys, order) = unsafe { (list(keys, count), list_mut(order, count)) };
    crate::group_equal(keys, order);
}

/// # Safety
/// `before` and `left` each point to `*left_count` values, `after` and `arrived` to
/// `*arrived_count`, and no two of them overlap.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn exp_grid_split_changes(
    before: *const Square,
    after: *const Square,
    left: *mut Square,
    left_count: &mut usize,
    arrived: *mut Square,
    arrived_count: &mut usize,
) {
    let (before, after) = unsafe { (list(before, *left_count), list(after, *arrived_count)) };
    let (left, arrived) = unsafe {
        (
            list_mut(left, *left_count),
            list_mut(arrived, *arrived_count),
        )
    };
    (*left_count, *arrived_count) = crate::split_changes(before, after, left, arrived);
}

/// # Safety
/// `squares` points to `count` values, or to anything when `count` is 0.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn exp_grid_sort_packed(squares: *mut u64, count: usize) {
    crate::sort_packed(unsafe { list_mut(squares, count) });
}

/// # Safety
/// `squares` points to `count` values and `text` to `count * crate::SQUARE_TEXT` others.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn exp_grid_write_squares(
    squares: *const Square,
    count: usize,
    text: *mut u8,
) -> usize {
    let (squares, text) = unsafe {
        (
            list(squares, count),
            list_mut(text, count * crate::SQUARE_TEXT),
        )
    };
    crate::write_squares(squares, text)
}
