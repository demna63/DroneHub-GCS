#!/usr/bin/env bash
# Fails if the tree contains iCloud/Finder conflict copies ("name 2.ext").
# Usage: tools/check-conflict-copies.sh [dir ...]   (default: tracked + untracked, non-ignored files)
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
# No mapfile: macOS ships bash 3.2
hits="$(git ls-files --cached --others --exclude-standard -- "${@:-.}" | grep -E ' [0-9]+(\.[^/]+)?$' || true)"
if [[ -n "$hits" ]]; then
    printf '%s\n' "$hits" | sed 's/^/Conflict copy: /' >&2
    exit 1
fi
echo "No conflict copies"
