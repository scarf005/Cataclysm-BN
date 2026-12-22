#pragma once

#include <memory>

class mapgen_function;

enum class mapgen_result_status : int {
    not_generated,
    generated,
    needs_main_thread,
};

struct mapgen_result {
    mapgen_result_status status = mapgen_result_status::not_generated;
    std::shared_ptr<mapgen_function> selected_mapgen;

    auto is_generated() const -> bool;
    auto needs_main_thread() const -> bool;
};
