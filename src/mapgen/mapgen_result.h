#pragma once

enum class mapgen_result_status : int {
    not_generated,
    generated,
    needs_main_thread,
};

struct mapgen_result {
    mapgen_result_status status = mapgen_result_status::not_generated;

    auto is_generated() const -> bool;
    auto needs_main_thread() const -> bool;
};
