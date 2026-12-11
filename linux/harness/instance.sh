# Sourced by harness clients. Never fall back to the caller's desktop.
unset SWAYSOCK I3SOCK WAYLAND_DISPLAY WAYLAND_SOCKET DISPLAY HL
instance=$R/${1:-main}
mapfile -t settings < "$instance/env.sh" || exit 1
SWAYSOCK=${settings[0]#export SWAYSOCK=}
WAYLAND_DISPLAY=${settings[1]#export WAYLAND_DISPLAY=}
HL=${settings[2]#export HL=}
pid=$(cat "$instance/sway.pid") || exit 1
runtime=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
if [[ ! $pid =~ ^[1-9][0-9]*$ || $HL != "$instance" ||
      $SWAYSOCK != "$runtime/sway-ipc.$UID.$pid.sock" || ! -S $SWAYSOCK ||
      ! $WAYLAND_DISPLAY =~ ^wayland-[0-9]+$ || ! -S $runtime/$WAYLAND_DISPLAY ]]; then
  echo "Invalid or inactive headless instance: $instance" >&2
  exit 1
fi
export SWAYSOCK WAYLAND_DISPLAY HL
