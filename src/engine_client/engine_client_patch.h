#pragma once

#include "engine_client/engine_client_session.h"

#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace engine_client {

/// A capture that names the cells that may differ from the previous capture instead of listing
/// every cell, so that publishing it costs what changed. A cell the patch does not name equals the
/// previous one.
struct world_patch {
    /// Every section. Its cells stay empty, unless the patch is exhaustive.
    world_state world;
    /// The named cells the avatar knows now, in the order of their positions. Each differs from the
    /// previous state.
    std::vector<cell> cells = {};
    /// The named cells the avatar knows nothing about now; it leaves out those the previous state
    /// did not hold.
    std::set<position> unknown = {};
    /// `world` is whole and names no cell apart: a previous cell it does not hold is forgotten.
    bool exhaustive = false;
};
/// The capture of `world_capture_fn` as a patch over `previous`, the state published last, naming
/// only the cells that can differ. `consecutive`: `previous` is the state the previous patch stood
/// for. A patch must give exactly the publication of `world_capture_fn`; the oracle checks it.
using world_patch_fn = auto (*)(const snapshot& previous, bool consecutive) -> world_patch;

/// Publishes the boundaries of a session as patches, at a cost of what each patch names. Give one
/// to `session::set_world_publisher`.
/// Example: `session.set_world_publisher(std::make_shared<patch_publisher>(&world::capture_world,
/// &world::capture_patch))`.
class patch_publisher final: public world_publisher {
public:
    patch_publisher(world_capture_fn whole, world_patch_fn patch);
    auto publish(event_stream& stream, const publish_request& boundary)
        -> std::optional<std::vector<public_event>> override;
    /// With the oracle on, every publication made from a patch is checked against the publication
    /// of a whole capture: the same events and the same state, or the difference is recorded (and
    /// the process aborts when `BN_CAPTURE_ORACLE` is set). Costs a whole capture and diff per
    /// publication.
    auto set_oracle(bool on) -> void;
    auto oracle_mismatches() const -> const std::vector<std::string>&;

private:
    world_capture_fn whole_;
    world_patch_fn patch_;
    /// The epoch and revision of the state the last patch stood for, which the next one builds on;
    /// none when no stream has such a state. Messages and animations leave the revision as it is, a
    /// change published as several events raises it by each of them.
    std::optional<std::pair<std::string, counter>> continues_;
    bool oracle_ = false;
    bool oracle_aborts_ = false;
    std::vector<std::string> oracle_mismatches_;
    auto check_oracle(
        event_stream& stream, const state_value& before, const std::vector<public_event>& events)
        -> void;
};

} // namespace engine_client
