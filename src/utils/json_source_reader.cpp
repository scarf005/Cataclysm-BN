#include "utils/json_source_reader.h"

#include "init.h"
#include "utils/json_dom.h"
#include "utils/string_formatter.h"

json_source_reader::json_source_reader(const json_source_location& loc) {
    if (!loc.path) { throw JsonError("Json error: (unknown pos): null source path"); }
    if (loc.dom) {
        auto doc = find_json_dom(*loc.path);
        if (!doc) {
            throw JsonError(string_format("Json error: cannot parse %s again", *loc.path));
        }
        jsin_.emplace(std::move(doc), loc);
        return;
    }
    stream_ = DynamicDataLoader::get_instance().get_cached_stream(*loc.path);
    if (!stream_) { throw JsonError(string_format("Json error: cannot read %s", *loc.path)); }
    jsin_.emplace(*stream_, loc);
}

auto json_source_reader::jsin() -> JsonIn& { return *jsin_; }
