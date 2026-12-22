#pragma once

/// How a monster with a Lua attitude function answers, on this thread, while the scope lives.
///
/// The function may change the game, so what only describes the game must not run it. A capture for
/// a client runs it for the creatures the avatar sees and records what it says of the avatar; the
/// reads that follow take the record. A monster without one answers by the stock rules.
class lua_attitude_scope {
public:
    enum class use { run, record, recorded };
    /// `record` forgets the last record first.
    explicit lua_attitude_scope(use now);
    ~lua_attitude_scope();
    lua_attitude_scope(const lua_attitude_scope&) = delete;
    auto operator=(const lua_attitude_scope&) -> lua_attitude_scope& = delete;

private:
    use before;
};
