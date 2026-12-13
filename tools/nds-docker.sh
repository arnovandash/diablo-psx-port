#!/usr/bin/env bash
set -euo pipefail
REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
exec docker run --rm \
  -v "$REPO_ROOT:/work" \
  -w /work \
  -e "PATH=/opt/wonderful/toolchain/gcc-arm-none-eabi/bin:/opt/wonderful/thirdparty/blocksds/core/tools/ndstool:/opt/wonderful/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin" \
  skylyrac/blocksds:slim-latest \
  "$@"
