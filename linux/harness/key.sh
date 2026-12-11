#!/bin/bash
# Usage: key.sh NAME <wtype args>  (throwaway Shift first: wtype drops the first key after installing its keymap)
H=$(cd "$(dirname "$0")" && pwd); R=${MORI_HARNESS_RUN:-$(cd "$H/../.." && pwd)/ungoogled-chromium-linux/harness-run}
source "$H/instance.sh" || exit 1
shift; wtype -k Shift_L "$@"
