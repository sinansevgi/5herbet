#!/usr/bin/env python3
"""Makes a web page for the firmware: puts its .css and .js into the .html and
gzips it. The browser unpacks it, the Tab5 never does (web-apps.md §2).

    tools/webpage.py page.html out.gz [style.css script.js ...]
"""
import gzip
import pathlib
import sys

html, out, *parts = sys.argv[1:]
text = pathlib.Path(html).read_text(encoding="utf-8")
for p in parts:
    mark = f"<!--{pathlib.Path(p).name}-->"
    if text.count(mark) != 1:
        sys.exit(f"{html}: {mark} must be there once")
    tag = "style" if p.endswith(".css") else "script"
    body = pathlib.Path(p).read_text(encoding="utf-8")
    if f"</{tag}" in body:
        sys.exit(f"{p}: holds </{tag}")
    text = text.replace(mark, f"<{tag}>\n{body}</{tag}>")
data = gzip.compress(text.encode(), 9, mtime=0)
pathlib.Path(out).write_bytes(data)
print(f"{pathlib.Path(out).name}: {len(text.encode())} -> {len(data)} bytes")
