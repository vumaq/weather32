#!/usr/bin/env python3
"""Builds the settings page into weather32/page.h, from web/page.html and its Tailwind styles in web/page.css.

The board serves the page from its own Wi-Fi network, where phones have no internet, so the CSS is built
here and put inside the page, not loaded from a CDN. Needs Tailwind's standalone CLI (no Node):

    gh release download v4.3.5 -R tailwindlabs/tailwindcss -p tailwindcss-linux-x64 \\
        -D ~/.cache/tailwindcss/v4.3.5 && chmod +x ~/.cache/tailwindcss/v4.3.5/tailwindcss-linux-x64

or set TAILWINDCSS to where it is. Run from anywhere: python3 tools/make_page.py
"""
import gzip
import os
import pathlib
import subprocess
import sys

TAILWIND_VERSION = "4.3.5"
ROOT = pathlib.Path(__file__).resolve().parent.parent
WEB = ROOT / "web"
OUT = ROOT / "weather32" / "page.h"
LINK = '<link rel="stylesheet" href="page.css">'


def tailwind():
    exe = os.environ.get("TAILWINDCSS") or os.path.expanduser(
        f"~/.cache/tailwindcss/v{TAILWIND_VERSION}/tailwindcss-linux-x64")
    if not os.access(exe, os.X_OK):
        sys.exit(f"Tailwind's CLI isn't at {exe}: see the top of {__file__} for getting it")
    return exe


def main():
    css = subprocess.run([tailwind(), "--input", str(WEB / "page.css"), "--minify"],
                         check=True, capture_output=True, text=True, cwd=WEB).stdout.strip()
    html = (WEB / "page.html").read_text()
    if html.count(LINK) != 1:
        sys.exit(f"web/page.html needs exactly one {LINK}")
    page = html.replace(LINK, f"<style>{css}</style>")
    # stored gzipped (a third of the size in flash, and quicker over the board's Wi-Fi); every browser takes it
    gz = gzip.compress(page.encode(), compresslevel=9, mtime=0)
    rows = ",\n".join(",".join(str(b) for b in gz[i:i + 32]) for i in range(0, len(gz), 32))
    OUT.write_text(
        "// The settings page, gzipped, made by tools/make_page.py from web/page.html and web/page.css:\n"
        "// change those, not this.\n"
        "#pragma once\n"
        f"const uint8_t PAGE_GZ[] PROGMEM = {{\n{rows}}};\n")
    print(f"{OUT.relative_to(ROOT)}: {len(page)} bytes ({len(css)} of them CSS), {len(gz)} gzipped")


if __name__ == "__main__":
    main()
