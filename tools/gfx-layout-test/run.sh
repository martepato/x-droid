#!/bin/sh
# Check kernel/gfx/xdroid-gfx-layout.c against the lab's golden init layout.
set -e
cd "$(dirname "$0")/../.."
python3 scripts/host/gpu-lab.py golden .cache/gfx-golden >/dev/null
cc -std=c99 -Wall -Wextra -Werror -o .cache/gfx-layout-test tools/gfx-layout-test/test.c kernel/gfx/xdroid-gfx-layout.c
.cache/gfx-layout-test .cache/gfx-golden
