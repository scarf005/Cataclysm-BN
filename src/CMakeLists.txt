set(MAIN_CPP ${CMAKE_SOURCE_DIR}/src/main.cpp)
set(MESSAGES_CPP ${CMAKE_SOURCE_DIR}/src/messages.cpp)
set(RESOURCE_RC ${CMAKE_SOURCE_DIR}/src/resource.rc)

if (WIN32)
    set(RSRC_RC_DEP "${CMAKE_SOURCE_DIR}/data/cataicon.ico")
    set(RSRC_RC_DEP "${RSRC_RC_DEP};${CMAKE_SOURCE_DIR}/data/application_manifest.xml")
    set_source_files_properties(
            ${RESOURCE_RC}
            PROPERTIES
            OBJECT_DEPENDS "${RSRC_RC_DEP}")
endif ()

file(GLOB_RECURSE CATACLYSM_BN_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/*.cpp)
list(FILTER CATACLYSM_BN_SOURCES EXCLUDE REGEX "/src/(lua|sol|third-party)/")

list(REMOVE_ITEM CATACLYSM_BN_SOURCES ${MAIN_CPP} ${MESSAGES_CPP})

# The headless protocol engine draws with the curses port into memory and sends its sounds to the client.
set(CURSESPORT_CPP ${CMAKE_SOURCE_DIR}/src/cursesport.cpp)
set(SDLSOUND_CPP ${CMAKE_SOURCE_DIR}/src/sdlsound.cpp)
file(GLOB CATACLYSM_BN_MCP_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/headless/*.cpp)
list(REMOVE_ITEM CATACLYSM_BN_SOURCES ${CURSESPORT_CPP} ${SDLSOUND_CPP})
list(FILTER CATACLYSM_BN_SOURCES EXCLUDE REGEX "/src/headless/")

# Lua binding translation units are template-heavy and primarily run at startup;
# compile them with no optimization to reduce build times.
file(GLOB CATALUA_BINDINGS_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/catalua_bindings*.cpp)
if (MSVC)
    set(CATALUA_BINDINGS_COMPILE_OPTIONS /Od /Ob0)
else ()
    set(CATALUA_BINDINGS_COMPILE_OPTIONS -O0 -g0)
endif ()
foreach (catalua_src IN LISTS CATALUA_BINDINGS_SOURCES)
    set_source_files_properties(${catalua_src} PROPERTIES
        COMPILE_OPTIONS "${CATALUA_BINDINGS_COMPILE_OPTIONS}"
        SKIP_PRECOMPILE_HEADERS ON)
endforeach ()

file(GLOB_RECURSE CATACLYSM_BN_HEADERS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/*.h)
list(FILTER CATACLYSM_BN_HEADERS EXCLUDE REGEX "/src/(lua|sol|third-party)/")

add_subdirectory(lua)
if (UNIX)
    target_compile_definitions(liblua PUBLIC LUA_USE_LINUX)
elseif (APPLE)
    target_compile_definitions(liblua PUBLIC LUA_USE_MACOSX)
elseif (WIN32)
    target_compile_definitions(liblua PUBLIC LUA_USE_WINDOWS)
endif()

add_subdirectory(sol)

# Get GIT version strings
add_custom_target(
    get_version
    DEPENDS ${CMAKE_SOURCE_DIR}/src/version.h
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

add_custom_command(
    OUTPUT ${CMAKE_SOURCE_DIR}/src/version.h
    COMMAND ${CMAKE_COMMAND}
            -D SRC=${CMAKE_SOURCE_DIR}/src/version.h.in
            -D DST=${CMAKE_SOURCE_DIR}/src/version.h
            -D GIT_EXECUTABLE=${GIT_EXECUTABLE}
            -P ${CMAKE_SOURCE_DIR}/src/version.cmake
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# Function to setup common properties of the targets
function(setup_common_target_properties target_name)
    # Add version dependency
    add_dependencies(${target_name} get_version)

    # Add common libraries
    target_link_libraries(${target_name} PUBLIC ZLIB::ZLIB)
    target_link_libraries(${target_name} PUBLIC SQLite3::SQLite3)

    # Setup threading
    if (CMAKE_USE_PTHREADS_INIT)
        target_compile_options(${target_name} PUBLIC "-pthread")
    endif ()

    if (CMAKE_THREAD_LIBS_INIT)
        target_link_libraries(${target_name} PUBLIC ${CMAKE_THREAD_LIBS_INIT})
    endif ()

    target_compile_definitions(${target_name} PUBLIC LUA)
    if (UNIX)
        target_compile_definitions(${target_name} PUBLIC LUA_USE_LINUX)
    elseif (APPLE)
        target_compile_definitions(${target_name} PUBLIC LUA_USE_MACOSX)
    endif()
    target_link_libraries(${target_name} PUBLIC libsol)

    # Windows-specific libraries
    if (WIN32)
        target_link_libraries(${target_name} PUBLIC gdi32.lib)
        target_link_libraries(${target_name} PUBLIC winmm.lib)
        target_link_libraries(${target_name} PUBLIC imm32.lib)
        target_link_libraries(${target_name} PUBLIC ole32.lib)
        target_link_libraries(${target_name} PUBLIC oleaut32.lib)
        target_link_libraries(${target_name} PUBLIC version.lib)
        target_link_libraries(${target_name} PUBLIC ws2_32.lib)

        if (BACKTRACE)
            target_link_libraries(${target_name} PUBLIC dbghelp.lib)
            if (LIBBACKTRACE)
                target_link_libraries(${target_name} PUBLIC backtrace)
            endif ()
        endif ()
    elseif (APPLE)
        target_link_libraries(${target_name} PUBLIC "-framework CoreFoundation")
    endif ()

    # Backtrace support
    if (LIBBACKTRACE)
        target_link_libraries(${target_name} PUBLIC backtrace)
    endif ()

    # Tracy profiling support
    if (USE_TRACY)
        target_link_libraries(${target_name} PUBLIC TracyClient)
        target_include_directories(${target_name} SYSTEM PUBLIC ${tracy_SOURCE_DIR}/public)
        target_compile_definitions(${target_name} PUBLIC USE_TRACY)
    endif ()
endfunction()

function(link_sdl_core target_name)
    if (NOT DYNAMIC_LINKING)
        target_link_libraries(${target_name} PUBLIC SDL3::SDL3-static)
    else()
        target_link_libraries(${target_name} PUBLIC SDL3::SDL3)
    endif ()
    target_compile_definitions(${target_name} PUBLIC CATA_SDL)
endfunction()

function(link_sdl_mixer target_name)
    if (NOT DYNAMIC_LINKING)
        target_link_libraries(${target_name} PUBLIC SDL3_mixer::SDL3_mixer-static)
    else()
        target_link_libraries(${target_name} PUBLIC SDL3_mixer::SDL3_mixer)
    endif ()
    target_compile_definitions(${target_name} PUBLIC SDL_SOUND)
endfunction()

# New functions that need no game type are Rust, so that another engine can use them as they are.
set(EXP_GRID_DIR ${CMAKE_SOURCE_DIR}/rust/exp-grid)
# A cross build names its Rust target. Cargo then writes to a directory of that target.
set(EXP_GRID_TARGET "" CACHE STRING "Rust target of the exp-grid library, or empty for this machine's own")
if (EXP_GRID_TARGET)
    set(EXP_GRID_TARGET_DIR ${EXP_GRID_TARGET}/)
    set(EXP_GRID_TARGET_FLAG --target ${EXP_GRID_TARGET})
endif ()
# The local headless development preset uses RelWithDebInfo with optimization disabled.
if(CMAKE_BUILD_TYPE STREQUAL "Debug" OR
        (CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo" AND CMAKE_CXX_FLAGS_RELWITHDEBINFO MATCHES "-O0"))
    set(EXP_GRID_PROFILE debug)
    set(EXP_GRID_PROFILE_FLAG "")
else()
    set(EXP_GRID_PROFILE release)
    set(EXP_GRID_PROFILE_FLAG --release)
endif()
set(EXP_GRID_LIBRARY
        ${CMAKE_BINARY_DIR}/rust/${EXP_GRID_TARGET_DIR}${EXP_GRID_PROFILE}/${CMAKE_STATIC_LIBRARY_PREFIX}exp_grid${CMAKE_STATIC_LIBRARY_SUFFIX})
find_program(CARGO cargo REQUIRED)
file(GLOB_RECURSE EXP_GRID_SOURCES CONFIGURE_DEPENDS ${EXP_GRID_DIR}/src/*.rs)
add_custom_command(
        OUTPUT ${EXP_GRID_LIBRARY}
        COMMAND ${CARGO} build ${EXP_GRID_PROFILE_FLAG} --locked --quiet --lib ${EXP_GRID_TARGET_FLAG}
                --manifest-path ${EXP_GRID_DIR}/Cargo.toml --target-dir ${CMAKE_BINARY_DIR}/rust
        DEPENDS ${EXP_GRID_SOURCES} ${EXP_GRID_DIR}/Cargo.toml ${EXP_GRID_DIR}/Cargo.lock
        COMMENT "Building the Rust library exp-grid"
        VERBATIM)
add_custom_target(exp-grid-build DEPENDS ${EXP_GRID_LIBRARY})
add_library(exp-grid INTERFACE)
add_dependencies(exp-grid exp-grid-build)
target_include_directories(exp-grid INTERFACE ${EXP_GRID_DIR})
target_link_libraries(exp-grid INTERFACE ${EXP_GRID_LIBRARY})

# The game without its terminal and sound, which the headless protocol engine and its tests share.
if (MCP)
    add_library(cataclysm-bn-game OBJECT
            ${CATACLYSM_BN_SOURCES}
            ${CATACLYSM_BN_HEADERS})
    target_include_directories(cataclysm-bn-game PUBLIC ${CMAKE_SOURCE_DIR}/src)
    setup_common_target_properties(cataclysm-bn-game)
    target_link_libraries(cataclysm-bn-game PUBLIC nlohmann_json::nlohmann_json exp-grid)
    if (CATA_SDL)
        link_sdl_core(cataclysm-bn-game)
    endif ()
    if (SOUND)
        link_sdl_mixer(cataclysm-bn-game)
    endif ()
    if (CATA_SHADERS)
        add_dependencies(cataclysm-bn-game cata_shaders)
    endif ()
    # The Lua bindings have other options.
    set(precompiled ${CATACLYSM_BN_SOURCES})
    list(REMOVE_ITEM precompiled ${CATALUA_BINDINGS_SOURCES})
    # The tests of a build without optimization spend most of their time in the game itself. "hot" is
    # only the caches of the map and the body of a character, so that the rest still compiles fast.
    set(CATA_O1 all CACHE STRING "Files of the game that get -O1 in builds that use -O0: none, hot or all.")
    set_property(CACHE CATA_O1 PROPERTY STRINGS none hot all)
    if (NOT CATA_O1 MATCHES "^(none|hot|all)$")
        message(FATAL_ERROR "CATA_O1 is \"${CATA_O1}\", but it has to be none, hot or all.")
    elseif (DEFINED CATA_HOT_O1 AND NOT CATA_HOT_O1)
        message(FATAL_ERROR "CATA_HOT_O1 is gone. Use -UCATA_HOT_O1 -DCATA_O1=none.")
    endif ()
    set(hot)
    # libstdc++ checks indexes and the like by itself only without optimization.
    set(hot_options -O1 -D_GLIBCXX_ASSERTIONS)
    string(TOUPPER "${CMAKE_BUILD_TYPE}" build_type)
    if (NOT MSVC AND CMAKE_CXX_FLAGS_${build_type} MATCHES "-O0")
        if (CATA_O1 STREQUAL "all")
            set(hot ${precompiled})
            # The files of the Lua interface are mostly templates and stay as they are.
            list(FILTER hot EXCLUDE REGEX "/src/catalua")
        elseif (CATA_O1 STREQUAL "hot")
            foreach (name character character_turn creature game/bodypart map/lightmap map/map map/mapbuffer
                    map/submap morale mutation compute/gpu_lm compute/gpu_transparency)
                list(APPEND hot ${CMAKE_SOURCE_DIR}/src/${name}.cpp)
            endforeach ()
        endif ()
    endif ()
    if (hot)
        list(REMOVE_ITEM precompiled ${hot})
        # Without a precompiled header, this is all that they get.
        set_source_files_properties(${hot} PROPERTIES COMPILE_OPTIONS "${hot_options}")
        # It only tells of a call from a wrong thread where it is optimized, as in a release.
        set_source_files_properties(mcp/mcp_server.cpp PROPERTIES COMPILE_DEFINITIONS CATA_THROW_ON_BUG)
    endif ()
    cata_shared_pch(cataclysm-bn-game ${CMAKE_SOURCE_DIR}/pch/main_pch.cpp "${precompiled}")
    if (hot)
        cata_shared_pch(cataclysm-bn-game ${CMAKE_SOURCE_DIR}/pch/main_pch.cpp "${hot}" ${hot_options})
    endif ()
endif ()

# Build the headless protocol engine if requested
if (MCP)
    add_library(cataclysm-bn-mcp-common OBJECT
            ${CATACLYSM_BN_MCP_SOURCES}
            ${CURSESPORT_CPP}
            ${SDLSOUND_CPP})
    target_link_libraries(cataclysm-bn-mcp-common PUBLIC cataclysm-bn-game)
    setup_common_target_properties(cataclysm-bn-mcp-common)

    if (WIN32)
        add_executable(cataclysm-bn-mcp ${MAIN_CPP} ${MESSAGES_CPP} ${RESOURCE_RC})
    else ()
        add_executable(cataclysm-bn-mcp ${MAIN_CPP} ${MESSAGES_CPP})
    endif ()
    target_link_libraries(cataclysm-bn-mcp PRIVATE cataclysm-bn-mcp-common cataclysm-bn-game)

    if (RELEASE)
        install(TARGETS cataclysm-bn-mcp RUNTIME)
    endif ()
endif ()
