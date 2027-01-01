#!/usr/bin/env python3
"""
Stage a lightweight Demo asset bundle into work/demo_assets/ containing only:
- All compiled script metadata + demo scenes
- All UI/system images & font & media_meta.json
- Only the BGs, filter variants, FGs, BGMs, SEs, and Voices referenced by the Demo scenes + Title/System!
This makes Demo VPK tiny (~45 MB) so Vita3K installation & iteration takes seconds.
"""

import json
import os
import re
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD_ASSETS = ROOT / "build_assets"
DEMO_STAGE = ROOT / "work/demo_assets"

SYSTEM_REQUIRED = [
    "media_meta.json",
    "font/game.ttc",
    "bg/black.jpg",
    "bg/white.jpg",
    "bg/system/circle_logo.png",
    "bg/system/title_bg.png",
    "bg/system/title_bg2.png",
    "bg/system/disclaimer.jpg",
    "bg/system/bg_logo.jpg",
    "bg/system/chapter_release_higa.jpg",
    "bg/system/chapter_release_lilun.jpg",
    "bg/system/chapter_release_truth.jpg",
    "bgm/kuuhakutoseizyaku.ogg",
    "bgm/CoffeeAndYou.ogg",
    "bgm/GlobalTech.ogg",
    "bgm/Sensory_Nerve.ogg",
    "bgm/minamo.ogg",
    "se/button_on.ogg",
    "se/ketteibutton33.ogg",
    "se/Kick05.ogg",
    "se/teleport27.ogg",
    "voice/riru/riru1278.ogg",
    "voice/riru/riru1279.ogg",
    "voice/akari/akari1205.ogg",
    "voice/joe/joe0280.ogg",
    "voice/tsumugi/tsumugi0758.ogg",
    "voice/kiriko/kiriko0454.ogg",
]


def link_or_copy(src: Path, dst: Path):
    if not src.exists():
        return
    dst.parent.mkdir(parents=True, exist_ok=True)
    if dst.exists():
        return
    try:
        os.link(src, dst)
    except OSError:
        shutil.copy2(src, dst)


def main():
    if DEMO_STAGE.exists():
        shutil.rmtree(DEMO_STAGE)
    DEMO_STAGE.mkdir(parents=True, exist_ok=True)

    needed: set[str] = set(SYSTEM_REQUIRED)

    # Include all compiled scripts & UI images
    for sub in ("script", "ui"):
        base = BUILD_ASSETS / sub
        for p in base.rglob("*"):
            if p.is_file():
                needed.add(p.relative_to(BUILD_ASSETS).as_posix())

    # Scan all compiled scenes in script/scenes/
    media_meta = json.loads((BUILD_ASSETS / "media_meta.json").read_text(encoding="utf-8"))
    filter_map = media_meta.get("filter_variants", {})

    for sc_path in (BUILD_ASSETS / "script/scenes").glob("*.json"):
        doc = json.loads(sc_path.read_text(encoding="utf-8"))
        # Simulate voconfig counters to pull exact voices used in demo scenes
        vo_state = {}
        for op in doc.get("ops", []):
            for key in ("img", "audio", "color_bg", "mask", "graphic", "enterimg", "enterse", "clickse", "frame", "cg"):
                v = op.get(key)
                if isinstance(v, str) and v:
                    needed.add(v)
                    if v.startswith("bg/"):
                        bg_sub = v[3:]
                        for fk_rel in filter_map.get(bg_sub, {}).values():
                            needed.add(fk_rel)
            if op.get("op") == "choice":
                for opt in op.get("options", []):
                    for key in ("graphic", "enterimg", "enterse", "clickse"):
                        if opt.get(key):
                            needed.add(opt[key])
            elif op.get("op") == "voconfig":
                vo_state[op.get("name", "")] = [op.get("vostorage", ""), int(op.get("number", 0))]
            elif op.get("op") == "speaker":
                sp = op.get("id", "")
                if sp in vo_state:
                    pat, num = vo_state[sp]
                    needed.add(pat.replace("{number}", f"{num:04d}"))
                    vo_state[sp][1] = num + 1

    copied = 0
    total_bytes = 0
    for rel in sorted(needed):
        src = BUILD_ASSETS / rel
        if src.is_file():
            link_or_copy(src, DEMO_STAGE / rel)
            copied += 1
            total_bytes += src.stat().st_size

    print(f"Staged Demo assets -> {DEMO_STAGE}")
    print(f"  Files: {copied}, Size: {total_bytes / (1024*1024):.2f} MB")


if __name__ == "__main__":
    main()
