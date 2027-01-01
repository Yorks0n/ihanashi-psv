#!/usr/bin/env python3
"""
Per-chapter automated Vita3K test runner for Ihanashi PSV (IHAN00001).
Runs scenes in configurable batches through the installed Vita3K app,
verifies scene loading and logs, converts screenshots to PNG, checks for
unexpected black frames, builds a visual contact sheet per chapter, and
emits report.json + REPORT.md.

NOTE: Never modifies build_assets or installed game scripts; cleans up
ux0/data/IHAN00001/autotest.txt on exit (including Ctrl+C).
"""

import argparse
import datetime
import fcntl
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path
from PIL import Image, ImageDraw, ImageStat

TESTS_DIR = Path(__file__).resolve().parent
PROJECT_DIR = TESTS_DIR.parent
CHAPTERS_FILE = TESTS_DIR / "chapters.json"
RUNS_DIR = TESTS_DIR / "runs"
LOCK_FILE = TESTS_DIR / ".vita3k.lock"

DEFAULT_VITA3K_BIN = Path("/Applications/Vita3K.app/Contents/MacOS/Vita3K")
DEFAULT_UX0 = Path.home() / "Library/Application Support/Vita3K/Vita3K/fs/ux0"
TITLE_ID = "IHAN00001"

ENGINE_ERR_RE = re.compile(
    r"(\[(?:Asset|Audio|Text|VM|Video)\].*(?:failed|error|not found|warning)|"
    r"\|C\||CRITICAL|SIGSEGV|Segmentation fault|Abort trap)",
    re.IGNORECASE,
)
SCENE_OPEN_RE = re.compile(
    r"(?:app0:/assets/script/scenes/([A-Za-z0-9_]+)\.json|"
    r"\[VM\] Loaded scene: ([A-Za-z0-9_]+)|"
    r"shot_\d+_([A-Za-z0-9_]+)\.bmp)"
)


def chunk_list(items: list[str], size: int) -> list[list[str]]:
    return [items[i : i + size] for i in range(0, len(items), size)]


def analyze_image(png_path: Path) -> dict:
    with Image.open(png_path) as im:
        gray = im.convert("L")
        st = ImageStat.Stat(gray)
        mean_luma = st.mean[0]
        std_luma = st.stddev[0]
        return {
            "width": im.width,
            "height": im.height,
            "mean_luma": round(mean_luma, 2),
            "std_luma": round(std_luma, 2),
            "suspect_black": (mean_luma < 4.0 and std_luma < 2.0),
        }


def build_contact_sheet(shot_records: list[dict], out_path: Path, cols: int = 4):
    valid = [r for r in shot_records if r.get("png") and Path(r["png"]).exists()]
    if not valid:
        return
    tw, th = 240, 136
    label_h = 22
    pad = 8
    rows = (len(valid) + cols - 1) // cols
    sheet_w = pad + cols * (tw + pad)
    sheet_h = pad + rows * (th + label_h + pad)
    sheet = Image.new("RGB", (sheet_w, sheet_h), (18, 22, 30))
    draw = ImageDraw.Draw(sheet)

    for idx, rec in enumerate(valid):
        r = idx // cols
        c = idx % cols
        x = pad + c * (tw + pad)
        y = pad + r * (th + label_h + pad)
        try:
            with Image.open(rec["png"]) as im:
                thumb = im.convert("RGB").resize((tw, th), Image.Resampling.LANCZOS)
                sheet.paste(thumb, (x, y))
        except Exception:
            pass
        color = (255, 190, 90) if rec.get("suspect_black") else (220, 235, 255)
        draw.text((x + 4, y + th + 4), rec.get("label", ""), fill=color)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(out_path, format="PNG", optimize=True)


def run_batch(
    vita3k_bin: Path,
    ux0_dir: Path,
    chapter_key: str,
    batch_idx: int,
    scenes: list[str],
    batch_dir: Path,
    timeout_sec: int,
) -> dict:
    data_dir = ux0_dir / "data" / TITLE_ID
    data_dir.mkdir(parents=True, exist_ok=True)
    autotest_file = data_dir / "autotest.txt"

    # Clean stale screenshots from previous runs
    for old_bmp in data_dir.glob("shot_*.bmp"):
        old_bmp.unlink(missing_ok=True)

    batch_dir.mkdir(parents=True, exist_ok=True)
    shots_dir = batch_dir / "shots"
    shots_dir.mkdir(parents=True, exist_ok=True)
    log_path = batch_dir / "vita3k.log"

    # Write autotest scene queue
    autotest_file.write_text("\n".join(scenes) + "\n", encoding="utf-8")

    cmd = [str(vita3k_bin), "--frontend", "sdl", "-r", TITLE_ID]
    t0 = time.time()
    timed_out = False
    exit_code = -1

    try:
        with open(log_path, "wb") as log_f:
            proc = subprocess.Popen(cmd, stdout=log_f, stderr=subprocess.STDOUT)
            try:
                exit_code = proc.wait(timeout=timeout_sec)
            except subprocess.TimeoutExpired:
                timed_out = True
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
                exit_code = proc.returncode if proc.returncode is not None else -9
    finally:
        autotest_file.unlink(missing_ok=True)

    elapsed = round(time.time() - t0, 2)

    # Convert and archive captured screenshots
    shot_records = []
    for bmp in sorted(data_dir.glob("shot_*.bmp")):
        out_png = shots_dir / f"{bmp.stem}.png"
        try:
            with Image.open(bmp) as im:
                im.save(out_png, format="PNG")
            stats = analyze_image(out_png)
            shot_records.append({
                "label": bmp.stem,
                "png": str(out_png),
                **stats,
            })
        except Exception as e:
            shot_records.append({"label": bmp.stem, "error": str(e)})
        finally:
            bmp.unlink(missing_ok=True)

    # Parse Vita3K log
    log_text = log_path.read_text(encoding="utf-8", errors="replace") if log_path.exists() else ""
    opened_scenes = sorted({m[0] or m[1] or m[2] for m in SCENE_OPEN_RE.findall(log_text)})
    missing_opens = [s for s in scenes if s not in opened_scenes]
    engine_errors = []
    for line in log_text.splitlines():
        if ENGINE_ERR_RE.search(line):
            # Ignore Vita3K's harmless Discord RPC & MoltenVK feature lines
            if "Discord Rich Presence" in line or "mvk-warn" in line:
                continue
            engine_errors.append(line.strip())

    passed = (not timed_out) and (exit_code == 0) and (len(missing_opens) == 0) and (len(engine_errors) == 0)
    result = {
        "chapter": chapter_key,
        "batch": batch_idx,
        "scenes": scenes,
        "passed": passed,
        "timed_out": timed_out,
        "exit_code": exit_code,
        "elapsed_sec": elapsed,
        "opened_scenes": opened_scenes,
        "missing_scene_opens": missing_opens,
        "engine_errors": engine_errors[:30],
        "shots": shot_records,
        "log_path": str(log_path),
    }
    (batch_dir / "batch_result.json").write_text(
        json.dumps(result, ensure_ascii=False, indent=2), encoding="utf-8"
    )
    return result


def write_markdown_report(run_dir: Path, summary: dict):
    lines = [
        f"# Ihanashi PSV Vita3K 逐章节测试报告",
        "",
        f"- 运行时间: `{summary['timestamp']}`",
        f"- 总章节数: `{len(summary['chapters'])}`",
        f"- 总场景数: `{summary['total_scenes']}`",
        f"- 通过批次: `{summary['passed_batches']} / {summary['total_batches']}`",
        f"- 总耗时: `{summary['total_elapsed_sec']}s`",
        f"- 总体状态: **{'PASS' if summary['all_passed'] else 'FAIL'}**",
        "",
        "## 各章节汇总",
        "",
        "| 章节 | 场景数 | 批次数 | 通过率 | 未加载场景 | 引擎错误 | 耗时(s) | 拼图 |",
        "| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :--- |",
    ]
    for ck, cdata in summary["chapters"].items():
        cs_rel = cdata.get("contact_sheet_rel", "")
        cs_md = f"[contact_sheet.png]({cs_rel})" if cs_rel else "-"
        lines.append(
            f"| `{ck}` ({cdata['title']}) | {cdata['scene_count']} | {cdata['batch_count']} | "
            f"{cdata['passed_batches']}/{cdata['batch_count']} | {len(cdata['missing_scene_opens'])} | "
            f"{cdata['error_count']} | {cdata['elapsed_sec']} | {cs_md} |"
        )

    # List any failures or suspect black frames
    issues = []
    for ck, cdata in summary["chapters"].items():
        for b in cdata["batches"]:
            if not b["passed"]:
                issues.append(
                    f"- **{ck} batch_{b['batch']:02d}**: exit={b['exit_code']}, timeout={b['timed_out']}, "
                    f"missing={b['missing_scene_opens']}, errors={len(b['engine_errors'])} (`{b['log_path']}`)"
                )
    if issues:
        lines += ["", "## 异常批次详情", ""] + issues

    (run_dir / "REPORT.md").write_text("\n".join(lines) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description="Per-chapter Vita3K test runner for Ihanashi PSV")
    parser.add_argument(
        "--chapter",
        default="all",
        help="Chapter key from chapters.json (01_prologue, 02_akari, 03_tsumugi, 04_riru, 05_truth_extra, or 'all')",
    )
    parser.add_argument("--batch-size", type=int, default=8, help="Scenes per Vita3K launch (default: 8)")
    parser.add_argument("--timeout", type=int, default=120, help="Timeout in seconds per batch (default: 120)")
    parser.add_argument("--vita3k", type=Path, default=DEFAULT_VITA3K_BIN, help="Path to Vita3K binary")
    parser.add_argument("--ux0", type=Path, default=DEFAULT_UX0, help="Path to Vita3K fs/ux0 directory")
    parser.add_argument("--run-name", default="", help="Optional run folder name under tests/runs/")
    parser.add_argument("--dry-run", action="store_true", help="Print test plan without launching Vita3K")
    args = parser.parse_args()

    chapters_db = json.loads(CHAPTERS_FILE.read_text(encoding="utf-8"))
    if args.chapter == "all":
        selected_keys = list(chapters_db.keys())
    else:
        selected_keys = [c.strip() for c in args.chapter.split(",") if c.strip()]
        for k in selected_keys:
            if k not in chapters_db:
                print(f"ERROR: Unknown chapter '{k}'. Available: {list(chapters_db.keys())}", file=sys.stderr)
                sys.exit(2)

    if args.dry_run:
        print("=== DRY RUN TEST PLAN ===")
        total_sc = 0
        total_bt = 0
        for k in selected_keys:
            sc = chapters_db[k]["scenes"]
            bts = chunk_list(sc, args.batch_size)
            total_sc += len(sc)
            total_bt += len(bts)
            print(f"  {k} ({chapters_db[k]['title']}): {len(sc)} scenes in {len(bts)} batches")
            for i, b in enumerate(bts, 1):
                print(f"    batch_{i:02d}: {', '.join(b)}")
        print(f"Total: {total_sc} scenes, {total_bt} Vita3K launches (est. ~{total_sc * 2.8:.0f}s)")
        return

    if not args.vita3k.exists():
        print(f"ERROR: Vita3K binary not found at {args.vita3k}", file=sys.stderr)
        sys.exit(1)
    if not (args.ux0 / "app" / TITLE_ID / "eboot.bin").exists():
        print(f"ERROR: {TITLE_ID} is not installed in {args.ux0 / 'app' / TITLE_ID}", file=sys.stderr)
        sys.exit(1)

    # Acquire exclusive lock so concurrent runs cannot clobber autotest.txt
    LOCK_FILE.parent.mkdir(parents=True, exist_ok=True)
    lock_fd = open(LOCK_FILE, "w")
    try:
        fcntl.flock(lock_fd.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        print("ERROR: Another Vita3K test runner instance is already running.", file=sys.stderr)
        sys.exit(1)

    ts = args.run_name or datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    run_dir = RUNS_DIR / ts
    run_dir.mkdir(parents=True, exist_ok=True)

    summary = {
        "timestamp": ts,
        "title_id": TITLE_ID,
        "batch_size": args.batch_size,
        "timeout_sec": args.timeout,
        "total_scenes": 0,
        "total_batches": 0,
        "passed_batches": 0,
        "total_elapsed_sec": 0.0,
        "all_passed": True,
        "chapters": {},
    }

    t_all = time.time()
    try:
        for ck in selected_keys:
            cinfo = chapters_db[ck]
            scenes = cinfo["scenes"]
            batches = chunk_list(scenes, args.batch_size)
            cdir = run_dir / ck
            cdir.mkdir(parents=True, exist_ok=True)
            print(f"\n================ [{ck}] {cinfo['title']} ({len(scenes)} scenes, {len(batches)} batches) ================")

            ch_batches = []
            ch_shots = []
            ch_missing = []
            ch_errors = 0
            ch_passed = 0
            t_ch = time.time()

            for bi, bscenes in enumerate(batches, 1):
                bdir = cdir / f"batch_{bi:02d}"
                print(f"  -> batch_{bi:02d}/{len(batches):02d} ({len(bscenes)} scenes: {bscenes[0]}..{bscenes[-1]}) ... ", end="", flush=True)
                res = run_batch(args.vita3k, args.ux0, ck, bi, bscenes, bdir, args.timeout)
                ch_batches.append(res)
                ch_shots.extend(res["shots"])
                ch_missing.extend(res["missing_scene_opens"])
                ch_errors += len(res["engine_errors"])
                if res["passed"]:
                    ch_passed += 1
                    print(f"PASS ({res['elapsed_sec']}s, {len(res['shots'])} shots)")
                else:
                    summary["all_passed"] = False
                    print(
                        f"FAIL ({res['elapsed_sec']}s, exit={res['exit_code']}, "
                        f"timeout={res['timed_out']}, missing={len(res['missing_scene_opens'])}, errs={len(res['engine_errors'])})"
                    )

            cs_path = cdir / "contact_sheet.png"
            build_contact_sheet(ch_shots, cs_path)
            ch_elapsed = round(time.time() - t_ch, 2)

            summary["chapters"][ck] = {
                "title": cinfo["title"],
                "scene_count": len(scenes),
                "batch_count": len(batches),
                "passed_batches": ch_passed,
                "elapsed_sec": ch_elapsed,
                "missing_scene_opens": ch_missing,
                "error_count": ch_errors,
                "contact_sheet_rel": f"{ck}/contact_sheet.png" if cs_path.exists() else "",
                "batches": ch_batches,
            }
            summary["total_scenes"] += len(scenes)
            summary["total_batches"] += len(batches)
            summary["passed_batches"] += ch_passed
    finally:
        summary["total_elapsed_sec"] = round(time.time() - t_all, 2)
        (run_dir / "report.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
        write_markdown_report(run_dir, summary)
        fcntl.flock(lock_fd.fileno(), fcntl.LOCK_UN)
        lock_fd.close()

    print(f"\n================ TEST COMPLETE ================")
    print(f"  Report: {run_dir / 'REPORT.md'}")
    print(f"  Result: {'ALL PASS' if summary['all_passed'] else 'HAS FAILURES'} ({summary['passed_batches']}/{summary['total_batches']} batches)")
    sys.exit(0 if summary["all_passed"] else 1)


if __name__ == "__main__":
    main()
