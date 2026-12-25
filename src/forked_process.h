#pragma once

namespace calculation { struct server; }

/// For a test process that fork() made from one that has the game data loaded.
///
/// Only the thread that called fork() comes along, and exp-server knows the moods and records of one
/// game. So the new process starts its own threads and tells its own server everything again.
namespace forked_process
{

/// Ask this server from now on, also after a test asked another one.
auto use_server( const calculation::server &own ) -> void;
auto start_threads() -> void;
/// The next character without a mood of its own opens a session.
auto forget_moods() -> void;
auto forget_records() -> void;

} // namespace forked_process
