#pragma once

#include <functional>
#include <string>

/// Runs each test case in a process of its own, forked from this one, which has loaded the game
/// data.
///
/// build-scripts/run-test-parts.py writes a line to the standard input for each case: a number, the
/// path of the log and the pattern for Catch, with tabs between them. This process answers with
/// "fork: ready", "fork: started NUMBER PROCESS" and "fork: ended NUMBER STATUS SECONDS", where
/// STATUS is what wait() gives. It ends when the input ends, and with it the cases that still run.
///
/// `run` gets the pattern and returns the exit code of the process.
auto serve_forked_cases(
    const std::string& user_dir, const std::function<auto(const std::string&)->int>& run) -> int;

/// Whether `body` runs without a failed assertion or a logged error in a process of its own, forked
/// from this one. So it has the game data without reading it, and may leave its data and world as
/// it likes. It starts with the state after `clear_all_state` in a copy of the user folder.
auto passes_in_own_process(const std::function<auto()->void>& body) -> bool;

/// The failed assertions of this process so far.
auto failed_assertions() -> int;

/// Whether the state is that after `clear_all_state`, so that the next call has nothing to do. The
/// process of a test case starts like that. A case that changes state before its first
/// `clear_all_state` says so.
auto set_state_is_clear(bool is_clear) -> void;
