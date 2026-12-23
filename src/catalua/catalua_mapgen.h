#pragma once

#include "catalua_sol.h"
#include "catalua_sol_fwd.h"
#include "sol/sol.hpp"

#include <string>

class mapgendata;

/// A generator of overmap terrain squares in Lua.
class mapgen_function_lua {
public:
    explicit mapgen_function_lua(const std::string& func);

    /// Only the main thread may call this.
    auto generate(mapgendata& dat) const -> void;

private:
    sol::protected_function generate_func;
};
