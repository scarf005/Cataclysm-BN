#pragma once

#include <functional>

namespace bn::mcp {

/// Starts the MCP stdio transport and installs the memory client's input provider.
/// Protocol requests are serviced synchronously at the game's input boundaries.
/// Does nothing outside the headless protocol engine.
auto start_session() -> void;

/// Saves the game of a client that fell behind once nothing holds part of it. A prompt may hold
/// items it has split off or a liquid it has taken out, which a save from under it would lose.
class parting_save {
public:
    explicit parting_save(std::function<auto()->void> save): save_(std::move(save)) {}
    /// For each input read after the client is gone: true while a prompt reads, which the caller
    /// cancels; false once the client can be let go, the game saved if the map came to read.
    auto cancels_prompt() -> bool;

private:
    std::function<auto()->void> save_;
    int cancels_ = 0;
};

/// Publishes the state between two steps of a native auto-move to a subscribed client.
auto publish_step() -> void;
/// Publishes what a running activity changed, to a client that negotiated credit delivery.
/// Does nothing without a started session.
auto publish_activity() -> void;

/// Releases the memory client callbacks after the game has finished its normal shutdown.
auto finish_session() -> void;

} // namespace bn::mcp
