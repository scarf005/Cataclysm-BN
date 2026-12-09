#include "craft/requirement_choice.h"

#include "color.h"
#include "output.h"
#include "requirements.h"
#include "ui.h"
#include "utils/string_utils.h"

#include <climits>
#include <ranges>

auto requirement_choice_entry(const requirement_data& req, const requirement_choice_options& opts)
    -> uilist_entry {
    using namespace std::views;
    const auto components = [&](const int width) {
        return req.get_folded_components_list(
            width, c_light_gray, opts.inv, opts.filter, opts.batch, "",
            requirement_display_flags::no_unavailable);
    };
    // Unfolded, each line after the "Components required:" header has one group and a "> "
    // prefix.
    const auto groups =
        components(INT_MAX) | drop(1)
        | transform([](const std::string& line) { return line.substr(2); })
        | std::ranges::to<std::vector>();
    return uilist_entry(::join(groups, "; "), ::join(components(TERMX - 4), "\n"));
}
