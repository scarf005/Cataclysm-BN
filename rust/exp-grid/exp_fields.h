#pragma once

#include <cstddef>
#include <cstdint>

// The C interface of the `fields` module of the exp-grid crate: one turn of the fields of a map,
// which is made of blocks of 12 x 12 squares. A square is y * 12 + x.
extern "C" {
/// What a square is like.
enum exp_field_square_fact : std::uint32_t {
    EXP_BLOCKED = 1U << 0,
    EXP_PERMEABLE = 1U << 1,
    EXP_WATER = 1U << 2,
    EXP_NO_FLOOR = 1U << 3,
    EXP_OPEN_BELOW = 1U << 4,
    EXP_PIT = 1U << 5,
    EXP_CONTAINER = 1U << 6,
    EXP_TERRAIN_BURNS = 1U << 7,
    EXP_TERRAIN_SLOW = 1U << 8,
    EXP_TERRAIN_ASHES = 1U << 9,
    EXP_FURNITURE_BURNS = 1U << 10,
    EXP_FURNITURE_SLOW = 1U << 11,
    EXP_FURNITURE_ASHES = 1U << 12,
    EXP_TERRAIN_FUNGUS = 1U << 13,
    EXP_FURNITURE_FUNGUS = 1U << 14,
    EXP_FUEL_ITEMS = 1U << 15,
};
/// What one level of a kind of field does.
struct exp_field_level {
    std::int32_t upgrade_chance;
    std::int32_t upgrade_every;
    std::int32_t radiation_low;
    std::int32_t radiation_high;
};
/// A kind of field. Times are in turns.
struct exp_field_kind {
    const char* name;
    std::size_t name_length;
    const exp_field_level* levels;
    std::size_t level_count;
    std::int32_t half_life;
    std::int32_t spread;
    std::int32_t outdoor_aging;
    std::int32_t water_aging;
    std::int32_t strongest;
    /// The kind that it throws around itself, or -1.
    std::int32_t throws;
    bool gas;
    bool dangerous;
    bool conducts;
    bool flammable;
    bool adds_time;
    bool has_fire;
};
struct exp_fields_rule_set;
/// The kinds of a game, numbered by their place in the list.
auto exp_fields_rules(const exp_field_kind* kinds, std::size_t count) -> exp_fields_rule_set*;
void exp_fields_free_rules(exp_fields_rule_set* rules);

/// A field on a square.
struct exp_field {
    std::uint8_t square;
    bool alive;
    bool conducted;
    std::uint16_t kind;
    std::int32_t level;
    std::int32_t age;
    /// For a fire, the turns that the items which it burns this turn feed it. For a field that
    /// pushes items, how many wait.
    float feed;
};
/// A block that the turn asked for. The fields are in the order in which their squares are to be
/// processed.
struct exp_field_block {
    std::uint32_t facts[144];
    const exp_field* fields;
    std::size_t field_count;
    /// Whether time passes here. A field that reaches such a block takes part in the same turn.
    bool active;
};
/// Where a block is: x and y count blocks, z counts levels.
struct exp_field_block_pos {
    std::int32_t at[3];
};
/// The block that a turn asks for. `due` says that the turn processes it.
struct exp_field_request {
    std::int32_t at[3];
    bool due;
};
struct exp_fields_turn_input {
    const exp_fields_rule_set* rules;
    const exp_field_block_pos* due;
    std::size_t due_count;
    void* context;
    /// Fills in the block at a place and returns true, or returns false if there is none. The list
    /// of fields must last until the next call.
    bool (*load)(void* context, const exp_field_request* request, exp_field_block* out);
    std::uint64_t seed;
    std::int32_t turn;
    /// How many turns of the calendar this one stands for.
    std::int32_t turns;
};
/// A square whose fields the turn changed, and the fields that it has now.
struct exp_field_square {
    std::int32_t block[3];
    std::uint32_t square;
    std::uint32_t first;
    std::uint32_t count;
};
enum exp_field_effect_kind : std::uint32_t {
    EXP_TERRAIN_TO_DIRT = 0,
    EXP_FURNITURE_GONE = 1,
    EXP_FURNITURE_TO_ASH = 2,
    EXP_RADIATION = 3,
    EXP_PUSH = 4,
};
struct exp_field_effect {
    std::int32_t block[3];
    std::uint32_t square;
    exp_field_effect_kind what;
    std::int32_t dose;
    std::int32_t to_block[3];
    std::uint32_t to_square;
};
struct exp_field_processed {
    std::int32_t block[3];
    bool burning;
};
struct exp_fields_result {
    const exp_field_square* squares;
    std::size_t square_count;
    const exp_field* fields;
    std::size_t field_count;
    const exp_field_effect* effects;
    std::size_t effect_count;
    /// The blocks that were processed, those of `due` and those that their fields reached.
    const exp_field_processed* processed;
    std::size_t processed_count;
};
/// Processes one turn of the listed blocks, which are those with fields. The same blocks, rules and seed give the same result.
auto exp_fields_turn(const exp_fields_turn_input* input) -> exp_fields_result*;
void exp_fields_free(exp_fields_result* result);
}
