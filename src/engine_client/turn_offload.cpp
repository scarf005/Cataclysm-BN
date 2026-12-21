#include "engine_client/turn_offload.h"

#include "calendar.h"
#include "rng.h"
#include "thread_pool.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <locale>
#include <mutex>
#include <nlohmann/json.hpp>
#include <sstream>

#if defined(__unix__) || defined(__APPLE__)
#    include <fcntl.h>
#    include <poll.h>
#    include <sys/socket.h>
#    include <sys/un.h>
#    include <unistd.h>
#endif

namespace turn_offload {
using nlohmann::json;

auto configured_socket() -> std::string {
#if defined(__unix__) || defined(__APPLE__)
    if (const auto* path = std::getenv("EXP_TURN_OFFLOAD_SOCKET")) { return path; }
#endif
    return {};
}


#if defined(MSG_NOSIGNAL) || defined(SO_NOSIGPIPE)
namespace {

constexpr auto max_line = 2 * 1024 * 1024;
using clock_type = std::chrono::steady_clock;

/// One in-flight request on the game thread. The caller does not own worker shutdown.
struct connection {
    int fd = -1;
    std::string path;
    json capabilities;
    std::uint64_t id = 0;

    ~connection() { disconnect(); }
    auto disconnect() -> void {
        if (fd >= 0) { close(fd); }
        fd = -1;
    }

    auto exchange(const char* method, const json& params) -> json {
        auto line =
            json{{"jsonrpc", "2.0"}, {"id", ++id}, {"method", method}, {"params", params}}.dump();
        line += '\n';
        if (line.size() > max_line) { return nullptr; }
        const auto deadline = clock_type::now() + std::chrono::milliseconds(250);
        const auto ready = [&](short events) {
            auto p = pollfd{.fd = fd, .events = events, .revents = 0};
            const auto ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock_type::now())
                    .count();
            return ms > 0 && poll(&p, 1, ms) > 0 && (p.revents & events);
        };
        auto pending = std::string_view(line);
        while (!pending.empty()) {
            if (!ready(POLLOUT)) { return nullptr; }
#    ifdef MSG_NOSIGNAL
            constexpr auto flags = MSG_NOSIGNAL;
#    else
            constexpr auto flags = 0;
#    endif
            const auto sent = send(fd, pending.data(), pending.size(), flags);
            if (sent <= 0) { return nullptr; }
            pending.remove_prefix(sent);
        }
        line.clear();
        while (ready(POLLIN)) {
            char buf[8192];
            const auto count = recv(fd, buf, sizeof(buf), 0);
            if (count <= 0 || line.size() + count > max_line) { return nullptr; }
            line.append(buf, count);
            if (!std::memchr(buf, '\n', count)) { continue; }
            if (line.find('\0') != std::string::npos || line.find('\n') != line.size() - 1) {
                return nullptr;
            }
            const auto reply = json::parse(line, [](int depth, auto, auto&) {
                if (depth > 16) { throw std::invalid_argument("nested turn response"); }
                return true;
            });
            if (reply.at("jsonrpc") != "2.0" || !reply.at("id").is_number_unsigned()
                || reply.at("id") != id || reply.contains("error")) {
                return nullptr;
            }
            return reply.at("result");
        }
        return nullptr;
    }

    auto open_socket() -> bool {
        if (fd >= 0 && path == socket_path) { return true; }
        disconnect();
        path = socket_path;
        auto addr = sockaddr_un{};
        if (path.size() >= sizeof(addr.sun_path)) { return false; }
        addr.sun_family = AF_UNIX;
        std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
        fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 || fcntl(fd, F_SETFL, O_NONBLOCK) < 0) {
            return false;
        }
#    ifndef MSG_NOSIGNAL
        const auto on = 1;
        if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on)) < 0) { return false; }
#    endif
        if (connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
            return false;
        }
        const auto hello = exchange("exp.offload.hello", json::object());
        capabilities = hello.at("capabilities");
        return hello.at("version") == "0.1" && capabilities.is_array()
            && std::ranges::all_of(capabilities, [](const auto& cap) { return cap.is_string(); });
    }

    auto supports(const json& step) const -> bool {
        const auto name = "turn_" + step.at("step").get<std::string>();
        return std::ranges::any_of(capabilities, [&](const auto& cap) { return cap == name; });
    }
};

auto state(const cata_default_random_engine& engine) -> unsigned {
    auto stream = std::ostringstream{};
    stream.imbue(std::locale::classic());
    stream << engine;
    return std::stoul(stream.str());
}

auto bounded(const json& value, unsigned limit) -> bool {
    return value.is_number_unsigned() && value.get<std::uint64_t>() <= limit;
}

/// Validate every delta before exposing any of them, including the description draw
/// on a copy of BN's engine (distribution algorithms can differ across platforms).
struct transaction {
    cata_default_random_engine expected;

    auto valid(const json& input, const json& delta) -> bool {
        const auto& name = input.at("step");
        if (delta.at("step") != name) { return false; }
        if (name == "hourly_rot") {
            const auto& points = delta.at("points");
            return points.is_array() && points.size() == input.at("temperatures_mc").size()
                && std::ranges::all_of(points, [](const auto& n) { return bounded(n, 21240); });
        }
        if (name == "sound_reach") {
            return bounded(delta.at("distance"), 250) && delta.at("distance") > input.at("radius");
        }
        if (name == "horde_decay") {
            return bounded(delta.at("population"), input.at("population").get<unsigned>())
                && bounded(delta.at("radius"), input.at("radius").get<unsigned>());
        }
        if (name == "scent_decay") {
            const auto& values = delta.at("values");
            return values.is_array() && values.size() == input.at("values").size()
                && std::ranges::all_of(
                       values,
                       [](const auto& v) { return bounded(v, std::numeric_limits<int>::max()); })
                && delta.at("any").get<bool>() == std::ranges::any_of(values, [](const auto& v) {
                       return v > 0;
                   });
        }
        if (name != "footsteps") { return false; }
        const auto& sounds = delta.at("sounds");
        auto index = size_t{0};
        for (const auto& a : input.at("arrivals")) {
            if (a.at("flies").get<bool>()) { continue; }
            const auto& s = sounds.at(index++);
            const auto& choices = a.at("descriptions");
            const auto description =
                choices.empty()
                    ? json("indistinct footsteps.")
                    : choices.at(
                          std::uniform_int_distribution<int>(0, choices.size() - 1)(expected));
            const auto& at = s.at("at");
            if (at != a.at("to")
                || !std::ranges::all_of(at, [](const auto& v) { return v.is_number_integer(); })
                || s.at("faction") != a.at("faction") || s.at("description") != description
                || !bounded(s.at("volume_db"), 90) || s.at("volume_db") < 30
                || s.at("volume_db").get<unsigned>() % 10 != 0) {
                return false;
            }
        }
        return sounds.is_array() && index == sounds.size();
    }
};
} // namespace
#endif

auto request(json params) -> json {
#if defined(MSG_NOSIGNAL) || defined(SO_NOSIGPIPE)
    if (socket_path.empty() || is_pool_worker_thread()) { return nullptr; }
    static auto lock = std::mutex{};
    const auto guard = std::unique_lock(lock, std::try_to_lock);
    if (!guard) { return nullptr; }
    static auto client = connection{};
    const auto turn = calendar::turn;
    const auto original = rng_get_engine();
    try {
        if (!client.open_socket()) {
            client.disconnect();
            return nullptr;
        }
        if (!client.supports(params)) { return nullptr; }
        const auto batch = params.at("step") == "batch";
        if (batch) {
            const auto& steps = params.at("steps");
            if (!steps.is_array() || steps.empty()) { return nullptr; }
            for (const auto& step : steps) {
                if (!client.supports(step) || step.at("step") == "batch" || step.contains("rng")) {
                    return nullptr;
                }
            }
        }
        params["rng"] = state(original);
        auto result = client.exchange("exp.offload.turn", params);
        auto check = transaction{.expected = original};
        auto valid = result.at("step") == params.at("step");
        if (batch) {
            const auto& steps = params.at("steps");
            const auto& deltas = result.at("deltas");
            valid = valid && deltas.is_array() && deltas.size() == steps.size();
            for (auto i = size_t{0}; valid && i < steps.size(); ++i) {
                valid = !deltas.at(i).contains("rng") && check.valid(steps.at(i), deltas.at(i));
            }
        } else {
            valid = valid && check.valid(params, result);
        }
        const auto& rng = result.at("rng");
        if (valid && bounded(rng, 2147483646) && rng == state(check.expected)
            && calendar::turn == turn && rng_get_engine() == original) {
            if (check.expected != original) { rng_get_engine().seed(rng.get<unsigned>()); }
            return result;
        }
    } catch (const std::exception&) {
        // Missing, malformed or unrepresentable fields invalidate the entire reply.
    }
    client.disconnect();
#else
    (void)params;
#endif
    return nullptr;
}

auto hourly_rot(int temperature_mc) -> std::optional<int> {
    const auto result = request({{"step", "hourly_rot"}, {"temperatures_mc", {temperature_mc}}});
    if (result.is_null()) { return std::nullopt; }
    return result.at("points").at(0).get<int>();
}

auto sound_reach(envelope input) -> std::optional<int> {
    if (input.radius < 1 || input.radius > 120 || input.volume < 0 || input.volume > 19100
        || input.absorption < 0) {
        return std::nullopt;
    }
    const auto result = request(
        {{"step", "sound_reach"},
         {"radius", input.radius},
         {"volume", input.volume},
         {"absorption", input.absorption}});
    if (result.is_null()) { return std::nullopt; }
    return result.at("distance").get<int>();
}

auto decay_group(unsigned& population, unsigned& radius) -> bool {
    const auto result = request(
        {{"step", "horde_decay"}, {"population", population}, {"radius", radius}, {"dying", true}});
    if (result.is_null()) { return false; }
    population = result.at("population").get<unsigned>();
    radius = result.at("radius").get<unsigned>();
    return true;
}

auto wash_scent(std::span<int> values) -> std::optional<bool> {
    const auto result = request({{"step", "scent_decay"}, {"values", json(values)}});
    if (result.is_null()) { return std::nullopt; }
    std::ranges::copy(result.at("values"), values.begin());
    return result.at("any").get<bool>();
}

auto footsteps(const arrival& input) -> std::optional<footstep> {
    const auto entry = json{
        {"to", input.to},
        {"volume_ml", input.volume_ml},
        {"flies", input.flies},
        {"digging", input.digging},
        {"loud", input.loud},
        {"faction", input.faction},
        {"descriptions", input.descriptions}};
    const auto result = request({{"step", "footsteps"}, {"arrivals", {entry}}});
    if (result.is_null() || input.flies) { return std::nullopt; }
    const auto& sound = result.at("sounds").at(0);
    return footstep{.volume = sound.at("volume_db").get<short>(),
                    .description = sound.at("description").get<std::string>()};
}
} // namespace turn_offload
