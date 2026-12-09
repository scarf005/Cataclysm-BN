# JsonIn reads JSON parsed with yyjson 0.13.0, see src/utils/json_dom.h. yyjson installs no package
# version file, so json_dom.h checks the version of an installed yyjson when it compiles.
find_package(yyjson CONFIG QUIET)
if (yyjson_FOUND)
    # The game, the tests and json_formatter link yyjson from different directories.
    set_target_properties(yyjson::yyjson PROPERTIES IMPORTED_GLOBAL TRUE)
else ()
    message(STATUS "Installing yyjson from Source")
    include(FetchContent)
    set(YYJSON_INSTALL OFF)
    FetchContent_Declare(yyjson
        URL https://github.com/ibireme/yyjson/archive/refs/tags/0.13.0.tar.gz
        URL_HASH SHA256=34e0f62a2bc11ab20d601e8ca1cc2b2079503aa45119a19133d89d19b94a0fae)
    FetchContent_MakeAvailable(yyjson)
    # Include yyjson.h as a system header, so the game's warning flags skip it.
    target_include_directories(yyjson SYSTEM INTERFACE ${yyjson_SOURCE_DIR}/src)
    add_library(yyjson::yyjson ALIAS yyjson)
endif ()
