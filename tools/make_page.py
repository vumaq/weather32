#!/usr/bin/env python3
"""Builds the settings page into weather32/page.h, from web/page.html and web/page.css, with uiFramework32 (the look
and the scripts the 32 projects share: see uiFramework32/tools/uipage.py, and its top for getting Tailwind's CLI).
Run from anywhere: python3 tools/make_page.py
"""
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "uiFramework32" / "tools"))
import uipage  # noqa: E402

uipage.build(ROOT, ROOT / "weather32" / "page.h", [("page.html", "PAGE_GZ")])
