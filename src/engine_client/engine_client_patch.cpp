#include "engine_client/engine_client_patch.h"

#include "profile.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <map>
#include <ranges>
#include <utility>

namespace engine_client {

namespace {
/// The changes that turn `from` into the state that `patch` captures. `next` is that state, without
/// its cells unless the patch is exhaustive. The result is `diff` of the whole state, found from
/// only the named cells, which it takes out of the patch.
auto diff_patch(const state_value& from, const state_value& next, world_patch& patch) -> changes {
    ZoneScopedN("engine_client_diff");
    if (patch.exhaustive) { return diff(from, next); }
    auto result = diff_sections(from, next);
    result.cells = std::move(patch.cells);
    // Cells outside a new coverage are dropped by the coverage itself.
    const auto survives = [&](const position& at) {
        return !result.coverage || inside(*result.coverage, at);
    };
    for (const auto& at : patch.unknown) {
        if (from.world.cells.contains(at) && survives(at)) { result.forgotten.push_back(at); }
    }
    return result;
}

/// What `apply` does to the cells of a state. The changed ones are in the order of the state, where
/// most follow the one before.
auto adopt_cells(std::map<position, cell>& cells, const changes& delta) -> void {
    if (delta.coverage) {
        std::erase_if(cells, [&](const auto& entry) {
            return !inside(*delta.coverage, entry.first);
        });
    }
    for (const auto& at : delta.forgotten) { cells.erase(at); }
    auto next = cells.begin();
    for (const auto& value : delta.cells) {
        if (next != cells.end() && next->first < value.at) { next = cells.lower_bound(value.at); }
        if (next != cells.end() && next->first == value.at) {
            next->second = value;
        } else {
            next = cells.emplace_hint(next, value.at, value);
        }
        ++next;
    }
}
} // namespace

patch_publisher::patch_publisher(const world_capture_fn whole, const world_patch_fn patch)
    : whole_(whole),
      patch_(patch),
      // Conformance runs set it for the whole process: any publication a patch gets wrong ends the
      // game.
      oracle_(std::getenv("BN_CAPTURE_ORACLE") != nullptr),
      oracle_aborts_(oracle_) {}

auto patch_publisher::set_oracle(const bool on) -> void { oracle_ = on; }

auto patch_publisher::oracle_mismatches() const -> const std::vector<std::string>& {
    return oracle_mismatches_;
}

auto patch_publisher::publish(event_stream& stream, const publish_request& boundary)
    -> std::optional<std::vector<public_event>> {
    const auto state_of = [](const event_stream& of) {
        const auto& at = of.current_but_cells().at;
        return std::pair(at.epoch, at.revision);
    };
    const auto consecutive = std::exchange(continues_, std::nullopt) == state_of(stream);
    auto patch = patch_(stream.current(), consecutive);
    const auto& current = stream.current().value;
    if (!validate_boundary(boundary.next.interaction)
        || removes_value(current.world, patch.world)) {
        return std::nullopt;
    }
    auto before = oracle_ ? std::optional(current) : std::nullopt;
    auto next =
        state_value{.interaction = boundary.next.interaction, .world = std::move(patch.world)};
    ZoneScopedN("engine_client_stream_publish");
    auto published = stream.publish_delta(
        {.delta = diff_patch(current, next, patch),
         .command = boundary.command,
         .adopt = [&](state_value& value, const std::vector<public_event>& events) {
             if (patch.exhaustive) {
                 value = std::move(next);
                 return delta_request::rest{};
             }
             auto cells = std::move(value.world.cells);
             value = std::move(next);
             value.world.cells = std::move(cells);
             return delta_request::rest{[events](state_value& state) {
                 for (const auto& event : events) {
                     adopt_cells(state.world.cells, event.value().delta);
                 }
             }};
         }});
    if (!published) { return std::nullopt; }
    continues_ = state_of(stream);
    if (before) { check_oracle(stream, *before, *published); }
    return std::move(*published);
}

auto patch_publisher::check_oracle(
    event_stream& stream, const state_value& before, const std::vector<public_event>& events)
    -> void {
    const auto& now = stream.current().value;
    const auto full = state_value{.interaction = now.interaction, .world = whole_()};
    const auto expected = diff(before, full);
    // A change published as several events is the first one's with the cells and the forgotten
    // squares of the others.
    auto actual = events.empty() ? changes{} : events.front().value().delta;
    for (const auto& event : events | std::views::drop(1)) {
        const auto& rest = event.value().delta;
        std::ranges::copy(rest.cells, std::back_inserter(actual.cells));
        std::ranges::copy(rest.forgotten, std::back_inserter(actual.forgotten));
    }
    auto differs = std::string{};
    const auto note = [&](const char* section, const bool same) {
        if (!same) { differs += std::string(" ") + section; }
    };
    note("coverage", actual.coverage == expected.coverage);
    note("view", actual.view == expected.view);
    note("cells", actual.cells == expected.cells);
    note("forgotten", actual.forgotten == expected.forgotten);
    note("entities", actual.entities == expected.entities);
    note("gone", actual.gone == expected.gone);
    note("avatar", actual.avatar == expected.avatar && actual.avatar_kept == expected.avatar_kept);
    note("environment", actual.environment == expected.environment);
    note("route", actual.route == expected.route);
    note("interaction",
         actual.interaction.has_value() == expected.interaction.has_value()
             && (!actual.interaction || same_boundary(*actual.interaction, *expected.interaction))
             && actual.actions_unchanged == expected.actions_unchanged);
    note("state", same_state(now, full));
    if (differs.empty()) { return; }
    oracle_mismatches_.push_back("patch publication differs from the full capture in:" + differs);
    std::cerr << "engine_client: " << oracle_mismatches_.back() << std::endl;
    if (oracle_aborts_) { std::abort(); }
    // Go on from the full capture, so that one miss does not hide the next.
    static_cast<void>(stream.rebase(full));
    continues_.reset();
}

} // namespace engine_client
