#!/usr/bin/env bash
# tools/scripts/fetch_freertos.sh
#
# Fetches the FreeRTOS kernel (POSIX simulator port included) into
# labs/02-rtos/FreeRTOS/FreeRTOS-Kernel. Not vendored into this repo (see
# labs/02-rtos/.gitignore) so the repository stays small; re-run this any
# time after a fresh clone, or let `make` in labs/02-rtos/ call it for you.
#
# Pinned to a release tag (FREERTOS_REF, default V11.3.0) so an upstream change
# cannot alter the build without a change in this repository. Until Session 14
# this script cloned the default branch and the CI's FREERTOS_REF was never
# read; the capstone application is the first CI user of the kernel.
set -euo pipefail

REF="${FREERTOS_REF:-V11.3.0}"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
DEST="$REPO_ROOT/labs/02-rtos/FreeRTOS/FreeRTOS-Kernel"

if [ -d "$DEST/.git" ]; then
    have="$(git -C "$DEST" describe --tags --exact-match 2>/dev/null || echo unknown)"
    if [ "$have" != "$REF" ]; then
        echo "WARNING: FreeRTOS-Kernel at $DEST is $have, not the pinned $REF" >&2
    fi
    echo "FreeRTOS-Kernel already present at $DEST ($have)"
    exit 0
fi

mkdir -p "$(dirname "$DEST")"
echo "Cloning FreeRTOS-Kernel $REF (shallow) into $DEST ..."
git clone --quiet --depth 1 --branch "$REF" https://github.com/FreeRTOS/FreeRTOS-Kernel.git "$DEST"
echo "Done."
