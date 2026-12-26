#!/usr/bin/env bash
set -euo pipefail
REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_ID="$(git -C "$REPO_ROOT" describe --always --dirty 2>/dev/null || echo unknown)"
exec docker run --rm \
  -e "BUILD_ID=$BUILD_ID" \
  -v "$REPO_ROOT:/work" \
  -w /work \
  -e "PATH=/opt/wonderful/toolchain/gcc-arm-none-eabi/bin:/opt/wonderful/thirdparty/blocksds/core/tools/ndstool:/opt/wonderful/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin" \
  skylyrac/blocksds:slim-latest \
  "$@"
