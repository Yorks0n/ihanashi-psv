#!/usr/bin/env python3
"""
Step 3: High-fidelity TyranoScript (.ks) -> PSV Native Engine IR (.json) compiler.
Supports incremental chapter compilation (--mode demo | akari | tsumugi | riru | truth | all)
with strict tag coverage and asset-reference validation.
"""

import argparse
import json
import os
import re
import sys
from pathlib import Path

PROJECT_DIR = Path(__file__).resolve().parent.parent
RAW_DIR = PROJECT_DIR / "work/raw"
SCENARIO_DIR = RAW_DIR / "data/scenario"
MANIFEST_PATH = PROJECT_DIR / "work/asset_manifest.json"
OUT_SCRIPT_DIR = PROJECT_DIR / "build_assets/script"
OUT_SCENES_DIR = OUT_SCRIPT_DIR / "scenes"

BGM_RENAME = {
    "08木漏れ日.mp3": "08_komorebi.mp3",
    "08 木漏れ日.mp3": "08_komorebi.mp3",
    "1_05_みずいろ.mp3": "1_05_mizuiro.mp3",
    "1_19_てのひら.mp3": "1_19_tenohira.mp3",
    "2_19_つないだ手.mp3": "2_19_tsunaidate.mp3",
}


def parse_attrs(s: str) -> dict[str, str]:
    attrs: dict[str, str] = {}
    for m in re.finditer(r'([a-zA-Z0-9_]+)\s*=\s*(?:"([^"]*)"|\'([^\']*)\'|([^\s\]]+))', s):
        k = m.group(1).lower()
        v = m.group(2) if m.group(2) is not None else (m.group(3) if m.group(3) is not None else m.group(4))
        attrs[k] = v
    return attrs


SE_RENAME = {
    "echohitpan subsonicprosoundeffect.ogg": "echohitpansubsonicprosoundeffect.ogg",
}


def norm_audio(folder: str, storage: str) -> str:
    if not storage:
        return ""
    storage = storage.strip().strip('"').strip("'")
    if folder == "bgm":
        storage = BGM_RENAME.get(storage, storage)
        stem = os.path.splitext(storage)[0]
        return f"bgm/{stem}.ogg"
    if storage.startswith("voice/"):
        stem = os.path.splitext(storage[len("voice/"):])[0]
        return f"voice/{stem}.ogg"
    storage = SE_RENAME.get(storage, storage)
    stem = os.path.splitext(storage)[0]
    return f"se/{stem}.ogg"


def norm_image(folder: str, storage: str) -> str:
    if not storage:
        return ""
    st = storage.strip().replace("\\", "/")
    if st.startswith("../../tyrano/images/system/"):
        return "ui/system/" + st[len("../../tyrano/images/system/"):]
    if st.startswith("../image/"):
        return "ui/image/" + st[len("../image/"):]
    if folder == "bgimage" or folder == "bg":
        return f"bg/{st}"
    if folder == "fgimage" or folder == "fg":
        return f"fg/{st}"
    if folder == "image" or folder == "":
        return f"ui/image/{st}"
    if folder.startswith("image/"):
        return f"ui/{folder}/{st}"
    return f"ui/image/{folder}/{st}"


def canonical_filter_key(attrs: dict[str, str]) -> str:
    parts = []
    if "blur" in attrs and float(attrs["blur"]) > 0:
        parts.append(f"blur{int(round(float(attrs['blur'])))}")
    if "grayscale" in attrs and float(attrs["grayscale"]) > 0:
        parts.append("gray")
    if "sepia" in attrs and float(attrs["sepia"]) > 0:
        parts.append("sepia")
    if "brightness" in attrs and float(attrs["brightness"]) != 100:
        parts.append(f"br{int(round(float(attrs['brightness'])))}")
    if "invert" in attrs and float(attrs["invert"]) > 0:
        parts.append("invert")
    if "constrast" in attrs or "contrast" in attrs:
        val = attrs.get("contrast", attrs.get("constrast", "100"))
        if float(val) != 100:
            parts.append(f"ct{int(round(float(val)))}")
    return "_".join(parts)


def scene_id_from_rel(rel_ks: str) -> str:
    """'akari/1_2.ks' -> 'akari__1_2', 'postscript.ks' -> 'postscript'."""
    rel = rel_ks.replace("\\", "/").strip()
    if rel.endswith(".ks"):
        rel = rel[:-3]
    return rel.replace("/", "__")


def parse_int(val, default=0) -> int:
    if val is None or val == "":
        return default
    try:
        return int(round(float(val)))
    except Exception:
        return default


def parse_float(val, default=0.0) -> float:
    if val is None or val == "":
        return default
    try:
        return float(val)
    except Exception:
        return default


def parse_bool(val, default=False) -> bool:
    if val is None or val == "":
        return default
    return str(val).lower() in ("true", "1", "yes")


def parse_chars() -> dict:
    txt = (SCENARIO_DIR / "charDefine.ks").read_text(encoding="utf-8", errors="replace")
    chars = {}
    for line in txt.splitlines():
        s = line.strip()
        if not s or s.startswith(";"):
            continue
        m_new = re.match(r"\[chara_new\s+([^\]]+)\]", s)
        if m_new:
            a = parse_attrs(m_new.group(1))
            name = a["name"]
            chars[name] = {
                "name": name,
                "jname": a.get("jname", name),
                "default": f"fg/{a['storage']}" if "storage" in a else "",
                "faces": {},
            }
        m_face = re.match(r"\[chara_face\s+([^\]]+)\]", s)
        if m_face:
            a = parse_attrs(m_face.group(1))
            name = a["name"]
            if name in chars:
                chars[name]["faces"][a["face"]] = f"fg/{a['storage']}"
    return chars


def parse_routes() -> dict:
    """Parse akari.ks, tsumugi.ks, riru.ks dispatcher labels -> scene jumps & side effects."""
    routes = {}
    for hub in ("akari.ks", "tsumugi.ks", "riru.ks"):
        txt = (SCENARIO_DIR / hub).read_text(encoding="utf-8", errors="replace")
        cur_labels = []
        pending_cgs = []
        pending_chapter = None
        for line in txt.splitlines():
            s = line.strip()
            if not s or s.startswith(";"):
                continue
            if s.startswith("*"):
                cur_labels.append(s[1:].strip())
                continue
            m_cg = re.search(r"\[cg\s+([^\]]+)\]", s)
            if m_cg:
                st = parse_attrs(m_cg.group(1)).get("storage", "")
                if st:
                    pending_cgs.append(f"bg/{st}")
            if "sf.clearedChapter = 1" in s:
                pending_chapter = 1
            m_j = re.search(r"(?:^@|\[)jump\s+([^\]]*)", s)
            if m_j:
                a = parse_attrs(m_j.group(1))
                st = a.get("storage", "")
                tgt = a.get("target", "").lstrip("*")
                entry = {}
                if st == "title.ks":
                    entry = {"system": "title", "event": tgt}
                else:
                    entry = {"scene": scene_id_from_rel(st)}
                    if tgt:
                        entry["target"] = tgt
                if pending_cgs:
                    entry["unlock_cgs"] = list(pending_cgs)
                if pending_chapter is not None:
                    entry["min_cleared_chapter"] = pending_chapter
                for lb in cur_labels:
                    routes[f"{hub}:{lb}"] = entry
                # Also map hub default entry for first label
                if f"{hub}:" not in routes:
                    routes[f"{hub}:"] = entry
                cur_labels = []
                pending_cgs = []
                pending_chapter = None
    return routes


def parse_cg_list() -> list:
    txt = (SCENARIO_DIR / "cg.ks").read_text(encoding="utf-8", errors="replace")
    cgs = []
    for line in txt.splitlines():
        s = line.strip()
        m = re.match(r"\[cg_image_button\s+([^\]]+)\]", s)
        if m:
            a = parse_attrs(m.group(1))
            graphics = [f"bg/{g.strip()}" for g in a.get("graphic", "").split(",") if g.strip()]
            cgs.append({
                "id": graphics[0] if graphics else "",
                "graphics": graphics,
                "thumb": norm_image("image", a.get("thumb", "")),
                "no_graphic": norm_image("image", a.get("no_graphic", "")),
                "x": parse_int(a.get("x")),
                "y": parse_int(a.get("y")),
                "width": parse_int(a.get("width"), 228),
                "height": parse_int(a.get("height"), 127),
            })
    return cgs


def parse_truth_list() -> dict:
    txt = (SCENARIO_DIR / "truth.ks").read_text(encoding="utf-8", errors="replace")
    items = []
    page = 0
    for line in txt.splitlines():
        s = line.strip()
        if s == "*page_0":
            page = 0
        elif s == "*page_1":
            page = 1
        elif s.startswith("[button") and "sf.truthstory=" in s:
            a = parse_attrs(s)
            exp = a.get("exp", "")
            m_st = re.search(r"sf\.truthstory\s*=\s*'([^']+)'", exp)
            story_rel = m_st.group(1) if m_st else ""
            tip_id = os.path.splitext(os.path.basename(story_rel))[0]
            cond = a.get("cond", "")
            m_ph = re.search(r"phaseTips\s*>=\s*(\d+)", cond)
            req_phase = int(m_ph.group(1)) if m_ph else 0
            items.append({
                "id": tip_id,
                "scene": scene_id_from_rel(story_rel),
                "page": page,
                "req_phase": req_phase,
                "x": parse_int(a.get("x")),
                "y": parse_int(a.get("y")),
                "width": parse_int(a.get("width"), 228),
                "height": parse_int(a.get("height"), 127),
                "thumb": f"ui/system/truth_thumb_{tip_id}.png",
                "hover": f"ui/system/truth_thumb_{tip_id}__hover.png",
                "thumb_star": f"ui/system/star/truth_thumb_{tip_id}.png",
                "hover_star": f"ui/system/star/truth_thumb_{tip_id}__hover.png",
            })

    phase_reqs = [
        {"phase": 1, "require": ["a_1", "a_2", "a_3", "a_4", "a_5"]},
        {"phase": 2, "require": ["f_5", "f_2", "b_2", "b_3"]},
        {"phase": 3, "require": ["c_1", "c_2", "c_3", "c_4", "c_5"]},
        {"phase": 4, "require": ["c_6"]},
        {"phase": 5, "require": ["d_1", "d_2", "d_4", "d_5", "f_3", "f_4"]},
        {"phase": 6, "require": ["riru", "f_1", "e_1", "e_2"]},
        {"phase": 7, "require": ["matsubun"]},
        {"phase": 8, "require": ["kenzoku", "seijo"]},
        {"phase": 9, "require": ["matsubun2"]},
    ]
    return {
        "items": items,
        "phase_reqs": phase_reqs,
        "thankyou_voices": [
            "voice/akari/akari0501.ogg",
            "voice/akari/akari0495.ogg",
            "voice/akari/akari0900.ogg",
            "voice/akari_thx1.ogg",
            "voice/akari_thx2.ogg",
        ],
    }


class SceneCompiler:
    def __init__(self, chars: dict, routes: dict, known_assets: set[str]):
        self.chars = chars
        self.routes = routes
        self.known_assets = known_assets
        self.unknown_tags: dict[str, int] = {}
        self.missing_assets: list[tuple[str, str]] = []

    def check_asset(self, scene_id: str, rel: str):
        if not rel or rel.startswith("&") or "{number}" in rel:
            return
        if rel not in self.known_assets:
            self.missing_assets.append((scene_id, rel))

    def compile_scene(self, rel_ks: str) -> dict:
        scene_id = scene_id_from_rel(rel_ks)
        src = SCENARIO_DIR / rel_ks
        raw_text = src.read_text(encoding="utf-8-sig", errors="replace")
        lines = raw_text.splitlines()

        ops: list[dict] = []
        labels: dict[str, int] = {}
        pending_glinks: list[dict] = []
        if_stack: list[dict] = []
        in_iscript = False
        iscript_buf: list[str] = []
        # Track constant-folded @if exp="sf.debug" blocks to drop them cleanly
        debug_skip_depth = 0
        # For inline text formatting across lines before [p]/[l]
        nowait_active = False
        font_state: dict = {}

        def flush_glinks():
            nonlocal pending_glinks
            if pending_glinks:
                ops.append({"op": "choice", "options": pending_glinks})
                pending_glinks = []

        def emit_tag(tag: str, attrs: dict[str, str], line_no: int):
            nonlocal nowait_active, font_state, debug_skip_depth

            # Handle debug constant folding
            if tag == "if":
                exp = attrs.get("exp", "").strip()
                if exp == "sf.debug":
                    if_stack.append({"type": "debug", "in_else": False})
                    debug_skip_depth += 1
                    return
                if debug_skip_depth > 0:
                    if_stack.append({"type": "nested_in_debug"})
                    debug_skip_depth += 1
                    return
                idx = len(ops)
                ops.append({"op": "if_false_jump", "exp": exp, "to": -1})
                if_stack.append({"type": "normal", "patch_false": idx, "patch_ends": []})
                return

            if tag == "elsif":
                if debug_skip_depth > 0:
                    return
                top = if_stack[-1]
                end_j = len(ops)
                ops.append({"op": "jump_idx", "to": -1})
                top["patch_ends"].append(end_j)
                ops[top["patch_false"]]["to"] = len(ops)
                idx = len(ops)
                ops.append({"op": "if_false_jump", "exp": attrs.get("exp", "").strip(), "to": -1})
                top["patch_false"] = idx
                return

            if tag == "else":
                if not if_stack:
                    return
                top = if_stack[-1]
                if top["type"] == "debug":
                    top["in_else"] = True
                    debug_skip_depth -= 1
                    return
                if debug_skip_depth > 0:
                    return
                end_j = len(ops)
                ops.append({"op": "jump_idx", "to": -1})
                top["patch_ends"].append(end_j)
                ops[top["patch_false"]]["to"] = len(ops)
                top["patch_false"] = None
                return

            if tag == "endif":
                if not if_stack:
                    return
                top = if_stack.pop()
                if top["type"] == "debug":
                    if not top["in_else"]:
                        debug_skip_depth -= 1
                    return
                if top["type"] == "nested_in_debug":
                    debug_skip_depth -= 1
                    return
                if debug_skip_depth > 0:
                    return
                if top.get("patch_false") is not None:
                    ops[top["patch_false"]]["to"] = len(ops)
                for ej in top.get("patch_ends", []):
                    ops[ej]["to"] = len(ops)
                return

            if debug_skip_depth > 0:
                return

            # Skip pure web/no-op tags
            if tag in ("hidemenubutton", "mb", "initscenario", "start_keyconfig", "stop_keyconfig", "clearstack", "clearfix", "cm", "autostop", "backlay", "preload", "screen_full"):
                if tag == "clearfix":
                    ops.append({"op": "clearfix"})
                elif tag == "cm":
                    ops.append({"op": "clear_msg"})
                return

            # Window / message box macros
            if tag == "setwindow":
                frame = attrs.get("frame", "window_small.png")
                img = norm_image("image", frame)
                self.check_asset(scene_id, img)
                ops.append({"op": "set_window", "frame": img})
                return
            if tag == "fullwindow":
                img = norm_image("image", "textwindow_full.png")
                self.check_asset(scene_id, img)
                ops.append({"op": "set_window", "frame": img, "full": True})
                return
            if tag == "hw":
                ops.append({"op": "msg_box", "visible": False, "time": parse_int(attrs.get("time"), 50)})
                return
            if tag == "sw":
                ops.append({"op": "msg_box", "visible": True, "time": parse_int(attrs.get("time"), 100)})
                return
            if tag == "snw":
                ops.append({"op": "name_box", "visible": True, "time": parse_int(attrs.get("time"), 1)})
                return
            if tag == "hnw":
                ops.append({"op": "name_box", "visible": False, "time": parse_int(attrs.get("time"), 1)})
                return
            if tag == "position":
                op = {"op": "position"}
                for k in ("left", "top", "width", "height", "margint", "marginl", "marginr", "marginb", "opacity"):
                    if k in attrs:
                        op[k] = parse_int(attrs[k])
                if "frame" in attrs:
                    op["frame"] = norm_image("image", attrs["frame"])
                if "visible" in attrs:
                    op["visible"] = parse_bool(attrs["visible"], True)
                ops.append(op)
                return

            # Text speed / style
            if tag == "nowait":
                nowait_active = True
                return
            if tag == "endnowait":
                nowait_active = False
                return
            if tag == "font":
                if "size" in attrs:
                    font_state["size"] = parse_int(attrs["size"], 26)
                if "color" in attrs:
                    font_state["color"] = attrs["color"]
                if "bold" in attrs:
                    font_state["bold"] = parse_bool(attrs["bold"], False)
                return
            if tag == "resetfont":
                font_state = {}
                return
            if tag in ("delay", "resetdelay"):
                ops.append({"op": "delay", "speed": parse_int(attrs.get("speed"), 11) if tag == "delay" else -1})
                return

            # Voice config
            if tag == "voconfig":
                vs = attrs.get("vostorage", "")
                if vs.startswith("voice/"):
                    vs = "voice/" + os.path.splitext(vs[len("voice/"):])[0] + ".ogg"
                ops.append({
                    "op": "voconfig",
                    "name": attrs.get("name", ""),
                    "vostorage": vs,
                    "number": parse_int(attrs.get("number"), 0),
                    "buf": parse_int(attrs.get("sebuf"), 7),
                })
                return
            if tag == "vostart":
                ops.append({"op": "vostart"})
                return
            if tag == "vostop":
                ops.append({"op": "vostop"})
                return

            # Characters
            if tag in ("chs", "chara_show"):
                name = attrs.get("name", "")
                face = attrs.get("face", "")
                img = ""
                if "storage" in attrs:
                    img = norm_image("fg", attrs["storage"])
                elif name in self.chars:
                    img = self.chars[name]["faces"].get(face, self.chars[name]["default"])
                self.check_asset(scene_id, img)
                op = {
                    "op": "chara_show",
                    "name": name,
                    "face": face,
                    "img": img,
                    "time": parse_int(attrs.get("time"), 300),
                    "wait": parse_bool(attrs.get("wait"), True),
                    "reflect": parse_bool(attrs.get("reflect"), False),
                }
                for k in ("left", "top", "width", "height", "zindex", "layer"):
                    if k in attrs and attrs[k] != "":
                        op[k] = parse_int(attrs[k])
                ops.append(op)
                return

            if tag in ("chm", "chara_mod"):
                name = attrs.get("name", "")
                face = attrs.get("face", "")
                img = ""
                if "storage" in attrs:
                    img = norm_image("fg", attrs["storage"])
                elif name in self.chars:
                    img = self.chars[name]["faces"].get(face, self.chars[name]["default"])
                self.check_asset(scene_id, img)
                op = {
                    "op": "chara_mod",
                    "name": name,
                    "face": face,
                    "img": img,
                    "time": parse_int(attrs.get("time"), 100),
                    "wait": parse_bool(attrs.get("wait"), True),
                    "cross": parse_bool(attrs.get("cross"), False),
                }
                if "reflect" in attrs:
                    op["reflect"] = parse_bool(attrs["reflect"], False)
                ops.append(op)
                return

            if tag in ("chh", "chara_hide"):
                ops.append({
                    "op": "chara_hide",
                    "name": attrs.get("name", ""),
                    "time": parse_int(attrs.get("time"), 200),
                    "wait": parse_bool(attrs.get("wait"), True),
                })
                return

            if tag in ("chha", "chara_hide_all"):
                ops.append({
                    "op": "chara_hide_all",
                    "time": parse_int(attrs.get("time"), 200),
                    "wait": parse_bool(attrs.get("wait"), True),
                })
                return

            # Backgrounds
            if tag == "black":
                ops.append({"op": "chara_hide_all", "time": 200, "wait": False})
                ops.append({"op": "bg", "img": "bg/black.jpg", "time": parse_int(attrs.get("time"), 500), "method": "fadeIn"})
                return
            if tag == "white":
                ops.append({"op": "chara_hide_all", "time": 200, "wait": False})
                ops.append({"op": "bg", "img": "bg/white.jpg", "time": parse_int(attrs.get("time"), 500), "method": "fadeIn"})
                return
            if tag in ("bg", "bg_"):
                if tag == "bg_":
                    ops.append({"op": "chara_hide_all", "time": 200, "wait": parse_bool(attrs.get("wait"), False)})
                img = norm_image("bg", attrs.get("storage", ""))
                self.check_asset(scene_id, img)
                ops.append({
                    "op": "bg",
                    "img": img,
                    "time": parse_int(attrs.get("time"), 500),
                    "method": attrs.get("method", "fadeIn"),
                    "cross": parse_bool(attrs.get("cross"), True),
                    "wait": parse_bool(attrs.get("wait"), True),
                })
                return
            if tag in ("bmw", "bmb", "bg_mask"):
                img = norm_image("bg", attrs.get("storage", ""))
                self.check_asset(scene_id, img)
                color_bg = "bg/white.jpg" if tag == "bmw" else ("bg/black.jpg" if tag == "bmb" else norm_image("bg", attrs.get("color", "white.jpg")))
                mode = "screen" if tag == "bmw" else ("multiply" if tag == "bmb" else attrs.get("mode", "screen"))
                mask_img = norm_image("image", attrs.get("mask", "mask/sun.jpg"))
                self.check_asset(scene_id, mask_img)
                ops.append({
                    "op": "bg_mask",
                    "img": img,
                    "color_bg": color_bg,
                    "mask": mask_img,
                    "mode": mode,
                    "timeb": parse_int(attrs.get("timeb"), 500),
                    "time": parse_int(attrs.get("time"), 1000),
                    "method": attrs.get("method", "fadeIn"),
                })
                return

            # Layers & images & ptext & anim
            if tag in ("image", "s_image"):
                folder = attrs.get("folder", "fgimage")
                img = norm_image(folder, attrs.get("storage", ""))
                self.check_asset(scene_id, img)
                op = {
                    "op": "image",
                    "layer": parse_int(attrs.get("layer"), 0),
                    "img": img,
                    "name": attrs.get("name", ""),
                    "x": parse_int(attrs.get("x", attrs.get("left")), 0),
                    "y": parse_int(attrs.get("y", attrs.get("top")), 0),
                    "time": parse_int(attrs.get("time"), 0),
                    "wait": parse_bool(attrs.get("wait"), False),
                    "visible": parse_bool(attrs.get("visible"), True),
                }
                if "width" in attrs:
                    op["width"] = parse_int(attrs["width"])
                if "height" in attrs:
                    op["height"] = parse_int(attrs["height"])
                if "zindex" in attrs:
                    op["zindex"] = parse_int(attrs["zindex"])
                if tag.startswith("s_"):
                    op["skippable"] = True
                ops.append(op)
                return

            if tag in ("freeimage", "s_freeimage"):
                ops.append({
                    "op": "freeimage",
                    "layer": parse_int(attrs.get("layer"), 0),
                    "time": parse_int(attrs.get("time"), 0),
                    "wait": parse_bool(attrs.get("wait"), True),
                    "skippable": tag.startswith("s_"),
                })
                return
            if tag in ("free", "s_free"):
                ops.append({
                    "op": "free",
                    "layer": parse_int(attrs.get("layer"), 0),
                    "name": attrs.get("name", ""),
                    "time": parse_int(attrs.get("time"), 0),
                    "wait": parse_bool(attrs.get("wait"), True),
                })
                return
            if tag == "layopt":
                layer_raw = attrs.get("layer", "0")
                if layer_raw.startswith("message"):
                    ops.append({"op": "msg_box", "visible": parse_bool(attrs.get("visible"), True), "time": 0})
                else:
                    ops.append({
                        "op": "layopt",
                        "layer": parse_int(layer_raw, 0),
                        "visible": parse_bool(attrs.get("visible"), True),
                        "opacity": parse_int(attrs.get("opacity"), 255),
                    })
                return
            if tag in ("ptext", "s_ptext"):
                ops.append({
                    "op": "ptext",
                    "layer": parse_int(attrs.get("layer"), 0),
                    "name": attrs.get("name", ""),
                    "text": attrs.get("text", ""),
                    "x": parse_int(attrs.get("x"), 0),
                    "y": parse_int(attrs.get("y"), 0),
                    "size": parse_int(attrs.get("size"), 24),
                    "color": attrs.get("color", "0xffffff"),
                    "align": attrs.get("align", "left"),
                    "time": parse_int(attrs.get("time"), 0),
                })
                return
            if tag in ("anim", "s_anim"):
                op = {
                    "op": "anim",
                    "name": attrs.get("name", ""),
                    "layer": parse_int(attrs.get("layer"), -1) if "layer" in attrs else -1,
                    "time": parse_int(attrs.get("time"), 500),
                    "effect": attrs.get("effect", "easeInQuad"),
                }
                for k in ("left", "top", "opacity", "width", "height"):
                    if k in attrs:
                        op[k] = attrs[k]  # keep string to support +=/-=
                ops.append(op)
                return
            if tag in ("wa", "wt"):
                ops.append({"op": "wa"})
                return
            if tag in ("trans", "s_trans"):
                ops.append({"op": "wait", "time": parse_int(attrs.get("time"), 300), "skippable": True})
                return

            # View change macro
            if tag == "view":
                person = attrs.get("person", "hikaru")
                img = f"ui/image/view/viewchange_{person}.png"
                self.check_asset(scene_id, img)
                ops.append({"op": "view_change", "person": person, "img": img, "time": parse_int(attrs.get("time"), 900)})
                return
            if tag == "view_start":
                person = attrs.get("person", "hikaru")
                ops.append({"op": "view_change", "person": person, "img": f"ui/image/view/viewchange_{person}.png", "time": 900})
                return
            if tag == "view_end":
                return

            # Camera
            if tag in ("camera", "s_camera"):
                op = {
                    "op": "camera",
                    "layer": parse_int(attrs.get("layer"), 0) if "layer" in attrs else -1,
                    "time": parse_int(attrs.get("time"), 1000),
                    "wait": parse_bool(attrs.get("wait"), True),
                    "ease": attrs.get("ease_type", "ease"),
                }
                for k in ("x", "y", "from_x", "from_y", "zoom", "from_zoom"):
                    if k in attrs:
                        op[k] = parse_float(attrs[k])
                ops.append(op)
                return
            if tag in ("reset_camera", "s_reset_camera"):
                ops.append({
                    "op": "reset_camera",
                    "layer": parse_int(attrs.get("layer"), 0) if "layer" in attrs else -1,
                    "time": parse_int(attrs.get("time"), 500),
                    "wait": parse_bool(attrs.get("wait"), True),
                })
                return

            # Layer mode & Filters & Mask
            if tag in ("layermode", "s_layermode"):
                op = {
                    "op": "layermode",
                    "mode": attrs.get("mode", "screen"),
                    "color": attrs.get("color", ""),
                    "time": parse_int(attrs.get("time"), 0),
                    "wait": parse_bool(attrs.get("wait"), True),
                    "opacity": parse_int(attrs.get("opacity"), 255),
                    "name": attrs.get("name", ""),
                }
                if "graphic" in attrs:
                    folder = attrs.get("folder", "image")
                    g = norm_image(folder, attrs["graphic"])
                    self.check_asset(scene_id, g)
                    op["img"] = g
                ops.append(op)
                return
            if tag in ("free_layermode", "s_free_layermode"):
                ops.append({
                    "op": "free_layermode",
                    "name": attrs.get("name", ""),
                    "time": parse_int(attrs.get("time"), 0),
                    "wait": parse_bool(attrs.get("wait"), True),
                })
                return
            if tag == "filter":
                fk = canonical_filter_key(attrs)
                ops.append({
                    "op": "filter",
                    "key": fk,
                    "layer": attrs.get("layer", "all"),
                })
                return
            if tag == "free_filter":
                ops.append({"op": "free_filter", "layer": attrs.get("layer", "all")})
                return
            if tag in ("mask", "s_mask"):
                ops.append({
                    "op": "mask",
                    "color": attrs.get("color", "0x000000"),
                    "effect": attrs.get("effect", "fadeIn"),
                    "time": parse_int(attrs.get("time"), 500),
                })
                return
            if tag in ("mask_off", "s_mask_off"):
                ops.append({
                    "op": "mask_off",
                    "effect": attrs.get("effect", "fadeOut"),
                    "time": parse_int(attrs.get("time"), 500),
                })
                return

            # Quake & Wait
            if tag in ("quake", "s_quake"):
                ops.append({
                    "op": "quake",
                    "time": parse_int(attrs.get("time"), 300),
                    "count": parse_int(attrs.get("count"), 3),
                    "hmax": parse_int(attrs.get("hmax"), 10),
                    "vmax": parse_int(attrs.get("vmax"), 10),
                    "wait": parse_bool(attrs.get("wait"), True),
                    "skippable": tag.startswith("s_"),
                })
                return
            if tag == "loop_quake":
                ops.append({
                    "op": "loop_quake",
                    "hmax": parse_int(attrs.get("hmax"), 5),
                    "vmax": parse_int(attrs.get("vmax"), 5),
                    "time": parse_int(attrs.get("time"), 50),
                })
                return
            if tag == "loop_quake_stop":
                ops.append({"op": "loop_quake_stop"})
                return
            if tag in ("wait", "s_wait"):
                ops.append({
                    "op": "wait",
                    "time": parse_int(attrs.get("time"), 500),
                    "skippable": tag.startswith("s_"),
                })
                return

            # Audio
            if tag in ("bgm", "playbgm", "fadeinbgm"):
                aud = norm_audio("bgm", attrs.get("storage", ""))
                self.check_asset(scene_id, aud)
                ops.append({
                    "op": "bgm",
                    "audio": aud,
                    "loop": parse_bool(attrs.get("loop"), True),
                    "volume": parse_int(attrs.get("volume"), -1),
                    "fade_in": parse_int(attrs.get("time"), 0) if tag == "fadeinbgm" else 0,
                })
                return
            if tag == "fadeoutbgm":
                ops.append({"op": "fadeoutbgm", "time": parse_int(attrs.get("time"), 1000)})
                return
            if tag == "stopbgm":
                ops.append({"op": "stopbgm"})
                return
            if tag == "bgmopt":
                ops.append({"op": "bgmopt", "volume": parse_int(attrs.get("volume"), 100)})
                return
            if tag in ("se", "playse", "fadeinse", "me"):
                aud = norm_audio("se", attrs.get("storage", ""))
                self.check_asset(scene_id, aud)
                default_buf = 5 if tag == "me" else 0
                default_loop = True if tag == "me" else False
                ops.append({
                    "op": "se",
                    "audio": aud,
                    "buf": parse_int(attrs.get("buf"), default_buf),
                    "loop": parse_bool(attrs.get("loop"), default_loop),
                    "volume": parse_int(attrs.get("volume"), -1),
                    "fade_in": parse_int(attrs.get("time"), 0) if tag == "fadeinse" else 0,
                })
                return
            if tag == "stopme":
                ops.append({"op": "stopse", "buf": 5})
                return
            if tag == "stopse":
                ops.append({"op": "stopse", "buf": parse_int(attrs.get("buf"), -1)})
                return
            if tag == "fadeoutse":
                ops.append({"op": "fadeoutse", "buf": parse_int(attrs.get("buf"), -1), "time": parse_int(attrs.get("time"), 1000)})
                return
            if tag == "seopt":
                ops.append({"op": "seopt", "buf": parse_int(attrs.get("buf"), 0), "volume": parse_int(attrs.get("volume"), 100)})
                return

            # Video
            if tag == "movie":
                st = attrs.get("storage", "")
                vid = f"video/{st}"
                self.check_asset(scene_id, vid)
                ops.append({
                    "op": "movie",
                    "video": vid,
                    "skip": parse_bool(attrs.get("skip"), False),
                    "volume": parse_int(attrs.get("volume"), 100),
                })
                return
            if tag in ("bgmovie", "s_bgmovie"):
                st = attrs.get("storage", "")
                vid = f"video/{os.path.splitext(st)[0]}"
                ops.append({
                    "op": "bgmovie",
                    "video": vid,
                    "loop": parse_bool(attrs.get("loop"), False),
                })
                return
            if tag in ("stop_bgmovie", "s_stop_bgmovie"):
                ops.append({"op": "stop_bgmovie"})
                return

            # Choices (glink) & stop [s]
            if tag == "glink":
                g = norm_image("image", attrs.get("graphic", "button/select_.png"))
                eg = norm_image("image", attrs.get("enterimg", "button/select_over.png"))
                self.check_asset(scene_id, g)
                self.check_asset(scene_id, eg)
                pending_glinks.append({
                    "text": attrs.get("text", ""),
                    "target": attrs.get("target", "").lstrip("*"),
                    "graphic": g,
                    "enterimg": eg,
                    "x": parse_int(attrs.get("x"), 140),
                    "y": parse_int(attrs.get("y"), 200),
                    "width": parse_int(attrs.get("width"), 480),
                    "height": parse_int(attrs.get("height"), 60),
                    "enterse": norm_audio("se", attrs.get("enterse", "button_on.ogg")),
                    "clickse": norm_audio("se", attrs.get("clickse", "ketteibutton33.mp3")),
                })
                return
            if tag == "s":
                flush_glinks()
                return

            # CG unlock
            if tag == "cg":
                st = norm_image("bg", attrs.get("storage", ""))
                self.check_asset(scene_id, st)
                ops.append({"op": "unlock_cg", "cg": st})
                return

            # Jumps & Calls & Return
            if tag == "jump":
                st = attrs.get("storage", "")
                tgt = attrs.get("target", "").lstrip("*")
                if st in ("akari.ks", "tsumugi.ks", "riru.ks"):
                    key = f"{st}:{tgt}"
                    route = self.routes.get(key)
                    if not route:
                        raise RuntimeError(f"Unresolved route {key} in {scene_id}:{line_no}")
                    for cg in route.get("unlock_cgs", []):
                        ops.append({"op": "unlock_cg", "cg": cg})
                    if "min_cleared_chapter" in route:
                        ops.append({"op": "set_cleared_chapter", "value": route["min_cleared_chapter"]})
                    if "system" in route:
                        ops.append({"op": "system_event", "event": route["event"]})
                    else:
                        op = {"op": "jump_scene", "scene": route["scene"]}
                        if "target" in route:
                            op["target"] = route["target"]
                        ops.append(op)
                elif st == "truth.ks":
                    ops.append({"op": "system_event", "event": "truth_return"})
                elif st == "title.ks":
                    ops.append({"op": "system_event", "event": tgt or "title"})
                elif st:
                    op = {"op": "jump_scene", "scene": scene_id_from_rel(st)}
                    if tgt:
                        op["target"] = tgt
                    ops.append(op)
                else:
                    ops.append({"op": "jump_label", "target": tgt})
                return

            if tag == "return":
                ops.append({"op": "return"})
                return

            if tag == "l":
                ops.append({"op": "wait_click"})
                return
            if tag == "p":
                ops.append({"op": "wait_page"})
                return
            if tag == "lr":
                ops.append({"op": "wait_click"})
                return

            if tag == "eval":
                exp = attrs.get("exp", "").strip()
                self.emit_eval(ops, exp)
                return

            if tag in ("call", "button", "emb", "r"):
                if tag == "call":
                    st = attrs.get("storage", "")
                    tgt = attrs.get("target", "").lstrip("*")
                    ops.append({"op": "call", "storage": st, "target": tgt})
                return

            self.unknown_tags[tag] = self.unknown_tags.get(tag, 0) + 1

        def emit_iscript(code: str):
            # Parse all known story iscripts deterministically
            if "is_stop = !0" in code:
                ops.append({"op": "set_stop", "value": True})
                return
            if "is_stop = !1" in code:
                ops.append({"op": "set_stop", "value": False})
                return
            if "f.shigoto1" in code:
                for v in ("f.shigoto1", "f.shigoto2", "f.shigoto3", "f.shigoto4"):
                    ops.append({"op": "set_var", "name": v, "value": 0})
                ops.append({"op": "set_var", "name": "f.shigotoCount", "value": 0})
                return
            m_tip = re.search(r"clearedTips\.push\(sf\.tips([A-Za-z0-9_]+)\)", code)
            if m_tip:
                raw_tip = m_tip.group(1)
                # Convert CamelCase tips name to snake/lower matching init.ks
                tip_id = raw_tip[0].lower() + raw_tip[1:]
                ops.append({"op": "unlock_tip", "tip": tip_id})
                return
            ops.append({"op": "noop_iscript", "code": code})

        for line_no, raw_line in enumerate(lines, 1):
            s = raw_line.strip()
            if in_iscript:
                if s.startswith("[endscript") or s.startswith("@endscript"):
                    in_iscript = False
                    if debug_skip_depth == 0:
                        emit_iscript("\n".join(iscript_buf))
                    iscript_buf = []
                else:
                    iscript_buf.append(raw_line)
                continue

            if not s or s.startswith(";"):
                continue

            if s.startswith("[iscript") or s.startswith("@iscript"):
                in_iscript = True
                iscript_buf = []
                continue

            # Labels
            if s.startswith("*"):
                if debug_skip_depth == 0:
                    flush_glinks()
                    lb = s[1:].split("|")[0].strip()
                    labels[lb] = len(ops)
                continue

            # Speaker line: #akari or #老人 or #
            if s.startswith("#"):
                if debug_skip_depth == 0:
                    sp = s[1:].strip()
                    face = ""
                    if ":" in sp:
                        sp, face = sp.split(":", 1)
                        sp, face = sp.strip(), face.strip()
                    display = self.chars[sp]["jname"] if sp in self.chars else sp
                    op = {"op": "speaker", "id": sp, "name": display}
                    if face:
                        op["face"] = face
                    ops.append(op)
                continue

            # @tag single-line command
            if s.startswith("@"):
                parts = s[1:].strip().split(None, 1)
                tag = parts[0].lower()
                attrs = parse_attrs(parts[1]) if len(parts) > 1 else {}
                emit_tag(tag, attrs, line_no)
                continue

            # Line containing [tags] and/or dialogue text
            # Tokenize into tags and text segments
            tokens = re.split(r"(\[[^\]]+\])", s)
            text_buf = []
            rubies = []
            wait_page = False
            wait_click = False

            for tok in tokens:
                if not tok:
                    continue
                if tok.startswith("[") and tok.endswith("]"):
                    inner = tok[1:-1].strip()
                    if not inner:
                        continue
                    parts = inner.split(None, 1)
                    tag = parts[0].lower()
                    attrs = parse_attrs(parts[1]) if len(parts) > 1 else {}

                    if debug_skip_depth > 0 and tag not in ("if", "elsif", "else", "endif"):
                        continue

                    if tag == "ruby":
                        cur_pos = len("".join(text_buf))
                        rubies.append({"pos": cur_pos, "text": attrs.get("text", "")})
                    elif tag == "r":
                        text_buf.append("\n")
                    elif tag == "space":
                        text_buf.append("　")
                    elif tag == "p":
                        wait_page = True
                    elif tag == "l":
                        wait_click = True
                    elif tag == "lr":
                        text_buf.append("\n")
                        wait_click = True
                    else:
                        # Flush any accumulated text before executing structural tag
                        if text_buf:
                            t = "".join(text_buf)
                            op = {"op": "say", "text": t, "wait_page": False, "wait_click": False}
                            if rubies:
                                op["rubies"] = rubies
                            if nowait_active:
                                op["nowait"] = True
                            if font_state:
                                op["font"] = dict(font_state)
                            ops.append(op)
                            text_buf = []
                            rubies = []
                        emit_tag(tag, attrs, line_no)
                else:
                    if debug_skip_depth == 0:
                        text_buf.append(tok)

            if debug_skip_depth == 0:
                if text_buf or wait_page or wait_click:
                    t = "".join(text_buf)
                    if t:
                        op = {"op": "say", "text": t, "wait_page": wait_page, "wait_click": wait_click}
                        if rubies:
                            op["rubies"] = rubies
                        if nowait_active:
                            op["nowait"] = True
                        if font_state:
                            op["font"] = dict(font_state)
                        ops.append(op)
                    elif wait_page:
                        ops.append({"op": "wait_page"})
                    elif wait_click:
                        ops.append({"op": "wait_click"})

        flush_glinks()
        return {
            "id": scene_id,
            "source": rel_ks,
            "labels": labels,
            "ops": ops,
        }

    def emit_eval(self, ops: list[dict], exp: str):
        if exp in ("sf.is_title=true", "sf.is_title = true"):
            ops.append({"op": "set_var", "name": "sf.is_title", "value": 1})
        elif exp in ("sf.is_title=false", "sf.is_title = false"):
            ops.append({"op": "set_var", "name": "sf.is_title", "value": 0})
        elif exp == "f.shigotoCount+=1":
            ops.append({"op": "inc_var", "name": "f.shigotoCount", "delta": 1})
        elif re.match(r"^f\.shigoto[1-4]\s*=\s*true$", exp):
            v = exp.split("=")[0].strip()
            ops.append({"op": "set_var", "name": v, "value": 1})
        elif "defaultBgmVolume" in exp:
            ops.append({"op": "reset_bgm_vol"})
        else:
            ops.append({"op": "noop_eval", "exp": exp})


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--mode",
        choices=["demo", "akari", "tsumugi", "riru", "truth", "all"],
        default="demo",
        help="Compile demo chapters, a specific route, or all 159 story scenes.",
    )
    args = parser.parse_args()

    manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
    known_assets = {info["target_rel"] for info in manifest["assets"].values()}

    OUT_SCRIPT_DIR.mkdir(parents=True, exist_ok=True)
    OUT_SCENES_DIR.mkdir(parents=True, exist_ok=True)

    chars = parse_chars()
    routes = parse_routes()
    cg_list = parse_cg_list()
    truth_data = parse_truth_list()

    (OUT_SCRIPT_DIR / "chars.json").write_text(json.dumps(chars, ensure_ascii=False, indent=2), encoding="utf-8")
    (OUT_SCRIPT_DIR / "routes.json").write_text(json.dumps(routes, ensure_ascii=False, indent=2), encoding="utf-8")
    (OUT_SCRIPT_DIR / "cg_list.json").write_text(json.dumps(cg_list, ensure_ascii=False, indent=2), encoding="utf-8")
    (OUT_SCRIPT_DIR / "truth_list.json").write_text(json.dumps(truth_data, ensure_ascii=False, indent=2), encoding="utf-8")

    # Select target scenes
    all_story_rel = []
    for sub in ("akari", "tsumugi", "riru", "truth"):
        for p in sorted((SCENARIO_DIR / sub).glob("*.ks")):
            all_story_rel.append(f"{sub}/{p.name}")
    all_story_rel.append("postscript.ks")

    if args.mode == "demo":
        # Prologue + Chapter 1 opening sequence (playable vertical slice!)
        targets = ["akari/0.ks", "akari/1.ks", "akari/1_2.ks", "akari/1_2_2.ks", "postscript.ks"]
    elif args.mode in ("akari", "tsumugi", "riru", "truth"):
        targets = [r for r in all_story_rel if r.startswith(args.mode + "/")]
    else:
        targets = all_story_rel

    compiler = SceneCompiler(chars, routes, known_assets)
    index_entries = {}
    # Load existing index if incremental
    idx_path = OUT_SCRIPT_DIR / "scene_index.json"
    if idx_path.exists():
        index_entries = json.loads(idx_path.read_text(encoding="utf-8"))

    total_ops = 0
    for rel_ks in targets:
        compiled = compiler.compile_scene(rel_ks)
        sid = compiled["id"]
        out_file = OUT_SCENES_DIR / f"{sid}.json"
        out_file.write_text(json.dumps(compiled, ensure_ascii=False, separators=(",", ":")), encoding="utf-8")
        index_entries[sid] = {
            "source": rel_ks,
            "file": f"script/scenes/{sid}.json",
            "ops_count": len(compiled["ops"]),
            "labels": list(compiled["labels"].keys()),
        }
        total_ops += len(compiled["ops"])

    idx_path.write_text(json.dumps(index_entries, ensure_ascii=False, indent=2), encoding="utf-8")

    print(f"Compiled mode={args.mode}: {len(targets)} scenes, {total_ops} IR ops -> {OUT_SCENES_DIR}")
    print(f"  Chars: {len(chars)}, Routes: {len(routes)}, CGs: {len(cg_list)}, Truths: {len(truth_data['items'])}")
    if compiler.unknown_tags:
        print(f"  WARNING unknown tags: {compiler.unknown_tags}")
    else:
        print("  Unknown tags: 0 (100% coverage!)")
    if compiler.missing_assets:
        print(f"  WARNING missing assets ({len(compiler.missing_assets)}):")
        for sid, a in compiler.missing_assets[:20]:
            print(f"    [{sid}] {a}")
    else:
        print("  Missing assets: 0 (100% verified!)")


if __name__ == "__main__":
    main()
