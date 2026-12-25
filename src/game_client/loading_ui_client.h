#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace game_client {
/// One loading screen state as every client sees it. `image.path` is relative to the base path.
struct loading_image_info {
    std::string path;
    std::optional<std::string> author;
};
struct loading_progress {
    std::string title;
    std::vector<std::string> entries;
    std::size_t index = 0;
    std::optional<loading_image_info> image;
    bool done = false;
};
/// Receives each loading_ui step on the game thread, and `done` when a loading_ui that showed
/// anything ends. Unset means nobody but the native screen observes loading. Only the thread that
/// set it calls it: on any other one a loading_ui or a waiting_notice tells nothing.
using loading_observer = auto (*)(const loading_progress&) -> void;
auto set_loading_observer(loading_observer observer) -> void;

/// Shows clients that the game is loading while the game thread waits without a loading_ui.
/// Short waits show nothing.
class waiting_notice {
public:
    waiting_notice() = default;
    waiting_notice(const waiting_notice&) = delete;
    auto operator=(const waiting_notice&) -> waiting_notice& = delete;
    ~waiting_notice();
    /// Call it several times a second. Only the game thread shows anything.
    auto refresh() -> void;

private:
    std::chrono::steady_clock::time_point next_ =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    bool shown_ = false;
};
} // namespace game_client
