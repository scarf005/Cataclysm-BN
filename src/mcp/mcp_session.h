#pragma once

#include <functional>
#include <optional>
#include <string>

struct input_event;

namespace bn::mcp {

/// Starts the MCP stdio transport and installs the memory client's input provider.
/// Protocol requests are serviced synchronously at the game's input boundaries.
/// Does nothing outside the headless protocol engine.
auto start_session() -> void;
/// Give the controller a window without waiting for it to close.
auto open_panel(const std::string& screen) -> void;

/// Saves the game of a client that fell behind or looks away once nothing holds part of it. A
/// prompt may hold items it has split off or a liquid it has taken out, which a save from under it
/// would lose.
class parting_save {
public:
    /// `gone` is false for a client that is still there and only asked for a save.
    explicit parting_save(std::function<auto()->void> save, const bool gone = true)
        : save_(std::move(save)),
          gone_(gone) {}
    /// For each input read until the save: true while a prompt reads, which the caller cancels;
    /// false once that is over, the game saved if the map came to read.
    auto cancels_prompt() -> bool;

private:
    std::function<auto()->void> save_;
    bool gone_;
    int cancels_ = 0;
};

/// Takes a client's wish to save the game that goes on. False when no save will follow.
auto ask_save(bool close_prompts) -> bool;
/// Works on the save that is due. Returns the input that cancels an open prompt.
auto serve_save() -> std::optional<input_event>;

/// Publishes the state between two steps of a native auto-move to a subscribed client.
auto publish_step() -> void;
/// Publishes what a running activity changed, to a client that negotiated credit delivery.
/// Does nothing without a started session.
auto publish_activity() -> void;

/// Releases the memory client callbacks after the game has finished its normal shutdown.
auto finish_session() -> void;

} // namespace bn::mcp
