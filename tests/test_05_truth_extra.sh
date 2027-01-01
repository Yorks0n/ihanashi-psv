#!/usr/bin/env bash
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
exec python3 "$DIR/run_vita3k_chapters.py" --chapter 05_truth_extra "$@"
