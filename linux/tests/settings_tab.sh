#!/bin/bash
# Native browser chrome needs the Wayland harness. Playwright CLI inspects
# the tab model and drives page navigation. All artifacts stay in harness-run.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
h="$root/linux/harness"
export MORI_HARNESS_RUN="${MORI_HARNESS_RUN:-$root/ungoogled-chromium-linux/harness-run}"
mkdir -p "$MORI_HARNESS_RUN"
run=$(mktemp -d "$MORI_HARNESS_RUN/settings.XXXXXXXX")
name=${run##*/}
cd "$run"
pw() { playwright-cli -s="$name" "$@"; }
cleanup() {
  pw detach >/dev/null 2>&1 || true
  "$h/kill.sh" "$name"
  "$h/stop.sh" "$name"
}
"$h/start.sh" "$name"
trap cleanup EXIT
NOEXT=1 "$h/run.sh" "$name" --remote-debugging-port=0 "$@" about:blank
for i in {1..100}; do
  [[ -s profile/DevToolsActivePort ]] && break
  sleep .1
done
pw attach --cdp="http://127.0.0.1:$(head -1 profile/DevToolsActivePort)"
key() { "$h/key.sh" "$name" "$@"; }
query() {
  # Keep one virtual keyboard map installed through the full query.
  sleep .3
  key -s 100 -M ctrl -k l -m ctrl -s 550 -d 50 "$1" -s 350 -k Return
  sleep .7
}
snapshot() {
  sleep .3
  "$h/shot.sh" "$name" "$run/$1.png"
  # Sample only the page interior, excluding sidebar animation and the cursor.
  magick "$1.png" -crop 940x680+340+100 +repage -format '%#' info:
}
settings() {
  local tabs
  for i in {1..20}; do
    tabs=$(pw tab-list)
    [[ "$tabs" == *'[Mori Settings](chrome://mori-settings/)'* ]] && break
    sleep .15
  done
  [[ $(grep -Fc '[Mori Settings](chrome://mori-settings/)' <<<"$tabs") == 1 ]]
  grep -Fq '(about:blank)' <<<"$tabs"
}
for i in {1..30}; do
  blank=$(snapshot original)
  [[ $(magick original.png -format '%k' info:) -gt 8 ]] && break
done
[[ $(magick original.png -format '%k' info:) -gt 8 ]]
query settings
settings
page=$(snapshot settings)
[[ "$page" != "$blank" ]]
pw tab-select 0
[[ $(snapshot switched) == "$blank" ]]
query settings
settings
[[ $(snapshot reused) == "$page" ]]
key -k Escape
settings
[[ $(snapshot escape) == "$page" ]]
pw tab-select 0
query "@tabs mri"
settings
[[ $(snapshot fuzzy) == "$page" ]]
pw tab-select 0
query ">sttngs"
settings
[[ $(snapshot action) == "$page" ]]
pw tab-select 0
query "mori://settings"
settings
[[ $(snapshot address) == "$page" ]]
pw tab-select 1
pw goto about:blank
[[ $(snapshot navigated) == "$blank" ]]
pw go-back
settings
[[ $(snapshot restored) == "$page" ]]
key -M ctrl -k w -m ctrl
sleep .4
tabs=$(pw tab-list)
[[ "$tabs" != *mori-settings* && "$tabs" == *about:blank* ]]
[[ $(snapshot closed) == "$blank" ]]
echo "PASS — Settings tab lifecycle. Screenshots saved in $run"
