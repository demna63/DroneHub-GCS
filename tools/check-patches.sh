#!/usr/bin/env bash
# Verifies custom/patches/*.patch against a PRISTINE QGC checkout (throwaway — it is modified):
#   1. every patch applies cleanly, in glob order (same as configure-time apply-qgc-patches.sh)
#   2. a second run is a no-op (every patch reports "already applied") — idempotency
#   3. a patch of which only the created files are left (git checkout does not remove them) is a conflict, not "already
#      applied", and what the script then says to do leads back to a whole tree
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

echo "== pass 3: half-applied"
git -C "$QGC" checkout -q -- src test tools
# Without the copies that patch itself makes (*.orig)
created="$(git -C "$QGC" ls-files --others --exclude-standard -- src test tools | grep -v '\.orig$' || true)"
if [ -z "$created" ]; then
  echo "check-patches: no patch creates a file any more, so pass 3 proves nothing: remove it" >&2
  exit 1
fi
if out="$(bash "$APPLY" "$QGC" 2>&1)"; then
  grep 'already applied' <<<"$out" >&2 || true
  echo "check-patches: a half-applied patch counts as applied. Left over were: $created" >&2
  exit 1
fi
grep 'CONFLICT' <<<"$out"
while IFS= read -r file; do
  if ! grep -qF "$file" <<<"$out"; then
    echo "check-patches: the conflict does not name the file that is in the way: $file" >&2
    exit 1
  fi
  rm "$QGC/$file"
done <<<"$created"
git -C "$QGC" checkout -q -- src test tools
n_applied=$(bash "$APPLY" "$QGC" | grep -c '^Applied ' || true)
if [ "$n_patches" -ne "$n_applied" ]; then
  echo "check-patches: expected $n_patches 'Applied' after the reset, got $n_applied" >&2
  exit 1
fi
echo "check-patches: OK ($n_patches patches)"
