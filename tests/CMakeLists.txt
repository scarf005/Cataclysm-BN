if (BUILD_TESTING AND (TILES OR CURSES OR MCP))
    file(GLOB CATACLYSM_BN_TEST_SOURCES
            ${CMAKE_SOURCE_DIR}/tests/*.cpp)

    # Enabling benchmarks
    add_definitions(-DCATCH_CONFIG_ENABLE_BENCHMARKING)

    # TODO: build MO files required for tests

    # This needs to include catch.h with different macro switch
    set_source_files_properties(test_main.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)

    # Catch2 v2 uses __COUNTER__, which Clang 22 reports under -Wpedantic.
    set(CATCH2_COMPILE_OPTIONS $<$<CXX_COMPILER_ID:Clang>:-Wno-c2y-extensions>)

    cata_split_frontend_sources("${CATACLYSM_BN_TEST_SOURCES}"
        CATACLYSM_BN_TEST_FRONTEND_SOURCES CATACLYSM_BN_TEST_SHARED_SOURCES)

    # The Lua test is as heavy to compile as the Lua bindings and does little work in its own code.
    if (NOT MSVC)
        set_source_files_properties(catalua_test.cpp PROPERTIES COMPILE_OPTIONS "-O0;-g0")
    endif ()

    # Tests that compile the same for tiles and curses build once for both.
    add_library(cata_test-common OBJECT ${CATACLYSM_BN_TEST_SHARED_SOURCES})
    target_link_libraries(cata_test-common PUBLIC cataclysm-bn-game)
    target_compile_options(cata_test-common PRIVATE ${CATCH2_COMPILE_OPTIONS})
    cata_guard_shared_sources(cata_test-common)
    if (NOT "${CMAKE_EXPORT_COMPILE_COMMANDS}")
        target_precompile_headers(cata_test-common PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/pch/tests-pch.hpp)
    else ()
        # The main function includes Catch2 with other macros, and the Lua test has other options.
        set(precompiled ${CATACLYSM_BN_TEST_SHARED_SOURCES})
        list(FILTER precompiled EXCLUDE REGEX "/(test_main|catalua_test)[.]cpp$")
        cata_shared_pch(cata_test-common ${CMAKE_CURRENT_SOURCE_DIR}/pch/tests_pch.cpp "${precompiled}")
    endif ()

    if (TILES)
        add_executable(cata_test-tiles ${CATACLYSM_BN_TEST_FRONTEND_SOURCES})
        target_link_libraries(cata_test-tiles PRIVATE
            cataclysm-bn-tiles-common cataclysm-bn-game cata_test-common)
        target_compile_options(cata_test-tiles PRIVATE ${CATCH2_COMPILE_OPTIONS})

        add_test(
            NAME test-tiles
            COMMAND sh -c "$<TARGET_FILE:cata_test-tiles> --rng-seed time"
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

        set_target_properties( cata_test-tiles PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" )
        if (MSVC AND CATA_MSVC_FAST_LINK)
            # CI runs the tests on other runners without the object files that a FASTLINK PDB needs for backtraces.
            target_link_options(cata_test-tiles PRIVATE /DEBUG:FULL)
        endif ()
        if (COMMAND cata_copy_windows_lavapipe_runtime)
            cata_copy_windows_lavapipe_runtime(cata_test-tiles)
        endif()
    endif ()

    if (CURSES)
        add_executable(cata_test ${CATACLYSM_BN_TEST_FRONTEND_SOURCES})
        target_link_libraries(cata_test PRIVATE cataclysm-bn-curses cataclysm-bn-common cataclysm-bn-game cata_test-common)
        target_compile_options(cata_test PRIVATE ${CATCH2_COMPILE_OPTIONS})

        add_test(
            NAME test
            COMMAND sh -c "$<TARGET_FILE:cata_test> --rng-seed time"
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

        if (COMMAND cata_copy_windows_lavapipe_runtime)
            cata_copy_windows_lavapipe_runtime(cata_test)
        endif()
    endif ()

    if (MCP)
        file(GLOB CATACLYSM_BN_TEST_MCP_SOURCES CONFIGURE_DEPENDS mcp/*.cpp)
        # These tests need the real message log. The main suite links fake_messages.cpp.
        file(GLOB CATA_TEST_REAL_MESSAGES CONFIGURE_DEPENDS mcp/messages/*.cpp)
        add_executable(cata_test-mcp-messages test_main.cpp map_helpers.cpp player_helpers.cpp
            state_helpers.cpp options_helpers.cpp tile_helpers.cpp mcp/client_screen_support.cpp ${CATA_TEST_REAL_MESSAGES}
            ${CMAKE_SOURCE_DIR}/src/messages.cpp)
        target_include_directories(cata_test-mcp-messages PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(cata_test-mcp-messages PRIVATE cataclysm-bn-mcp-common cataclysm-bn-common cataclysm-bn-game)
        target_compile_options(cata_test-mcp-messages PRIVATE ${CATCH2_COMPILE_OPTIONS})
        add_test(
            NAME test-mcp-messages
            COMMAND sh -c "$<TARGET_FILE:cata_test-mcp-messages> --rng-seed 424242"
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

        add_executable(cata_test-mcp ${CATACLYSM_BN_TEST_FRONTEND_SOURCES} ${CATACLYSM_BN_TEST_MCP_SOURCES})
        target_include_directories(cata_test-mcp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(cata_test-mcp PRIVATE
            cataclysm-bn-mcp-common cataclysm-bn-common cataclysm-bn-game cata_test-common)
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
endif ()
