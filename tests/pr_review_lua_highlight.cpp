#include "catch/catch.hpp"

#include "string_editor_window.h"

// The Lua console builds its editor options this way (src/catalua_console.cpp).
TEST_CASE( "lua_console_editor_keeps_syntax_highlight", "[pr_review_lua_highlight]" )
{
    const auto opts = string_editor_window::string_editor_window_options{
        .show_line_numbers = true,
    };
    CHECK( opts.highlight_lua );
}
