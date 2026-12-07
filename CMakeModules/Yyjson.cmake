# yyjson 0.13.0 (MIT) parses the JSON that JsonIn reads (src/utils/json_dom.h). Pinned release files.
set(CATA_YYJSON_DIR ${CMAKE_BINARY_DIR}/yyjson)
foreach (yyjson_file IN ITEMS
        "yyjson.h|ef803cda5c06b8962face6dfa39c3284b3bcf3e73f4d7317664690cc779679ca"
        "yyjson.c|d2d58ef0a3b2267862dc363832c4f3185fd375aea933d5d3419d1a940d6ece2e")
    string(REPLACE "|" ";" parts "${yyjson_file}")
    list(GET parts 0 name)
    list(GET parts 1 hash)
    if (NOT EXISTS ${CATA_YYJSON_DIR}/yyjson/${name})
        file(DOWNLOAD https://raw.githubusercontent.com/ibireme/yyjson/0.13.0/src/${name}
            ${CATA_YYJSON_DIR}/yyjson/${name} EXPECTED_HASH SHA256=${hash} TLS_VERIFY ON)
    endif ()
endforeach ()
add_library(cata-yyjson STATIC ${CATA_YYJSON_DIR}/yyjson/yyjson.c)
target_include_directories(cata-yyjson SYSTEM PUBLIC ${CATA_YYJSON_DIR})
target_compile_options(cata-yyjson PRIVATE -w)
set_target_properties(cata-yyjson PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
