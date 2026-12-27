#!/usr/bin/env bash
# Verifies custom/patches/*.patch against a PRISTINE QGC checkout (throwaway — it is modified):
#   1. every patch applies cleanly, in glob order (same as configure-time apply-qgc-patches.sh)
#   2. a second run is a no-op (every patch reports "already applied") — idempotency
# Usage: tools/check-patches.sh <pristine-qgc-dir>
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
QGC="${1:?usage: check-patches.sh <pristine-qgc-dir>}"
APPLY="$ROOT/tools/apply-qgc-patches.sh"

if git -C "$QGC" rev-parse --git-dir >/dev/null 2>&1 && [ -n "$(git -C "$QGC" status --porcelain -- src test)" ]; then
  echo "check-patches: $QGC src or test is not pristine (git status shows changes)" >&2
  exit 1
fi

echo "== pass 1: apply"
bash "$APPLY" "$QGC"

echo "== pass 2: idempotency"
out="$(bash "$APPLY" "$QGC")"
echo "$out"
if grep -q '^Applied ' <<<"$out"; then
  echo "check-patches: a patch applied twice (not idempotent)" >&2
  exit 1
fi
n_patches=$(find "$ROOT/custom/patches" -maxdepth 1 -name '*.patch' | wc -l)
n_skipped=$(grep -c 'already applied' <<<"$out" || true)
if [ "$n_patches" -ne "$n_skipped" ]; then
  echo "check-patches: expected $n_patches 'already applied', got $n_skipped" >&2
  exit 1
fi
echo "check-patches: OK ($n_patches patches)"
