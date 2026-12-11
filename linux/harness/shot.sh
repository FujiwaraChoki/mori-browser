#!/bin/bash
H=$(cd "$(dirname "$0")" && pwd); R=${MORI_HARNESS_RUN:-$(cd "$H/../.." && pwd)/ungoogled-chromium-linux/harness-run}
source "$H/instance.sh" || exit 1
grim -o HEADLESS-1 "${2:-$HL/shot.png}"
