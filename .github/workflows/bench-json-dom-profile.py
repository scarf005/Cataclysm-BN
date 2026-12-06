"""Benchmark only: where the main thread spends the JSON read phase of the game data load.

Reads <dir>/<mode>/<round>/{trace.tsv,samples.txt,samples.txt.maps}, written by the profile job with
CATA_LOAD_TRACE and CATA_LOAD_SAMPLE (src/utils/load_trace.cpp samples the main thread's stack every 250 us of
its CPU time), and optionally <dir>/<mode>-plain/<round>/trace.tsv, the same runs without the sampler.

The window is the main thread between the marks packs:lua_preload_done and packs:json_read_done, both in
CLOCK_REALTIME like the sample timestamps. Addresses are symbolized with llvm-symbolizer, inlined frames expanded:
the self time of a sample goes to the innermost inlined function, the inclusive time to every function of the
expanded stack. All tables are the median over the rounds of the per-round values; ms is CPU time of the main
thread (share of the samples times the CPU time between the two marks).

Usage: bench-json-dom-profile.py <dir> [<folded output dir>]
"""

import bisect
import re
import statistics
import subprocess
import sys
from collections import Counter
from pathlib import Path

WINDOW = ("packs:lua_preload_done", "packs:json_read_done")
TOP = 50
MAX_DEPTH = 128
# The sampler adds the handler frame and the signal trampoline in front of the interrupted address.
HANDLER_FRAMES = 2

# Self-time categories, the first matching regex wins. They are searched in the cleaned function name, which has
# no parameters and no template arguments; libraries other than the game are prefixed with "<library>:".
TRACER = ("load tracer (any frame of the stack is load_trace::)", r"load_trace::")
CATEGORIES = [
    ("JSON layer", r"Json(In|Object|Array|Value|Member|Out|Source|Path)|json_dom|yyjson_"),
    (
        "memory allocation and free",
        r"^(libc:)?(malloc|free|calloc|realloc|cfree|_int_malloc|_int_free|_int_realloc|malloc_consolidate|"
        r"_int_memalign|sysmalloc|unlink_chunk\w*|tcache\w*|__libc_(malloc|free|calloc|realloc)\w*|"
        r"madvise|munmap|mmap\w*|brk|__brk|sbrk)$|operator (new|delete)|__new_allocator|std::allocator|"
        r"allocator_traits|@(new_allocator|allocator|alloc_traits|memory_resource)\.h",
    ),
    (
        "std::string and memcmp/memcpy/strlen",
        r"basic_string|char_traits|string_view|std::__cxx11::|std::__str|@(basic_string|char_traits|string_view)\.|"
        r"(^|:)(__)?(mem(cmp|cpy|move|set|chr)|str(len|cmp|ncmp|chr|cpy)|bcmp)\w*$",
    ),
    (
        "hashing and containers",
        r"_Hash_bytes|_Hashtable|unordered_|std::__detail::_|std::_Hash|std::map|std::multimap|_Rb_tree|"
        r"std::set|std::multiset|std::vector|std::deque|std::list|std::function|std::_Function|flat_|absl::|"
        r"std::pair|std::tuple|std::__shared|std::shared_ptr|std::unique_ptr|"
        r"@(hashtable|hashtable_policy|unordered_map|unordered_set|stl_map|stl_set|stl_tree|stl_vector|stl_deque|"
        r"stl_list|stl_iterator|stl_pair|std_function|shared_ptr|shared_ptr_base|unique_ptr|tuple|vector\.tcc)\.",
    ),
    ("string_id / int_id", r"string_id|int_id"),
    ("translation / gettext", r"translation|gettext|\bGetText|_translate|translations::|pgettext|ngettext"),
    (
        "generic_factory / assign / mandatory / optional",
        r"generic_factory|assign<|::assign$|^assign|mandatory|(?<!std::)optional(<|$)|::optional$",
    ),
]
OTHER = "everything else"

# Inclusive time under the loader of a JSON type, searched in the cleaned function names of the whole stack.
LOADERS = [
    ("item_group", r"Item_factory::load_item_group$"),
    ("recipe (recipe_dictionary::load)", r"recipe_dictionary::load$"),
    ("item types (Item_factory::load_*, not item_group)", r"Item_factory::load_(?!item_group)"),
    ("MONSTER (mtype::load)", r"mtype::load$"),
    ("terrain / furniture", r"(^|::)load_(terrain|furniture)$"),
    ("mutation (mutation_branch::load)", r"mutation_branch::load$"),
    ("palette (mapgen_palette::load)", r"mapgen_palette::load$"),
    ("talk_topic", r"(^|::)load_talk_topic$"),
    ("overmap_terrain (oter_type_t::load)", r"oter_type_t::load$"),
    ("reference: DynamicDataLoader::load_object", r"DynamicDataLoader::load_object$"),
    ("reference: DynamicDataLoader::load_data_from_path", r"DynamicDataLoader::load_data_from_path$"),
]
TRACER_SCOPES = [
    ("load_trace::acc::acc (constructor)", r"load_trace::acc::acc$"),
    ("load_trace::acc::~acc (destructor)", r"load_trace::acc::~acc$"),
    ("load_trace::scope (all members)", r"load_trace::scope::"),
    ("load_trace:: (everything)", r"load_trace::"),
]

OPERATORS = ["<=>", "<<=", ">>=", "<<", ">>", "<=", ">=", "->*", "->", "<", ">"]
OPERATOR = re.compile(r"(?<!\w)operator(?!\w)")


def strip_parameters(name: str) -> str:
    """Removes the parameter lists of a demangled name, also those of the functions around a lambda."""
    out, i = [], 0
    while i < len(name):
        if name[i] != "(":
            out.append(name[i])
            i += 1
            continue
        depth, j = 0, i
        while j < len(name):
            depth += (name[j] == "(") - (name[j] == ")")
            j += 1
            if depth == 0:
                break
        inner = name[i + 1:j - 1]
        if inner.startswith(("anonymous namespace", "lambda")) or (inner == "" and "".join(out).endswith("operator")):
            out.append(name[i:j])
            i = j
        else:
            # Qualifiers after a parameter list: "foo(int) const", "foo(int) &&".
            rest = re.sub(r"^(\s+(const|volatile|noexcept|&&|&))+", "", name[j:])
            i = len(name) - len(rest)
    return "".join(out)


def drop_return_type(name: str) -> str:
    """The demangler prints the return type in front of template functions: "std::string foo<int>"."""
    op = OPERATOR.search(name)
    head, tail = (name[:op.start()], name[op.start():]) if op else (name, "")
    depth = cut = 0
    for i, c in enumerate(head):
        depth += (c in "<(") - (c in ">)")
        if c == " " and depth == 0:
            cut = i + 1
    return head[cut:] + tail


def collapse_templates(name: str) -> str:
    """Replaces every template argument list by <>, leaving the operators < > << >> <=> -> alone."""
    for k, op in enumerate(OPERATORS):
        name = name.replace("operator" + op, f"operator\x01{k}\x01")
    while True:
        collapsed = re.sub(r"<[^<>]*>", "<>", name)
        if collapsed == name:
            break
        name = collapsed
    for k, op in enumerate(OPERATORS):
        name = name.replace(f"operator\x01{k}\x01", "operator" + op)
    return name


def clean(name: str) -> str:
    return collapse_templates(drop_return_type(strip_parameters(name))).strip()


def elf_is_pie(path: str) -> bool:
    """True for an ELF file of type ET_DYN, whose addresses are shifted by the load bias."""
    try:
        with open(path, "rb") as f:
            header = f.read(20)
        return header[:4] == b"\x7fELF" and int.from_bytes(header[16:18], "little") == 3
    except OSError:
        return False


def read_maps(path: Path) -> tuple[list[tuple[int, int, str]], dict[str, int]]:
    """The executable mappings (start, end, file) sorted by start, and the lowest mapping start of every file,
    the load bias of a PIE or a shared library."""
    executable, low = [], {}
    for line in path.read_text().splitlines():
        p = line.split(None, 5)
        if len(p) != 6 or not p[5].startswith("/"):
            continue
        a, b = (int(x, 16) for x in p[0].split("-"))
        low[p[5]] = min(low.get(p[5], a), a)
        if "x" in p[1]:
            executable.append((a, b, p[5]))
    return sorted(executable), low


def read_trace(path: Path) -> dict:
    marks, stats = {}, {}
    for line in path.read_text().splitlines():
        p = line.split("\t")
        if len(p) != 6 or not p[5].startswith("MARK "):
            continue
        name = p[5][5:]
        if name.startswith("json_dom:stats "):
            stats = {k: float(v) for k, v in re.findall(r"(\w+)=(\S+)", name)}
        marks.setdefault(name, {"tid": p[0], "real": int(p[2]), "cpu": int(p[4])})
    a, b = (marks[m] for m in WINDOW)
    assert a["tid"] == b["tid"], "the window marks come from different threads"
    return {
        "t0": a["real"],
        "t1": b["real"],
        "wall_ms": (b["real"] - a["real"]) / 1e6,
        "cpu_ms": (b["cpu"] - a["cpu"]) / 1e6,
        "stats": stats,
    }


def name_of(function: str, location: str, exe: bool, library: str) -> str:
    """The cleaned function name. Inlined members of standard library templates come without their class from
    the debug info ("deallocate", "_M_is_local"), so the header they are defined in is appended: "deallocate
    @new_allocator.h"."""
    name = clean(function)
    if not exe:
        return f"{library}:{name}"
    header = re.match(r".*/include/.*?([^/:]+):\d+", location)
    return f"{name} @{header.group(1)}" if header and "::" not in name else name


class Symbolizer:
    """llvm-symbolizer answers per (file, virtual address), asked for in one batch per file."""

    def __init__(self) -> None:
        self.names: dict[tuple[str, int], list[str]] = {}
        self.todo: dict[str, set[int]] = {}

    def want(self, path: str, addr: int) -> None:
        self.todo.setdefault(path, set()).add(addr)

    def run(self) -> None:
        for path, addrs in self.todo.items():
            addrs = sorted(addrs)
            result = subprocess.run(
                ["llvm-symbolizer", f"--obj={path}", "--functions=linkage", "--demangle", "--inlines",
                 "--output-style=LLVM"],
                input="\n".join(hex(a) for a in addrs), capture_output=True, text=True, check=True).stdout
            blocks = result.strip("\n").split("\n\n")
            assert len(blocks) == len(addrs), (path, len(blocks), len(addrs))
            file = path.rsplit("/", 1)[-1]
            exe = ".so" not in file
            base = file.split(".so")[0]
            for addr, block in zip(addrs, blocks):
                lines = block.split("\n")
                unknown = "[game]" if exe else f"[{base}]"
                self.names[(path, addr)] = [
                    unknown if lines[k] in ("", "??") else name_of(lines[k], lines[k + 1], exe, base)
                    for k in range(0, len(lines) - 1, 2)]
        self.todo.clear()


def read_samples(run_dir: Path, info: dict, symbolizer: Symbolizer) -> list[dict]:
    """The samples inside the window: raw depth and the (file, virtual address) of every frame."""
    maps, bias = read_maps(run_dir / "samples.txt.maps")
    starts = [m[0] for m in maps]
    pie = {m[2]: elf_is_pie(m[2]) for m in maps}
    samples = []
    for line in (run_dir / "samples.txt").read_text().splitlines():
        p = line.split()
        if not info["t0"] <= int(p[0]) < info["t1"]:
            continue
        raw = [int(x, 16) for x in p[1:]]
        frames = []
        for k, pc in enumerate(raw[HANDLER_FRAMES:]):
            pc = pc if k == 0 else pc - 1  # the interrupted address is exact, the others are return addresses
            i = bisect.bisect_right(starts, pc) - 1
            if i < 0 or pc >= maps[i][1]:
                frames.append(None)
                continue
            path = maps[i][2]
            addr = pc - bias[path] if pie[path] else pc
            symbolizer.want(path, addr)
            frames.append((path, addr))
        samples.append({"depth": len(raw), "frames": frames})
    return samples


def median(xs: list[float]) -> float:
    return statistics.median(xs) if xs else 0.0


def table(title: str, header: list[str], rows: list[list[str]]) -> str:
    out = [f"\n### {title}\n", "| " + " | ".join(header) + " |", "|" + "|".join("---" for _ in header) + "|"]
    return "\n".join(out + ["| " + " | ".join(r) + " |" for r in rows])


def short(name: str) -> str:
    name = name.replace("|", "\\|")
    return name if len(name) <= 110 else name[:107] + "..."


def shares_per_run(runs: list[dict], key) -> dict[str, list[float]]:
    """name -> share of the window samples of every round, over the names key(stack) yields per sample."""
    counters = []
    for r in runs:
        c = Counter()
        for stack in r["stacks"]:
            c.update(key(stack))
        counters.append(c)
    names = set().union(*counters)
    return {n: [c[n] / len(r["stacks"]) for c, r in zip(counters, runs)] for n in names}


def percent_ms(runs: list[dict], shares: list[float]) -> tuple[str, str]:
    return f"{100 * median(shares):.2f}", f"{median([s * r['cpu_ms'] for s, r in zip(shares, runs)]):.1f}"


def top_rows(runs: list[dict], shares: dict[str, list[float]], n: int) -> list[list[str]]:
    ranked = sorted(shares.items(), key=lambda kv: -median(kv[1]))[:n]
    return [[str(i + 1), f"`{short(name)}`", *percent_ms(runs, v)] for i, (name, v) in enumerate(ranked)]


def category_of(stack: list[str]) -> str:
    if any(re.search(TRACER[1], f) for f in stack):
        return TRACER[0]
    for category, regex in CATEGORIES:
        if re.search(regex, stack[0]):
            return category
    return OTHER


def report(mode: str, runs: list[dict], plain: list[dict], symbolizer: Symbolizer, folded_dir: Path | None) -> str:
    for r in runs:
        r["stacks"] = [[n for f in s["frames"] for n in (["[anon]"] if f is None else symbolizer.names[f])]
                       for s in r["samples"]]
        if folded_dir is not None:
            folded = Counter(";".join(reversed(s)) for s in r["stacks"])
            (folded_dir / f"folded-{mode}-{r['dir']}.txt").write_text("".join(f"{k} {v}\n" for k, v in folded.items()))
    out = [f"\n## {mode} mode: {len(runs)} sampled rounds, main thread, {WINDOW[0]} to {WINDOW[1]}"]

    def per_round(f, fmt="{:.0f}") -> str:
        return " / ".join(fmt.format(f(r)) for r in runs)

    def pct(f) -> list[float]:
        return [100 * f(r) / len(r["stacks"]) for r in runs]

    broken = pct(lambda r: sum(1 for s in r["stacks"] if "main" not in s))
    cut = pct(lambda r: sum(1 for s in r["samples"] if s["depth"] >= MAX_DEPTH))
    unresolved = pct(lambda r: sum(1 for s in r["stacks"] if s[0].startswith("[")))
    fmt = lambda xs: " / ".join(f"{x:.1f}" for x in xs)
    rows = [
        ["samples in the window", per_round(lambda r: len(r["stacks"])), f"{median([len(r['stacks']) for r in runs]):.0f}"],
        ["sampling interval requested, us of main-thread CPU time", "250", "250"],
        ["sampling interval effective, us (CPU ms of the window / samples)",
         per_round(lambda r: r["cpu_ms"] * 1000 / len(r["stacks"])),
         f"{median([r['cpu_ms'] * 1000 / len(r['stacks']) for r in runs]):.0f}"],
        ["window wall time, ms", per_round(lambda r: r["wall_ms"]), f"{median([r['wall_ms'] for r in runs]):.1f}"],
        ["window main-thread CPU time, ms", per_round(lambda r: r["cpu_ms"]), f"{median([r['cpu_ms'] for r in runs]):.1f}"],
        ["window main thread blocked (wall minus CPU), ms", per_round(lambda r: r["wall_ms"] - r["cpu_ms"]),
         f"{median([r['wall_ms'] - r['cpu_ms'] for r in runs]):.1f}"],
    ]
    if plain:
        rows.append(["window wall time of the runs without the sampler, ms", " / ".join(f"{r['wall_ms']:.0f}" for r in plain),
                     f"{median([r['wall_ms'] for r in plain]):.1f}"])
    for key in ("wait_ms", "worker_parse_ms", "worker_read_ms", "main_parse_ms", "main_read_ms"):
        if key in runs[0]["stats"]:
            rows.append([f"json_dom stats {key} (whole phase)", per_round(lambda r: r["stats"][key]),
                         f"{median([r['stats'][key] for r in runs]):.1f}"])
    rows += [
        ["samples without a `main` frame (broken or cut stack), %", fmt(broken), f"{median(broken):.1f}"],
        [f"samples cut at {MAX_DEPTH} frames, %", fmt(cut), f"{median(cut):.1f}"],
        ["samples whose innermost frame has no symbol, %", fmt(unresolved), f"{median(unresolved):.1f}"],
    ]
    out.append(table(f"1. Samples ({mode})", ["item", "per round", "median"], rows))

    header = ["#", "function", "% of window", "ms (CPU)"]
    out.append(table(f"2. Top {TOP} by self time ({mode})", header,
                     top_rows(runs, shares_per_run(runs, lambda s: [s[0]]), TOP)))
    out.append(table(f"3. Top {TOP} by inclusive time ({mode})", header,
                     top_rows(runs, shares_per_run(runs, set), TOP)))

    categories = shares_per_run(runs, lambda s: [category_of(s)])
    rows = [[c, *percent_ms(runs, categories.get(c, [0.0] * len(runs)))] for c in [TRACER[0]] + [c for c, _ in CATEGORIES] + [OTHER]]
    out.append(table(f"4. Self time by category ({mode}); medians of the rounds, so the rows need not sum to 100",
                     ["category", "% of window", "ms (CPU)"], rows))
    out.append("\nCategory regexes, searched in the cleaned name of the innermost function. The tracer row is "
               "checked first and searches every frame of the stack; then the rows in this order:\n")
    out += [f"- {c}: `{rx}`" for c, rx in [TRACER] + CATEGORIES]
    out.append(table(f"4b. Top 10 functions of \"{OTHER}\" by self time ({mode})", header,
                     top_rows(runs, shares_per_run(runs, lambda s: [s[0]] if category_of(s) == OTHER else []), 10)))

    def inclusive_rows(spec) -> list[list[str]]:
        rows = []
        for label, rx in spec:
            shares = [sum(1 for s in r["stacks"] if any(re.search(rx, f) for f in s)) / len(r["stacks"]) for r in runs]
            rows.append([label, f"`{rx}`", *percent_ms(runs, shares)])
        return rows

    out.append(table(f"5. Inclusive time under the loaders ({mode})", ["loader", "regex", "% of window", "ms (CPU)"],
                     inclusive_rows(LOADERS)))
    out.append(table(f"6. Inclusive time of the load tracer ({mode})", ["scope", "regex", "% of window", "ms (CPU)"],
                     inclusive_rows(TRACER_SCOPES)))
    return "\n".join(out)


def main() -> None:
    root = Path(sys.argv[1])
    folded_dir = Path(sys.argv[2]) if len(sys.argv) > 2 else None
    if folded_dir is not None:
        folded_dir.mkdir(parents=True, exist_ok=True)
    symbolizer = Symbolizer()
    sampled, plain = {}, {}
    for mode in sorted(p.name for p in root.iterdir() if p.is_dir() and (p / "1").is_dir() and not p.name.endswith("-plain")):
        if not (root / mode).is_dir():
            continue
        runs = []
        for d in sorted(p for p in (root / mode).iterdir() if (p / "samples.txt").exists()):
            info = read_trace(d / "trace.tsv")
            info["samples"] = read_samples(d, info, symbolizer)
            info["dir"] = d.name
            runs.append(info)
        sampled[mode] = runs
        plain_dir = root / f"{mode}-plain"
        plain[mode] = [read_trace(p / "trace.tsv") for p in sorted(plain_dir.iterdir()) if (p / "trace.tsv").exists()] \
            if plain_dir.is_dir() else []
    symbolizer.run()
    print("# JSON read phase of the game data load, main thread, sampled profile")
    for mode, runs in sampled.items():
        print(report(mode, runs, plain[mode], symbolizer, folded_dir))


if __name__ == "__main__":
    main()
