# JsonIn reads JSON parsed with yyjson 0.13.0 (MIT), see src/utils/json_dom.h. Download the pinned
# release files unless CATA_YYJSON_DIR has them already. For an offline build, put the files there.
set(CATA_YYJSON_DIR ${CMAKE_BINARY_DIR}/yyjson-0.13.0 CACHE PATH "Directory with yyjson.h and yyjson.c of yyjson 0.13.0")
foreach (yyjson_file IN ITEMS
        "yyjson.h|ef803cda5c06b8962face6dfa39c3284b3bcf3e73f4d7317664690cc779679ca"
        "yyjson.c|d2d58ef0a3b2267862dc363832c4f3185fd375aea933d5d3419d1a940d6ece2e")
    string(REPLACE "|" ";" parts "${yyjson_file}")
    list(GET parts 0 name)
    list(GET parts 1 hash)
    set(have "")
    if (EXISTS ${CATA_YYJSON_DIR}/${name})
        file(SHA256 ${CATA_YYJSON_DIR}/${name} have)
    endif ()
    if (NOT have STREQUAL hash)
        file(DOWNLOAD https://raw.githubusercontent.com/ibireme/yyjson/0.13.0/src/${name}
            ${CATA_YYJSON_DIR}/${name} EXPECTED_HASH SHA256=${hash} TLS_VERIFY ON)
    endif ()
endforeach ()
add_library(cata-yyjson STATIC ${CATA_YYJSON_DIR}/yyjson.c)
target_include_directories(cata-yyjson SYSTEM PUBLIC ${CATA_YYJSON_DIR})
target_compile_options(cata-yyjson PRIVATE -w)
set_target_properties(cata-yyjson PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
