#pragma once

#include <functional>

class inventory;
class item;
struct requirement_data;
struct uilist_entry;

/// Inventory, item filter and batch size to count available components with.
struct requirement_choice_options {
    const inventory& inv;
    const std::function<auto(const item&)->bool>& filter;
    int batch = 1;
};

/// Returns the menu entry for one set of components that a recipe can use.
/// The entry text shows the components on one line. The entry description shows them folded.
auto requirement_choice_entry(const requirement_data& req, const requirement_choice_options& opts)
    -> uilist_entry;
