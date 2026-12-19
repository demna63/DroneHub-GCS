#!/usr/bin/env bash
# Fails if the tree contains iCloud/Finder conflict copies ("name 2.ext").
# Usage: tools/check-conflict-copies.sh [dir ...]   (default: tracked + untracked, non-ignored files)
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
mapfile -t hits < <(git ls-files --cached --others --exclude-standard -- "${@:-.}" \
    | grep -E ' [0-9]+(\.[^/]+)?$' || true)
if ((${#hits[@]})); then
    printf 'Conflict copy: %s\n' "${hits[@]}" >&2
    exit 1
fi
echo "No conflict copies"
