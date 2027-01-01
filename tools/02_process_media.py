#!/usr/bin/env python3
"""
Step 2: High-fidelity PSV media asset pipeline.
- Resizes images to PSV 960x544 baseline (0.75x scale, enforcing max texture dim <= 2048).
- Automatically scans all 175 active .ks files to pre-bake static filter variants
  (blur, grayscale, sepia, invert) so PSV needs zero runtime blur shaders.
- Transcodes BGM/SE/Voice to unified 44.1kHz OGG Vorbis with pure ASCII names.
- Transcodes MP4 videos to PSV SceAvPlayer-compatible 960x544 H.264 Main L3.1 + AAC 48kHz,
  and extracts VFXS12_LIGHT.webm into lightweight additive frames.
- Writes build_assets/media_meta.json (logical sizes, scale ratios, filter variants).
"""

import concurrent.futures
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path
from PIL import Image, ImageEnhance, ImageFilter, ImageOps

PROJECT_DIR = Path(__file__).resolve().parent.parent
RAW_DIR = PROJECT_DIR / "work/raw"
MANIFEST_PATH = PROJECT_DIR / "work/asset_manifest.json"
OUT_DIR = PROJECT_DIR / "build_assets"

SCALE = 0.75
PSV_W, PSV_H = 960, 544
MAX_TEX = 2048
WORKERS = max(4, min(12, os.cpu_count() or 8))


def parse_tag_attrs(s: str) -> dict:
    attrs = {}
    for m in re.finditer(r'([a-zA-Z0-9_]+)\s*=\s*(?:"([^"]*)"|\'([^\']*)\'|([^\s\]]+))', s):
        k = m.group(1).lower()
        v = m.group(2) if m.group(2) is not None else (m.group(3) if m.group(3) is not None else m.group(4))
        attrs[k] = v
    return attrs


def canonical_filter_key(attrs: dict) -> str:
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


def scan_needed_filters(manifest: dict) -> dict[str, set[str]]:
    """Scan all active .ks files and return {bg_rel: set(filter_keys)}."""
    needed: dict[str, set[str]] = {}
    bg_dir = RAW_DIR / "data/bgimage"

    for sc in manifest["scenarios"]:
        p = RAW_DIR / sc["raw_path"]
        txt = p.read_text(encoding="utf-8", errors="replace")
        last_bg = None
        for line in txt.splitlines():
            s = line.strip()
            if not s or s.startswith(";"):
                continue
            # Track background changes
            m_bg = re.search(r'(?:^@|\[)(?:bg_|bg|bmw|bmb)\b([^\]]*)', s)
            if m_bg:
                attrs = parse_tag_attrs(m_bg.group(1))
                st = attrs.get("storage")
                if st and not st.startswith("&") and not st.startswith("%"):
                    last_bg = st
            elif re.search(r'(?:^@|\[)black\b', s):
                last_bg = "black.jpg"
            elif re.search(r'(?:^@|\[)white\b', s):
                last_bg = "white.jpg"

            m_flt = re.search(r'(?:^@|\[)filter\b([^\]]*)', s)
            if m_flt:
                attrs = parse_tag_attrs(m_flt.group(1))
                fk = canonical_filter_key(attrs)
                if fk and last_bg and (bg_dir / last_bg).exists():
                    needed.setdefault(last_bg, set()).add(fk)

    # Also pre-bake common grayscale/blur fallbacks for scenes where filter precedes bg or crosses files
    # Scan cross-file cases: if a file starts with @filter before any bg, or uses filter after bg
    for sc in manifest["scenarios"]:
        p = RAW_DIR / sc["raw_path"]
        txt = p.read_text(encoding="utf-8", errors="replace")
        active_fk = None
        for line in txt.splitlines():
            s = line.strip()
            if not s or s.startswith(";"):
                continue
            if re.search(r'(?:^@|\[)free_filter\b', s):
                active_fk = None
                continue
            m_flt = re.search(r'(?:^@|\[)filter\b([^\]]*)', s)
            if m_flt:
                active_fk = canonical_filter_key(parse_tag_attrs(m_flt.group(1)))
                continue
            if active_fk:
                m_bg = re.search(r'(?:^@|\[)(?:bg_|bg|bmw|bmb)\b([^\]]*)', s)
                if m_bg:
                    st = parse_tag_attrs(m_bg.group(1)).get("storage")
                    if st and (bg_dir / st).exists():
                        needed.setdefault(st, set()).add(active_fk)

    return needed


def apply_filter_pil(img: Image.Image, fk: str) -> Image.Image:
    out = img.convert("RGB")
    tokens = fk.split("_")
    for tok in tokens:
        if tok.startswith("blur"):
            rad = max(1, int(tok[4:]))
            out = out.filter(ImageFilter.GaussianBlur(radius=rad * SCALE))
        elif tok == "gray":
            out = ImageOps.grayscale(out).convert("RGB")
        elif tok == "sepia":
            gray = ImageOps.grayscale(out)
            # Standard warm sepia LUT
            r = gray.point(lambda p: min(255, int(p * 1.07 + 15)))
            g = gray.point(lambda p: min(255, int(p * 0.90 + 8)))
            b = gray.point(lambda p: min(255, int(p * 0.70)))
            out = Image.merge("RGB", (r, g, b))
        elif tok.startswith("br"):
            factor = int(tok[2:]) / 100.0
            out = ImageEnhance.Brightness(out).enhance(factor)
        elif tok == "invert":
            out = ImageOps.invert(out)
        elif tok.startswith("ct"):
            factor = int(tok[2:]) / 100.0
            out = ImageEnhance.Contrast(out).enhance(factor)
    return out


def process_image_task(item: tuple[str, dict]) -> tuple[str, dict]:
    raw_path, info = item
    cat = info["category"]
    target_rel = info["target_rel"]
    src = RAW_DIR / raw_path
    dst = OUT_DIR / target_rel
    dst.parent.mkdir(parents=True, exist_ok=True)

    ext = src.suffix.lower()
    if ext == ".gif":
        # Copy tiny gif or convert first frame
        with Image.open(src) as im:
            ow, oh = im.size
            nw, nh = max(1, int(round(ow * SCALE))), max(1, int(round(oh * SCALE)))
            if not dst.exists():
                im.convert("RGBA").resize((nw, nh), Image.Resampling.LANCZOS).save(dst)
        return target_rel, {"orig": [ow, oh], "out": [nw, nh], "size": dst.stat().st_size}

    with Image.open(src) as im:
        ow, oh = im.size
        # Determine target dimensions
        if cat == "bg" and 1260 <= ow <= 1290 and 710 <= oh <= 730:
            # Standard full-screen 1280x720 background -> exact PSV 960x544
            nw, nh = PSV_W, PSV_H
        else:
            nw = max(1, int(round(ow * SCALE)))
            nh = max(1, int(round(oh * SCALE)))
            if max(nw, nh) > MAX_TEX:
                ratio = MAX_TEX / float(max(nw, nh))
                nw = max(1, int(round(nw * ratio)))
                nh = max(1, int(round(nh * ratio)))

        if not dst.exists():
            if ext in (".jpg", ".jpeg"):
                out_im = im.convert("RGB").resize((nw, nh), Image.Resampling.LANCZOS)
                q = 85 if cat == "bg" else 88
                out_im.save(dst, format="JPEG", quality=q, optimize=True)
            else:
                out_im = im.convert("RGBA").resize((nw, nh), Image.Resampling.LANCZOS)
                out_im.save(dst, format="PNG", optimize=True)

    return target_rel, {"orig": [ow, oh], "out": [nw, nh], "size": dst.stat().st_size}


def process_audio_task(item: tuple[str, dict]) -> tuple[str, int]:
    raw_path, info = item
    cat = info["category"]
    target_rel = info["target_rel"]
    src = RAW_DIR / raw_path
    dst = OUT_DIR / target_rel
    dst.parent.mkdir(parents=True, exist_ok=True)

    if dst.exists() and dst.stat().st_size > 0:
        return target_rel, dst.stat().st_size

    if cat == "voice":
        cmd = [
            "ffmpeg", "-y", "-v", "error", "-i", str(src),
            "-vn", "-ac", "1", "-ar", "44100", "-c:a", "libvorbis", "-b:a", "64k",
            str(dst),
        ]
    elif cat == "bgm":
        cmd = [
            "ffmpeg", "-y", "-v", "error", "-i", str(src),
            "-vn", "-ac", "2", "-ar", "44100", "-c:a", "libvorbis", "-b:a", "128k",
            str(dst),
        ]
    else:  # se
        cmd = [
            "ffmpeg", "-y", "-v", "error", "-i", str(src),
            "-vn", "-ar", "44100", "-c:a", "libvorbis", "-b:a", "96k",
            str(dst),
        ]

    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"FFmpeg failed on {raw_path}: {res.stderr}")
    return target_rel, dst.stat().st_size


def process_videos(manifest: dict) -> dict:
    video_meta = {}
    for raw_path, info in manifest["assets"].items():
        if info["category"] != "video":
            continue
        src = RAW_DIR / raw_path
        target_rel = info["target_rel"]
        if raw_path.endswith(".webm"):
            # Extract lightweight frames at 15fps into video/VFXS12_LIGHT/frame_XXX.jpg
            frames_dir = OUT_DIR / target_rel
            frames_dir.mkdir(parents=True, exist_ok=True)
            existing = sorted(frames_dir.glob("frame_*.jpg"))
            if not existing:
                cmd = [
                    "ffmpeg", "-y", "-v", "error", "-i", str(src),
                    "-vf", "fps=15,scale=960:350:flags=lanczos",
                    "-q:v", "6",
                    str(frames_dir / "frame_%03d.jpg"),
                ]
                subprocess.run(cmd, check=True)
                existing = sorted(frames_dir.glob("frame_*.jpg"))
            total_sz = sum(p.stat().st_size for p in existing)
            video_meta[target_rel] = {
                "type": "frames",
                "fps": 15,
                "count": len(existing),
                "size": total_sz,
            }
        else:
            dst = OUT_DIR / target_rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            if not (dst.exists() and dst.stat().st_size > 0):
                # PSV SceAvPlayer strict compatible H.264 Main L3.1 960x544 yuv420p + AAC 48kHz
                cmd = [
                    "ffmpeg", "-y", "-v", "error", "-i", str(src),
                    "-vf", "scale=960:540:flags=lanczos,pad=960:544:0:2:black",
                    "-c:v", "libx264", "-profile:v", "main", "-level:v", "3.1",
                    "-pix_fmt", "yuv420p", "-r", "30",
                    "-b:v", "3500k", "-maxrate", "4500k", "-bufsize", "7000k",
                    "-c:a", "aac", "-b:a", "128k", "-ar", "48000", "-ac", "2",
                    "-movflags", "+faststart",
                    str(dst),
                ]
                subprocess.run(cmd, check=True)
            video_meta[target_rel] = {
                "type": "mp4",
                "resolution": [960, 544],
                "size": dst.stat().st_size,
            }
    return video_meta


def main():
    t0 = time.time()
    manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
    OUT_DIR.mkdir(parents=True, exist_ok=True)

    # 1. Images
    img_items = [
        (rp, info) for rp, info in manifest["assets"].items()
        if info["category"] in ("bg", "fg", "ui_image", "ui_system")
    ]
    print(f"[1/4] Processing {len(img_items)} images with {WORKERS} workers...")
    img_meta = {}
    img_bytes = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=WORKERS) as ex:
        for rel, meta in ex.map(process_image_task, img_items):
            img_meta[rel] = meta
            img_bytes += meta["size"]
    print(f"  Done images: {len(img_meta)} files, {img_bytes / (1024*1024):.2f} MB ({time.time()-t0:.1f}s)")

    # 2. Pre-baked filter variants
    t1 = time.time()
    needed_filters = scan_needed_filters(manifest)
    fx_map = {}
    fx_count = 0
    fx_bytes = 0
    print(f"[2/4] Pre-baking filter variants for {len(needed_filters)} backgrounds...")
    for bg_rel, fkeys in sorted(needed_filters.items()):
        base_file = OUT_DIR / "bg" / bg_rel
        if not base_file.exists():
            continue
        with Image.open(base_file) as im:
            for fk in sorted(fkeys):
                stem, ext = os.path.splitext(bg_rel)
                out_rel = f"bg_fx/{stem}__{fk}.jpg"
                dst = OUT_DIR / out_rel
                dst.parent.mkdir(parents=True, exist_ok=True)
                if not dst.exists():
                    filtered = apply_filter_pil(im, fk)
                    filtered.save(dst, format="JPEG", quality=85, optimize=True)
                fx_map.setdefault(bg_rel, {})[fk] = out_rel
                fx_count += 1
                fx_bytes += dst.stat().st_size
    print(f"  Done pre-baked filters: {fx_count} variants, {fx_bytes / (1024*1024):.2f} MB ({time.time()-t1:.1f}s)")

    # 3. Videos
    t2 = time.time()
    print("[3/4] Transcoding videos for PSV SceAvPlayer...")
    video_meta = process_videos(manifest)
    vid_bytes = sum(v["size"] for v in video_meta.values())
    print(f"  Done videos: {len(video_meta)} items, {vid_bytes / (1024*1024):.2f} MB ({time.time()-t2:.1f}s)")

    # 4. Audio (BGM, SE, Voice)
    t3 = time.time()
    aud_items = [
        (rp, info) for rp, info in manifest["assets"].items()
        if info["category"] in ("bgm", "se", "voice")
    ]
    print(f"[4/4] Transcoding {len(aud_items)} audio files to 44.1kHz OGG with {WORKERS} workers...")
    aud_bytes = {"bgm": 0, "se": 0, "voice": 0}
    done_cnt = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=WORKERS) as ex:
        futs = {ex.submit(process_audio_task, it): it[1]["category"] for it in aud_items}
        for fut in concurrent.futures.as_completed(futs):
            cat = futs[fut]
            rel, sz = fut.result()
            aud_bytes[cat] += sz
            done_cnt += 1
            if done_cnt % 1000 == 0:
                print(f"  Audio progress: {done_cnt}/{len(aud_items)} ({time.time()-t3:.1f}s)")
    print(
        f"  Done audio: bgm={aud_bytes['bgm']/(1024*1024):.2f}MB, "
        f"se={aud_bytes['se']/(1024*1024):.2f}MB, "
        f"voice={aud_bytes['voice']/(1024*1024):.2f}MB ({time.time()-t3:.1f}s)"
    )

    media_meta = {
        "psv_resolution": [PSV_W, PSV_H],
        "logical_resolution": [1280, 720],
        "scale_factor": SCALE,
        "images": img_meta,
        "filter_variants": fx_map,
        "videos": video_meta,
        "summary_bytes": {
            "images": img_bytes,
            "filters": fx_bytes,
            "videos": vid_bytes,
            "bgm": aud_bytes["bgm"],
            "se": aud_bytes["se"],
            "voice": aud_bytes["voice"],
            "total": img_bytes + fx_bytes + vid_bytes + sum(aud_bytes.values()),
        },
    }
    (OUT_DIR / "media_meta.json").write_text(json.dumps(media_meta, ensure_ascii=False, indent=2), encoding="utf-8")

    total_mb = media_meta["summary_bytes"]["total"] / (1024 * 1024)
    print(f"\nALL MEDIA PROCESSED in {time.time()-t0:.1f}s -> {OUT_DIR}")
    print(f"Total PSV asset size: {total_mb:.2f} MB (down from 1366 MB!)")


if __name__ == "__main__":
    main()
