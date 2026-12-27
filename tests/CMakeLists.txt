if (BUILD_TESTING AND MCP)
    file(GLOB CATACLYSM_BN_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/tests/*.cpp)

    # Enabling benchmarks
    add_definitions(-DCATCH_CONFIG_ENABLE_BENCHMARKING)

    # TODO: build MO files required for tests

    # This needs to include catch.h with different macro switch
    set_source_files_properties(test_main.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)

    # Catch2 v2 uses __COUNTER__, which Clang 22 reports under -Wpedantic.
    set(CATCH2_COMPILE_OPTIONS $<$<CXX_COMPILER_ID:Clang>:-Wno-c2y-extensions>)

    # The Lua test is as heavy to compile as the Lua bindings and does little work in its own code.
    if (NOT MSVC)
        set_source_files_properties(catalua_test.cpp PROPERTIES COMPILE_OPTIONS "-O0;-g0")
    endif ()

    add_library(cata_test-common OBJECT ${CATACLYSM_BN_TEST_SOURCES})
    target_link_libraries(cata_test-common PUBLIC cataclysm-bn-game)
    target_compile_options(cata_test-common PRIVATE ${CATCH2_COMPILE_OPTIONS})
    if (NOT "${CMAKE_EXPORT_COMPILE_COMMANDS}")
        target_precompile_headers(cata_test-common PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/pch/tests-pch.hpp)
    else ()
        # The main function includes Catch2 with other macros, and the Lua test has other options.
        set(precompiled ${CATACLYSM_BN_TEST_SOURCES})
        list(FILTER precompiled EXCLUDE REGEX "/(test_main|catalua_test)[.]cpp$")
        cata_shared_pch(cata_test-common ${CMAKE_CURRENT_SOURCE_DIR}/pch/tests_pch.cpp "${precompiled}")
    endif ()

    file(GLOB CATACLYSM_BN_TEST_MCP_SOURCES CONFIGURE_DEPENDS mcp/*.cpp)
    # These tests need the real message log. The main suite links fake_messages.cpp.
    file(GLOB CATA_TEST_REAL_MESSAGES CONFIGURE_DEPENDS mcp/messages/*.cpp)
    add_executable(cata_test-mcp-messages test_main.cpp fork_cases.cpp map_helpers.cpp player_helpers.cpp
        state_helpers.cpp options_helpers.cpp mcp/client_screen_support.cpp ${CATA_TEST_REAL_MESSAGES}
        # Exercise the same Lua actions with both the real message log and the test log.
        mcp/fresh_world.cpp mcp/lua_use_support.cpp
        mcp/lua_use_options_test.cpp mcp/lua_transform_test.cpp
        mcp/lua_examine_stations_test.cpp mcp/lua_examine_furniture_test.cpp
        mcp/lua_work_uses_test.cpp mcp/lua_paint_test.cpp mcp/lua_planter_test.cpp mcp/lua_cooker_test.cpp
        mcp/lua_autoclave_use_test.cpp mcp/lua_deployed_furniture_test.cpp mcp/lua_fish_trap_test.cpp
        mcp/lua_ma_manual_test.cpp mcp/lua_robot_target_test.cpp mcp/lua_smash_test.cpp
        ${CMAKE_SOURCE_DIR}/src/messages.cpp)
    target_include_directories(cata_test-mcp-messages PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(cata_test-mcp-messages PRIVATE cataclysm-bn-mcp-common cataclysm-bn-game)
    target_compile_options(cata_test-mcp-messages PRIVATE ${CATCH2_COMPILE_OPTIONS})
    add_test(
        NAME test-mcp-messages
        COMMAND sh -c "$<TARGET_FILE:cata_test-mcp-messages> --rng-seed 424242"
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

    add_executable(cata_test-mcp ${CATACLYSM_BN_TEST_MCP_SOURCES})
    target_include_directories(cata_test-mcp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(cata_test-mcp PRIVATE
        cataclysm-bn-mcp-common cataclysm-bn-game cata_test-common)
    target_compile_options(cata_test-mcp PRIVATE ${CATCH2_COMPILE_OPTIONS})
    cata_shared_pch(cata_test-mcp ${CMAKE_CURRENT_SOURCE_DIR}/pch/tests_pch.cpp "${CATACLYSM_BN_TEST_MCP_SOURCES}")
    if (CATA_PCH_LAUNCHER)
        # It compiles one of the same sources.
        set_target_properties(cata_test-mcp-messages PROPERTIES CXX_COMPILER_LAUNCHER "${CATA_PCH_LAUNCHER}")
    endif ()

    add_test(
        NAME test-mcp
        COMMAND sh -c "$<TARGET_FILE:cata_test-mcp> --rng-seed time"
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endif ()
