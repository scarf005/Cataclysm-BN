option(CATA_SHARED_PCH "Precompile standard headers when Clang, Ninja and ccache build a release." ON)

set(CATA_PCH_LAUNCHER "")
# Cross builds go without, so they show a missing include. build-scripts/check-includes.py finds one sooner.
if (CATA_SHARED_PCH AND CATA_CCACHE_CMD AND RELEASE AND NOT CMAKE_CROSSCOMPILING AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
        AND CMAKE_GENERATOR STREQUAL "Ninja")
    set(CATA_PCH_LAUNCHER ${CATA_CCACHE_CMD})
    list(INSERT CATA_PCH_LAUNCHER -1 CCACHE_PCH_EXTSUM=true CCACHE_SLOPPINESS=pch_defines,time_macros)
endif ()

# Compile SOURCES of TARGET with the headers that HEADERS_CPP includes, in a way that worktrees still share ccache.
# A precompiled header holds absolute paths. So ccache must not hand out one that another worktree made, and its content
# must not be part of the key of an object. ccache takes the file beside it that ends in .sum for the key: here the
# preprocessed text, which has no paths and changes with the compiler's own headers.
# A source belongs to one precompiled header only, also when several targets compile it.
# Options after SOURCES compile them with a header of their own, as Clang refuses one of another optimization level.
function(cata_shared_pch target_name headers_cpp sources)
    set(name ${target_name})
    if (ARGN)
        string(APPEND name -hot)
    endif ()
    if (NOT CATA_PCH_LAUNCHER)
        return()
    endif ()
    foreach (kind pch text)
        set(helper ${name}-${kind})
        add_library(${helper} OBJECT ${headers_cpp})
        # Clang wants the same macros and options as in the sources. A forced include comes after the header.
        target_compile_definitions(${helper} PRIVATE $<TARGET_PROPERTY:${target_name},COMPILE_DEFINITIONS>)
        target_compile_options(${helper} PRIVATE
            $<FILTER:$<TARGET_PROPERTY:${target_name},COMPILE_OPTIONS>,EXCLUDE,-include>
            ${ARGN})
        set_target_properties(${helper} PROPERTIES CXX_COMPILER_LAUNCHER "" EXPORT_COMPILE_COMMANDS OFF)
    endforeach ()
    target_compile_options(${name}-pch PRIVATE
        -x c++-header -fpch-instantiate-templates "SHELL:-Xclang -fno-pch-timestamp")
    target_compile_options(${name}-text PRIVATE -E -P)

    # A relative path is the same in every worktree. ccache knows a precompiled header by its extension.
    file(RELATIVE_PATH here ${CMAKE_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR})
    set(pch ${here}/${name}.pch)
    # Without this, the tests would wait for every object of the game.
    set(explicit)
    if (CMAKE_VERSION VERSION_GREATER_EQUAL 3.27)
        set(explicit DEPENDS_EXPLICIT_ONLY)
    endif ()
    add_custom_command(
        OUTPUT ${CMAKE_BINARY_DIR}/${pch} ${CMAKE_BINARY_DIR}/${pch}.sum
        COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_OBJECTS:${name}-text> ${CMAKE_BINARY_DIR}/${pch}.sum
        COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_OBJECTS:${name}-pch> ${CMAKE_BINARY_DIR}/${pch}
        DEPENDS $<TARGET_OBJECTS:${name}-text> $<TARGET_OBJECTS:${name}-pch>
        COMMENT "Precompiling the standard headers of ${name}"
        VERBATIM ${explicit})
    set_source_files_properties(${sources} PROPERTIES
        COMPILE_OPTIONS "-include-pch;${pch};${ARGN}"
        OBJECT_DEPENDS ${CMAKE_BINARY_DIR}/${pch})
    set_target_properties(${target_name} PROPERTIES CXX_COMPILER_LAUNCHER "${CATA_PCH_LAUNCHER}")
endfunction()
