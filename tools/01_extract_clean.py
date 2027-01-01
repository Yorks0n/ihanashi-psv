#!/usr/bin/env python3
"""
Step 1: Unpack app.asar, strip unused/backup/JP/debug scenario files,
normalize non-ASCII filenames into a clean ASCII mapping, and generate
work/asset_manifest.json + work/used_chars.txt.
"""

import argparse
import json
import os
import re
import struct
import sys
from pathlib import Path

PROJECT_DIR = Path(__file__).resolve().parent.parent
DEFAULT_ASAR_PATH = Path(
    os.environ.get(
        "IHANASHI_ASAR",
        str(PROJECT_DIR.parent / "イハナシの魔女/resources/app.asar"),
    )
)
RAW_DIR = PROJECT_DIR / "work/raw"
MANIFEST_PATH = PROJECT_DIR / "work/asset_manifest.json"
USED_CHARS_PATH = PROJECT_DIR / "work/used_chars.txt"

ACTIVE_SCENARIO_DIRS = {"akari", "tsumugi", "riru", "truth"}

# Deterministic ASCII mapping for the 4 Japanese-named BGM files
NON_ASCII_RENAME = {
    "08木漏れ日.mp3": "08_komorebi.mp3",
    "1_05_みずいろ.mp3": "1_05_mizuiro.mp3",
    "1_19_てのひら.mp3": "1_19_tenohira.mp3",
    "2_19_つないだ手.mp3": "2_19_tsunaidate.mp3",
}


def should_extract(rel_path: str) -> tuple[bool, str]:
    """Return (keep, category)."""
    if rel_path == "data/system/Config.tjs":
        return True, "config"
    if rel_path.startswith("data/bgimage/"):
        return True, "bg"
    if rel_path.startswith("data/fgimage/"):
        return True, "fg"
    if rel_path.startswith("data/image/"):
        return True, "ui_image"
    if rel_path.startswith("tyrano/images/system/"):
        return True, "ui_system"
    if rel_path.startswith("data/bgm/"):
        return True, "bgm"
    if rel_path.startswith("data/sound/voice/"):
        return True, "voice"
    if rel_path.startswith("data/sound/"):
        return True, "se"
    if rel_path.startswith("data/video/"):
        return True, "video"
    if rel_path.startswith("data/scenario/") and rel_path.endswith(".ks"):
        sub = rel_path[len("data/scenario/"):]
        parts = sub.split("/")
        if len(parts) == 1:
            if parts[0].startswith("debug"):
                return False, "skipped_debug"
            return True, "scenario_sys"
        if len(parts) == 2 and parts[0] in ACTIVE_SCENARIO_DIRS:
            return True, f"scenario_{parts[0]}"
        return False, "skipped_scenario"
    return False, "skipped_other"


def to_ascii_rel(category: str, rel_path: str) -> str:
    """Map raw relative path to clean ASCII path under build_assets/."""
    if category == "bg":
        sub = rel_path[len("data/bgimage/"):]
        return f"bg/{sub}"
    if category == "fg":
        sub = rel_path[len("data/fgimage/"):]
        return f"fg/{sub}"
    if category == "ui_image":
        sub = rel_path[len("data/image/"):]
        return f"ui/image/{sub}"
    if category == "ui_system":
        sub = rel_path[len("tyrano/images/system/"):]
        return f"ui/system/{sub}"
    if category == "bgm":
        name = rel_path[len("data/bgm/"):]
        name = NON_ASCII_RENAME.get(name, name)
        stem = os.path.splitext(name)[0]
        return f"bgm/{stem}.ogg"
    if category == "voice":
        sub = rel_path[len("data/sound/voice/"):]
        stem = os.path.splitext(sub)[0]
        return f"voice/{stem}.ogg"
    if category == "se":
        sub = rel_path[len("data/sound/"):]
        stem = os.path.splitext(sub)[0]
        return f"se/{stem}.ogg"
    if category == "video":
        name = rel_path[len("data/video/"):]
        if name.endswith(".webm"):
            return f"video/{os.path.splitext(name)[0]}"
        return f"video/{name}"
    return rel_path


def main():
    parser = argparse.ArgumentParser(description="Extract and clean Steam Ihanashi app.asar")
    parser.add_argument(
        "--asar",
        type=Path,
        default=DEFAULT_ASAR_PATH,
        help="Path to Steam game's resources/app.asar (or set IHANASHI_ASAR env var)",
    )
    args = parser.parse_args()
    asar_path = args.asar.expanduser().resolve()

    if not asar_path.exists():
        print(f"ERROR: {asar_path} not found. Pass --asar /path/to/resources/app.asar", file=sys.stderr)
        sys.exit(1)

    RAW_DIR.mkdir(parents=True, exist_ok=True)
    MANIFEST_PATH.parent.mkdir(parents=True, exist_ok=True)

    with open(asar_path, "rb") as f:
        size1, size2, size3, str_len = struct.unpack("<IIII", f.read(16))
        header = json.loads(f.read(str_len).decode("utf-8"))
        base_offset = 8 + size2

        entries = []

        def walk(node, prefix=""):
            if "files" in node:
                for k, v in node["files"].items():
                    walk(v, f"{prefix}/{k}" if prefix else k)
            else:
                entries.append((prefix, node.get("size", 0), int(node.get("offset", 0))))

        walk(header)

        manifest = {
            "source_asar": str(asar_path),
            "logical_resolution": [1280, 720],
            "target_resolution": [960, 544],
            "scale_factor": 0.75,
            "bgm_rename_map": NON_ASCII_RENAME,
            "counts": {},
            "assets": {},
            "scenarios": [],
        }
        counts = {}
        used_chars = set()
        extracted_bytes = 0
        skipped_count = 0

        for rel_path, size, offset in entries:
            keep, cat = should_extract(rel_path)
            if not keep:
                skipped_count += 1
                counts[cat] = counts.get(cat, 0) + 1
                continue

            counts[cat] = counts.get(cat, 0) + 1
            out_path = RAW_DIR / rel_path
            out_path.parent.mkdir(parents=True, exist_ok=True)

            # Extract bytes (skip rewrite if identical size already exists)
            if not (out_path.exists() and out_path.stat().st_size == size):
                f.seek(base_offset + offset)
                remaining = size
                with open(out_path, "wb") as out_f:
                    while remaining > 0:
                        chunk = f.read(min(remaining, 4 * 1024 * 1024))
                        if not chunk:
                            break
                        out_f.write(chunk)
                        remaining -= len(chunk)
            extracted_bytes += size

            if cat.startswith("scenario_"):
                manifest["scenarios"].append({
                    "raw_path": rel_path,
                    "scenario_rel": rel_path[len("data/scenario/"):],
                    "group": cat[len("scenario_"):],
                    "size": size,
                })
                txt = out_path.read_text(encoding="utf-8", errors="replace")
                for ch in txt:
                    if ord(ch) >= 32:
                        used_chars.add(ch)
            elif cat != "config":
                target_rel = to_ascii_rel(cat, rel_path)
                assert all(ord(c) < 128 for c in target_rel), f"Non-ASCII target: {target_rel}"
                manifest["assets"][rel_path] = {
                    "category": cat,
                    "raw_path": rel_path,
                    "target_rel": target_rel,
                    "raw_size": size,
                }

        manifest["counts"] = counts
        manifest["scenarios"].sort(key=lambda x: x["scenario_rel"])

    MANIFEST_PATH.write_text(json.dumps(manifest, ensure_ascii=False, indent=2), encoding="utf-8")

    # Add common UI/digits/punctuation to used_chars
    extra_ui = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz!@#$%^&*()-_=+[]{}|;:',.<>?/~` \n传述之魔女开始游戏读取存档系统设置鉴赏模式退出游戏章节选择履历自动跳过快进音量文字速度透明度保存成功覆盖空白存档返回标题确认取消页第章明篇紬篇莉露篇真相篇后记"
    used_chars.update(extra_ui)
    sorted_chars = "".join(sorted(used_chars))
    USED_CHARS_PATH.write_text(sorted_chars, encoding="utf-8")

    print(f"Extraction complete -> {RAW_DIR}")
    print(f"  Extracted files: {len(manifest['assets']) + len(manifest['scenarios']) + 1}")
    print(f"  Skipped files:   {skipped_count}")
    print(f"  Extracted size:  {extracted_bytes / (1024*1024):.2f} MB")
    print(f"  Unique chars:    {len(sorted_chars)}")
    print("  Category breakdown:")
    for k, v in sorted(counts.items()):
        print(f"    {k}: {v}")


if __name__ == "__main__":
    main()
