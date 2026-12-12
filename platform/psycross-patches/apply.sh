#!/usr/bin/env bash
# Idempotently apply platform/psycross-patches/*.patch to the third_party/PsyCross submodule working tree.
# The submodule commit is never changed; run again after `git submodule update`.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SUB="$HERE/../../third_party/PsyCross"
for p in "$HERE"/*.patch; do
  [ -e "$p" ] || continue
  if git -C "$SUB" apply --reverse --check "$p" >/dev/null 2>&1; then
    echo "already applied: $(basename "$p")"
  else
    git -C "$SUB" apply "$p" && echo "applied: $(basename "$p")"
  fi
done
