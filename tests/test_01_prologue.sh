#!/usr/bin/env bash
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
exec python3 "$DIR/run_vita3k_chapters.py" --chapter 01_prologue "$@"
