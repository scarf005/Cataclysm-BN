#pragma once

#include <cstddef>
#include <cstdint>

// The C interface of the exp-grid crate. A grid stores the square (x, y) at x * height + y.
extern "C" {
/// Marks with 1 the squares whose light level is in the bit set `clear`, and the rest with 0.
void exp_grid_mark_clear(
    const std::uint32_t* lights, std::size_t squares, std::uint32_t clear, std::uint8_t* seen);
/// Sets to 1 the squares of `changed` where the two grids differ, and their four neighbours.
void exp_grid_mark_changed(
    const std::uint8_t* before, const std::uint8_t* after, std::size_t squares, std::size_t height,
    std::uint8_t* changed);
/// A square of a list: x, y and level. Lists are in the order of level, x and y.
using exp_grid_square = std::int32_t[3];
/// Counts the squares of a grid that are 1, where the others are 0.
auto exp_grid_count_marked(const std::uint8_t* grid, std::size_t squares) -> std::size_t;
/// The grid of one level.
struct exp_grid_level {
    const std::uint8_t* grid;
    std::size_t squares;
    std::size_t height;
    std::int32_t level;
};
/// Lists the squares of the level that are 1, where the others are 0, and returns how many they
/// are, for which `squares` has `room`.
auto exp_grid_list_marked(const exp_grid_level* level, exp_grid_square* squares, std::size_t room)
    -> std::size_t;
/// Lists the squares only `before` holds in `left`, and those only `after` holds in `arrived`. The
/// counts hold the sizes of the two lists, which `left` and `arrived` have room for, and take how
/// many squares were listed.
void exp_grid_split_changes(
    const exp_grid_square* before, const exp_grid_square* after, exp_grid_square* left,
    std::size_t* left_count, exp_grid_square* arrived, std::size_t* arrived_count);
/// Lists the squares of a level that only one of two grids marks: those of `before` in `left`, those
/// of `after` in `arrived`. The counts give the room of the lists and take how many were listed.
void exp_grid_list_differences(
    const std::uint8_t* before, const exp_grid_level* after, exp_grid_square* left,
    std::size_t* left_count, exp_grid_square* arrived, std::size_t* arrived_count);
/// Lists in `order` the indexes of the keys with those of equal keys together: the groups in the
/// order their keys first come in, and each group in its own order.
void exp_grid_group_equal(const std::uint64_t* keys, std::size_t count, std::uint32_t* order);
/// Sorts squares that are packed as numbers, the rank of the square in the upper bits.
void exp_grid_sort_packed(std::uint64_t* squares, std::size_t count);
/// The most bytes `exp_grid_write_squares` writes for a square.
inline constexpr auto exp_grid_square_text = std::size_t{38};
/// Writes the squares as JSON arrays with commas between them and returns how many bytes they take.
/// `text` has room for `exp_grid_square_text` bytes a square.
auto exp_grid_write_squares(const exp_grid_square* squares, std::size_t count, char* text)
    -> std::size_t;
}
