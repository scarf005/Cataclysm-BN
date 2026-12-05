#!/usr/bin/env bash
# Downloads yyjson 0.13.0 and simdjson 5.4.0 (single header) into the directory given as $1 and verifies SHA256.
# The sources are not committed; the URLs and hashes match src/CMakeLists.txt.
set -euo pipefail
dst=${1:?usage: fetch_libs.sh <dir>}
mkdir -p "$dst"
while IFS='|' read -r name url hash; do
  curl -fsSL --retry 3 -o "$dst/$name" "https://raw.githubusercontent.com/$url"
  echo "$hash  $dst/$name" | { sha256sum -c - 2>/dev/null || shasum -a 256 -c -; }
done <<'LIBS'
yyjson.h|ibireme/yyjson/0.13.0/src/yyjson.h|ef803cda5c06b8962face6dfa39c3284b3bcf3e73f4d7317664690cc779679ca
yyjson.c|ibireme/yyjson/0.13.0/src/yyjson.c|d2d58ef0a3b2267862dc363832c4f3185fd375aea933d5d3419d1a940d6ece2e
simdjson.h|simdjson/simdjson/v5.4.0/singleheader/simdjson.h|56cb046d264af8e8a7bb4d649a3e99be14f861082320587a5541d631e0997806
simdjson.cpp|simdjson/simdjson/v5.4.0/singleheader/simdjson.cpp|a7fec353378c32848e8ede1a018e4a77a84fcad3c4140ea84f79af790cc2ca0e
LIBS
