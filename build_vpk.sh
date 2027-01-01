#!/usr/bin/env bash
# End-to-end build pipeline: Steam app.asar -> Processed PSV assets -> Native PS Vita .vpk
#
# Usage:
#   ./build_vpk.sh --asar "/path/to/イハナシの魔女/resources/app.asar" [--font "/path/to/cjk-font.ttc"] [--demo]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
ASAR_PATH="${IHANASHI_ASAR:-}"
FONT_PATH="${IHANASHI_FONT:-/System/Library/Fonts/Hiragino Sans GB.ttc}"
MODE="all"
BUILD_DIR="$ROOT/build_full"
STAGE_DIR="$ROOT/build_assets"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --asar) ASAR_PATH="$2"; shift 2 ;;
    --font) FONT_PATH="$2"; shift 2 ;;
    --demo) MODE="demo"; BUILD_DIR="$ROOT/build_demo"; STAGE_DIR="$ROOT/work/demo_assets"; shift ;;
    -h|--help)
      echo "Usage: $0 --asar /path/to/resources/app.asar [--font /path/to/font.ttf|ttc] [--demo]"
      exit 0
      ;;
    *) echo "Unknown arg: $1" >&2; exit 1 ;;
  esac
done

if [[ -z "${VITASDK:-}" ]]; then
  echo "ERROR: VITASDK environment variable is not set (e.g. export VITASDK=\$HOME/vitasdk)." >&2
  exit 1
fi
if [[ -z "$ASAR_PATH" || ! -f "$ASAR_PATH" ]]; then
  echo "ERROR: Please pass --asar /path/to/resources/app.asar (from your legal Steam copy)." >&2
  exit 1
fi
if [[ ! -f "$FONT_PATH" ]]; then
  echo "ERROR: CJK font not found at $FONT_PATH. Pass --font /path/to/your-cjk-font.ttf" >&2
  exit 1
fi

echo "==> [1/6] Extracting & cleaning app.asar..."
python3 "$ROOT/tools/01_extract_clean.py" --asar "$ASAR_PATH"

echo "==> [2/6] Processing images, pre-baking filters, and transcoding audio/video..."
python3 "$ROOT/tools/02_process_media.py"

echo "==> [3/6] Installing CJK font..."
mkdir -p "$ROOT/build_assets/font"
cp "$FONT_PATH" "$ROOT/build_assets/font/game.ttc"

echo "==> [4/6] Compiling TyranoScript scenarios (mode=$MODE)..."
python3 "$ROOT/tools/03_compile_script.py" --mode "$MODE"
if [[ "$MODE" == "all" ]]; then
  python3 "$ROOT/tools/06_verify_all.py"
else
  python3 "$ROOT/tools/05_stage_demo_assets.py"
fi

echo "==> [5/7] Generating PS Vita LiveArea assets..."
python3 "$ROOT/tools/04_make_livearea.py"

echo "==> [6/7] Packing loose assets into single assets.pak archive..."
PAK_STAGE="$ROOT/work/pak_stage_${MODE}"
python3 "$ROOT/tools/07_pack_pak.py" --src "$STAGE_DIR" --stage "$PAK_STAGE"

echo "==> [7/7] Compiling native PS Vita binary and packing ZIP_STORED VPK..."
export PATH="$VITASDK/bin:$PATH"
cmake -S "$ROOT/engine" -B "$BUILD_DIR" -G Ninja -DASSET_STAGE_DIR="$PAK_STAGE"
cmake --build "$BUILD_DIR" --target eboot.bin "${BUILD_DIR##*/}" 2>/dev/null || cmake --build "$BUILD_DIR" --target eboot.bin
# Generate param.sfo via vita-mksfoex if not yet created by CMake
if [[ ! -f "$BUILD_DIR/ihanashi_psv.vpk_param.sfo" && ! -f "$BUILD_DIR/param.sfo" ]]; then
  vita-mksfoex -s TITLE_ID=IHAN00001 -d PARENTAL_LEVEL=1 -d ATTRIBUTE2=12 -s APP_VER=01.00 "传述之魔女" "$BUILD_DIR/param.sfo"
fi
python3 "$ROOT/tools/07_pack_pak.py" \
  --src "$STAGE_DIR" \
  --stage "$PAK_STAGE" \
  --skip-pak \
  --build-dir "$BUILD_DIR" \
  --slim-vpk --out-slim-vpk "$BUILD_DIR/ihanashi_psv_engine.vpk" \
  --data-zip --out-data-zip "$BUILD_DIR/ihanashi_psv_data.zip" \
  --build-vpk --out-vpk "$BUILD_DIR/ihanashi_psv.vpk"

echo ""
echo "DONE! Outputs:"
echo "  1) Slim engine-only VPK (GitHub Releases, ~3 MB): $BUILD_DIR/ihanashi_psv_engine.vpk"
echo "  2) External data pack (extract to ux0:data/IHAN00001/): $BUILD_DIR/ihanashi_psv_data.zip"
echo "  3) All-in-one bundled VPK: $BUILD_DIR/ihanashi_psv.vpk"
