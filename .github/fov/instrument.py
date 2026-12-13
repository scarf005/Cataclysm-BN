"""Apply only to the disposable benchmark builds, once per checkout."""

from pathlib import Path
from shutil import copyfile

root = Path(__file__).resolve().parent
light = Path("src/map/lightmap.cpp")
test = Path("tests/fov_timing_test.cpp")
header = light.with_name("fov_profile.h")
s = light.read_text()
assert "fov_profile.h" not in s
s = '#include "fov_profile.h"\n' + s


def add(mark, line):
    global s
    assert s.count(mark) == 1
    s = s.replace(mark, mark + "\n" + line)


add(
    '    ZoneScopedN("build_seen_cache");',
    "    const auto full_timer = fov_probe::timer{.dest = fov_probe::times.seen};\n    ++fov_probe::times.calls;",
)
add(
    '            ZoneScopedN("build_seen_cache_3d_fill");',
    "            const auto fill_timer = fov_probe::timer{.dest = fov_probe::times.fill};",
)
for mark, label in [
    ("            cast_zlight(seen_caches,", "cast"),
    (
        "                    castLightAll(\n                        temp_seen.data(),",
        "flat",
    ),
]:
    assert s.count(mark) == 1, mark
    pos = s.index(mark)
    end = s.index(");", pos) + 2
    indent = " " * (len(mark) - len(mark.lstrip()))
    count = "\n" + indent + "    ++fov_probe::times.layers;" if label == "flat" else ""
    s = (
        s[:pos]
        + indent
        + "{"
        + count
        + "\n"
        + indent
        + "    const auto phase_timer = fov_probe::timer{.dest = fov_probe::times."
        + label
        + "};\n"
        + "\n".join("    " + line for line in s[pos:end].splitlines())
        + "\n"
        + indent
        + "}"
        + s[end:]
    )
light.write_text(s)
copyfile(root / test.name, test)
copyfile(root / header.name, header)
