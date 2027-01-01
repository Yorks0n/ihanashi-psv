#!/usr/bin/env python3
"""
Step 7: Pack thousands of loose assets under build_assets/ into a single
uncompressed indexed archive (assets.pak) for ultra-fast PS Vita VitaShell
installation and faster runtime I/O.

Keeps only the 3 streaming-friendly large files loose alongside assets.pak:
  - font/game.ttc        (FreeType random-access font file)
  - video/*.mp4          (PSV SceAvPlayer direct hardware-decoded MP4 files)

Also supports repacking an existing build_full (eboot.bin + param.sfo + sce_sys)
into a ZIP_STORED (0-compression) .vpk so VitaShell skips pointless Deflate
decompression of already-compressed OGG/JPG/PNG/MP4 data.
"""

import argparse
import os
import shutil
import struct
import time
import zipfile
from pathlib import Path

PROJECT_DIR = Path(__file__).resolve().parent.parent
BUILD_ASSETS = PROJECT_DIR / "build_assets"
PAK_STAGE = PROJECT_DIR / "work/pak_stage"

MAGIC = b"IHPK"
VERSION = 1
ALIGN = 4

# Files kept outside assets.pak (total: 3 files)
LOOSE_KEEP_REL = {
    "font/game.ttc",
}


def should_keep_loose(rel: str) -> bool:
    if rel in LOOSE_KEEP_REL:
        return True
    if rel.startswith("video/") and rel.endswith(".mp4"):
        return True
    return False


def build_pak(src_dir: Path, stage_dir: Path) -> dict:
    t0 = time.time()
    if stage_dir.exists():
        shutil.rmtree(stage_dir)
    stage_dir.mkdir(parents=True, exist_ok=True)

    pak_items: list[tuple[str, Path]] = []
    loose_items: list[tuple[str, Path]] = []

    for p in sorted(src_dir.rglob("*")):
        if not p.is_file():
            continue
        rel = p.relative_to(src_dir).as_posix()
        if rel.endswith(".DS_Store"):
            continue
        if should_keep_loose(rel):
            loose_items.append((rel, p))
        else:
            pak_items.append((rel, p))

    # Pre-compute index layout:
    # Header: magic(4) + version(4) + count(4) + index_size(4) = 16 bytes
    # Entry:  path_len(2) + path_bytes + offset(8) + size(8)
    index_entries_meta = []
    index_size = 0
    for rel, p in pak_items:
        pb = rel.encode("utf-8")
        sz = p.stat().st_size
        index_entries_meta.append((pb, p, sz))
        index_size += 2 + len(pb) + 16

    header_size = 16
    data_start = header_size + index_size
    if data_start % ALIGN != 0:
        data_start += ALIGN - (data_start % ALIGN)

    cur_off = data_start
    offsets = []
    for pb, p, sz in index_entries_meta:
        offsets.append(cur_off)
        cur_off += sz
        rem = cur_off % ALIGN
        if rem != 0:
            cur_off += ALIGN - rem

    pak_path = stage_dir / "assets.pak"
    with open(pak_path, "wb") as out:
        out.write(struct.pack("<4sIII", MAGIC, VERSION, len(index_entries_meta), index_size))
        for (pb, _p, sz), off in zip(index_entries_meta, offsets):
            out.write(struct.pack("<H", len(pb)))
            out.write(pb)
            out.write(struct.pack("<QQ", off, sz))
        # Pad up to data_start
        pad_len = data_start - out.tell()
        if pad_len > 0:
            out.write(b"\x00" * pad_len)
        # Stream all files sequentially
        for (_pb, p, sz), off in zip(index_entries_meta, offsets):
            assert out.tell() == off
            with open(p, "rb") as inp:
                shutil.copyfileobj(inp, out, length=1024 * 1024)
            rem = out.tell() % ALIGN
            if rem != 0:
                out.write(b"\x00" * (ALIGN - rem))

    # Link/copy the 3 loose files (font + 2 MP4 videos)
    for rel, p in loose_items:
        dst = stage_dir / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        try:
            os.link(p, dst)
        except OSError:
            shutil.copy2(p, dst)

    pak_mb = pak_path.stat().st_size / (1024 * 1024)
    loose_mb = sum(p.stat().st_size for _, p in loose_items) / (1024 * 1024)
    print(f"Built {pak_path} in {time.time() - t0:.2f}s")
    print(f"  Packed inside assets.pak: {len(pak_items)} files ({pak_mb:.2f} MB)")
    print(f"  Kept loose alongside pak: {len(loose_items)} files ({loose_mb:.2f} MB)")
    for rel, _ in loose_items:
        print(f"    - {rel}")
    return {
        "pak_files": len(pak_items),
        "loose_files": len(loose_items),
        "pak_bytes": pak_path.stat().st_size,
    }


def pack_stored_vpk(build_dir: Path, stage_dir: Path | None, out_vpk: Path, include_assets: bool = True):
    """Create a standard PS Vita VPK using ZIP_STORED (no Deflate overhead on VitaShell).
    When include_assets=False, creates a slim ~3MB engine-only VPK suitable for GitHub Releases
    (expects external data pack in ux0:data/IHAN00001/assets/).
    """
    t0 = time.time()
    eboot = build_dir / "eboot.bin"
    sfo = build_dir / "param.sfo"
    if not sfo.exists():
        # vita_create_vpk stores param.sfo inside build_dir/ihanashi_psv.vpk_param.sfo
        cands = list(build_dir.glob("*param.sfo"))
        if cands:
            sfo = cands[0]
    sce_sys = PROJECT_DIR / "engine/sce_sys"

    for req in (eboot, sfo):
        if not req.exists():
            raise FileNotFoundError(f"Required build output missing: {req}")

    file_pairs: list[tuple[Path, str]] = [
        (eboot, "eboot.bin"),
        (sfo, "sce_sys/param.sfo"),
    ]
    for rel_sys in (
        "icon0.png",
        "pic0.png",
        "livearea/contents/bg.png",
        "livearea/contents/startup.png",
        "livearea/contents/template.xml",
    ):
        p = sce_sys / rel_sys
        if p.exists():
            file_pairs.append((p, f"sce_sys/{rel_sys}"))

    if include_assets and stage_dir is not None and stage_dir.exists():
        for p in sorted(stage_dir.rglob("*")):
            if p.is_file():
                arc = "assets/" + p.relative_to(stage_dir).as_posix()
                file_pairs.append((p, arc))

    out_vpk.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out_vpk, "w", compression=zipfile.ZIP_STORED) as zf:
        for src, arc in file_pairs:
            zf.write(src, arcname=arc)

    vpk_mb = out_vpk.stat().st_size / (1024 * 1024)
    kind = "all-in-one VPK" if include_assets else "slim engine-only VPK"
    print(f"Packed ZIP_STORED {kind}: {out_vpk} ({vpk_mb:.2f} MB, {len(file_pairs)} total files, {time.time() - t0:.2f}s)")


def pack_data_zip(stage_dir: Path, out_zip: Path):
    """Pack external data files (assets.pak + font + mp4s) as ZIP_STORED with root 'assets/'
    so extracting into ux0:data/IHAN00001/ places everything at ux0:data/IHAN00001/assets/.
    """
    t0 = time.time()
    file_pairs: list[tuple[Path, str]] = []
    for p in sorted(stage_dir.rglob("*")):
        if p.is_file():
            arc = "assets/" + p.relative_to(stage_dir).as_posix()
            file_pairs.append((p, arc))
    out_zip.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_STORED) as zf:
        for src, arc in file_pairs:
            zf.write(src, arcname=arc)
    mb = out_zip.stat().st_size / (1024 * 1024)
    print(f"Packed external data pack: {out_zip} ({mb:.2f} MB, {len(file_pairs)} files, {time.time() - t0:.2f}s)")


def main():
    parser = argparse.ArgumentParser(description="Pack build_assets into assets.pak and optional bundled/slim VPKs")
    parser.add_argument("--src", type=Path, default=BUILD_ASSETS, help="Source processed assets directory")
    parser.add_argument("--stage", type=Path, default=PAK_STAGE, help="Output staged pak directory")
    parser.add_argument("--skip-pak", action="store_true", help="Skip rebuilding assets.pak (use existing stage)")
    parser.add_argument("--build-vpk", action="store_true", help="Pack all-in-one bundled VPK (engine + assets)")
    parser.add_argument("--slim-vpk", action="store_true", help="Pack slim engine-only VPK (~3MB, for GitHub Releases)")
    parser.add_argument("--data-zip", action="store_true", help="Pack external data ZIP (extract to ux0:data/IHAN00001/)")
    parser.add_argument("--build-dir", type=Path, default=PROJECT_DIR / "build_full", help="CMake build dir with eboot.bin")
    parser.add_argument("--out-vpk", type=Path, default=PROJECT_DIR / "build_full/ihanashi_psv.vpk", help="Output bundled VPK path")
    parser.add_argument("--out-slim-vpk", type=Path, default=PROJECT_DIR / "build_full/ihanashi_psv_engine.vpk", help="Output slim engine VPK path")
    parser.add_argument("--out-data-zip", type=Path, default=PROJECT_DIR / "build_full/ihanashi_psv_data.zip", help="Output external data ZIP path")
    args = parser.parse_args()

    if not args.skip_pak:
        build_pak(args.src, args.stage)
    if args.slim_vpk:
        pack_stored_vpk(args.build_dir, None, args.out_slim_vpk, include_assets=False)
    if args.data_zip:
        pack_data_zip(args.stage, args.out_data_zip)
    if args.build_vpk:
        pack_stored_vpk(args.build_dir, args.stage, args.out_vpk, include_assets=True)


if __name__ == "__main__":
    main()
