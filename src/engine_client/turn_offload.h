#pragma once

#include <array>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace turn_offload {

/// Read once so disabled hot paths only check the cached configuration.
auto configured_socket() -> std::string;
inline auto socket_path = configured_socket();

/// Synchronous transaction. A null result leaves the calling engine untouched.
auto request(nlohmann::json params) -> nlohmann::json;
auto hourly_rot(int temperature_mc) -> std::optional<int>;

struct envelope {
    int radius;
    short volume;
    short absorption;
};
auto sound_reach(envelope input) -> std::optional<int>;
auto decay_group(unsigned& population, unsigned& radius) -> bool;
auto wash_scent(std::span<int> values) -> std::optional<bool>;

struct arrival {
    std::array<int, 3> to;
    long long volume_ml;
    bool flies;
    bool digging;
    bool loud;
    std::string faction;
    std::vector<std::string> descriptions;
};
struct footstep {
    short volume;
    std::string description;
};
auto footsteps(const arrival& input) -> std::optional<footstep>;

} // namespace turn_offload
