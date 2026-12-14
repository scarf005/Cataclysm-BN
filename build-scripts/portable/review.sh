#!/usr/bin/env bash
# Reconfigure between commits to pick up additions, deletions and compiler flag changes.
# Keep this controller outside the disposable checkout that runs each revision.
set -euo pipefail
[[ $RED_SHA =~ ^[0-9a-f]{40}$ && $GREEN_SHA =~ ^[0-9a-f]{40}$ && $RED_SHA != "$GREEN_SHA" ]]
test -n "$TEST_CASE"
root=$PWD
mkdir -p out/artifacts
git init -q out/review
cd out/review
git fetch --no-tags --depth=1 "https://github.com/$GITHUB_REPOSITORY.git" "$RED_SHA" "$GREEN_SHA"

run_revision() {
    local phase=$1 rev=$2 report="$root/out/artifacts/$1.xml" status=0
    git switch --detach "$rev"
    test "$(git rev-parse HEAD)" = "$rev"
    bash build-scripts/generate-shaders.sh
    cmake --preset ci -DCATA_FORMAT_TARGETS=OFF -DUSE_PREFIX_DATA_DIR=OFF -DCMAKE_CXX_SCAN_FOR_MODULES=OFF
    ccache -z
    time cmake --build build --parallel 4 --target cata_test-tiles
    ccache -s
    env -u DISPLAY -u WAYLAND_DISPLAY xvfb-run -a build/tests/cata_test-tiles "$TEST_CASE" \
        -w NoTests -r xml -o "$report" --gpu-backend=software || status=$?
    if [[ ! -s $report ]]; then
        echo "$phase did not produce a Catch2 report (exit $status)" >&2
        return 1
    fi
    python3 - "$phase" "$report" "$status" <<'PY'
import os
import sys
import xml.etree.ElementTree as ET

phase, path, status = sys.argv[1:]
root = ET.parse(path)
cases = root.findall(".//TestCase")
if len(cases) != 1 or cases[0].get("name") != os.environ["TEST_CASE"]:
    sys.exit("Expected one matching test case")
if root.find(".//FatalErrorCondition") is not None:
    sys.exit("Test crashed")
counts = root.find("./OverallResults")
failed = int(counts.attrib["failures"])
passed = int(counts.attrib["successes"])
print(f"{phase} assertions passed={passed} failed={failed} exit={status}")
if phase == "red":
    if not failed or not 0 < int(status) < 128:
        sys.exit("Expected a failing assertion")
elif failed or not passed or int(status):
    sys.exit("Expected passing assertions")
PY
}

run_revision red "$RED_SHA"
run_revision green "$GREEN_SHA"
