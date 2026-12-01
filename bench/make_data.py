#!/usr/bin/env python3
"""Make two equivalent copies of a BN data dir: plain .json and .jsonc with comments and trailing commas.

Both copies come from one serializer, so they differ only in comments, trailing commas and the extension.
Usage: make_data.py <src data dir> <out dir>
"""
import json
import shutil
import sys
from pathlib import Path


class Raw(str):
    pass


def dump(v, out, ind, jsonc):
    pad = "  " * ind
    if isinstance(v, Raw):
        out.append(v)
    elif isinstance(v, str):
        out.append(json.dumps(v, ensure_ascii=False))
    elif v is True or v is False or v is None:
        out.append(json.dumps(v))
    elif isinstance(v, list):
        if not v:
            out.append("[]")
            return
        out.append("[\n")
        for i, x in enumerate(v):
            if jsonc and ind == 0:
                out.append(f"{pad}  // entry {i}\n")
            out.append(pad + "  ")
            dump(x, out, ind + 1, jsonc)
            out.append(",\n" if jsonc or i + 1 < len(v) else "\n")
        out.append(pad + "]")
    elif isinstance(v, dict):
        if not v:
            out.append("{}")
            return
        out.append("{\n")
        if jsonc:
            out.append(f"{pad}  /* {len(v)} members */\n")
        items = list(v.items())
        for i, (k, x) in enumerate(items):
            out.append(f"{pad}  {json.dumps(k, ensure_ascii=False)}: ")
            dump(x, out, ind + 1, jsonc)
            out.append(",\n" if jsonc or i + 1 < len(items) else "\n")
        out.append(pad + "}")
    else:
        raise TypeError(type(v))


def pairs(kv):
    # Keep duplicate keys as they are, like the game reader does.
    return dict(kv)


def main():
    src, out = Path(sys.argv[1]), Path(sys.argv[2])
    for name, jsonc in (("data-json", False), ("data-jsonc", True)):
        dst = out / name
        shutil.copytree(src, dst, symlinks=True)
        count = 0
        for sub in ("json", "mods"):
            for f in sorted((dst / sub).rglob("*.json")):
                if f.name == "modinfo.json":
                    continue
                v = json.loads(f.read_text(encoding="utf-8"), parse_float=Raw, parse_int=Raw,
                               object_pairs_hook=pairs)
                buf = []
                dump(v, buf, 0, jsonc)
                text = "".join(buf) + "\n"
                if jsonc:
                    f.unlink()
                    f.with_suffix(".jsonc").write_text(text, encoding="utf-8")
                else:
                    f.write_text(text, encoding="utf-8")
                count += 1
        print(name, count, "files")


main()
