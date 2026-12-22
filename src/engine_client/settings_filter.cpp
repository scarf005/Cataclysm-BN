#include "engine_client/settings_filter.h"

#include "translations.h"
#include "utils/string_utils.h"

#include <algorithm>
#include <iterator>
#include <ranges>
#include <utility>

namespace engine_client {

/// Publish the text input used to filter this list.
auto settings_filter::offer() const -> affordance {
    return invoke_affordance({.id = id_, .label = _("Filter"), .args = {.text = text_shape{}}});
}

/// Attach the current query and search action to the list.
auto settings_filter::list(list_options options) const -> component {
    options.filterable = true;
    options.filter = text_;
    options.search = id_;
    return engine_client::list(std::move(options));
}

/// Consume only text submitted to this filter.
auto settings_filter::read(const std::optional<invoked_affordance>& call) -> bool {
    if (!call || call->affordance_id != id_ || !call->args.text) { return false; }
    text_ = *call->args.text;
    return true;
}

/// Restore the full list without moving the cursor.
auto settings_filter::clear() -> void { text_.clear(); }

/// Check whether a query restricts the list.
auto settings_filter::active() const -> bool { return !text_.empty(); }

/// Distinguish an empty search result from an unfiltered list.
auto settings_filter::no_matches() const -> bool { return active() && matches_.empty(); }

/// Check membership using the original row index.
auto settings_filter::visible(int index) const -> bool {
    return !active() || std::ranges::binary_search(matches_, index);
}

/// Rebuild matches after edits and keep the cursor on a matching row when possible.
auto settings_filter::refresh(const std::vector<std::string>& labels, int& cursor) -> void {
    if (!active()) { return; }
    matches_.clear();
    for (const auto index : std::views::iota(0, static_cast<int>(labels.size()))) {
        if (lcmatch(labels[index], text_)) { matches_.push_back(index); }
    }
    if (!matches_.empty() && !visible(cursor)) { cursor = matches_.front(); }
}

/// Wrap vertical movement across matches and leave other actions to the screen.
auto settings_filter::navigate(const std::string& action, int& cursor) const -> bool {
    if (!active() || (action != "UP" && action != "DOWN")) { return false; }
    if (!matches_.empty()) {
        if (action == "UP") {
            const auto at = std::ranges::lower_bound(matches_, cursor);
            cursor = at == matches_.begin() ? matches_.back() : *std::prev(at);
        } else {
            const auto next = std::ranges::upper_bound(matches_, cursor);
            cursor = next == matches_.end() ? matches_.front() : *next;
        }
    }
    return true;
}

} // namespace engine_client
