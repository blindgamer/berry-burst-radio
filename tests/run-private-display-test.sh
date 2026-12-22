#!/usr/bin/env bash
# Runs Berry Burst Radio on a private, hidden display with its own D-Bus session, its own accessibility bus and
# its own folders, then runs a check script (Python, AT-SPI) against it. Nothing touches the real desktop: not
# display :0, not the real accessibility bus (so Linda is safe), not the real sound (PulseAudio points nowhere),
# and Speech Dispatcher is replaced by a stand-in that writes to a file instead of speaking.
#   nix-shell tests/shell.nix --run 'tests/run-private-display-test.sh tests/check_ui.py'
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
APP="${BBR_APP:-$HERE/../build/linux/berry-burst-radio}"
CHECK="${1:-$HERE/check_ui.py}"
T=/tmp/bbrt
DISP=:88
rm -rf "$T"
mkdir -p "$T/home" "$T/run" "$T/config" "$T/data" "$T/cache" "$T/bin"
chmod 700 "$T/run"
# Speech stand-ins: record instead of speaking.
for n in speech-dispatcher spd-say; do
  printf '#!/bin/sh\necho "%s $*" >> %s/speech.log\nexit 1\n' "$n" "$T" > "$T/bin/$n"
  chmod +x "$T/bin/$n"
done
export PATH="$T/bin:$PATH"
[ "$(command -v speech-dispatcher)" = "$T/bin/speech-dispatcher" ] || { echo "stand-in not first on PATH"; exit 2; }
unset WAYLAND_DISPLAY DBUS_SESSION_BUS_ADDRESS AT_SPI_BUS_ADDRESS SESSION_MANAGER
export HOME="$T/home" XDG_RUNTIME_DIR="$T/run" XDG_CONFIG_HOME="$T/config" XDG_DATA_HOME="$T/data" XDG_CACHE_HOME="$T/cache"
export DISPLAY="$DISP" PULSE_SERVER="unix:$T/no-pulse" SPEECHD_ADDRESS="unix_socket:$T/no-speechd"
export GTK_A11Y=atspi NO_AT_BRIDGE=0 LANG=en_US.UTF-8
export BBR_TEST_DIR="$T" BBR_DEBUG_FOCUS=1
PIDS=()
cleanup() { for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null; done; wait 2>/dev/null; }
trap cleanup EXIT

Xvfb "$DISP" -screen 0 1400x1000x24 -nolisten tcp >"$T/xvfb.log" 2>&1 &
PIDS+=($!)
for i in $(seq 50); do [ -e "/tmp/.X11-unix/X${DISP#:}" ] && break; sleep 0.1; done
eval "$(dbus-daemon --config-file="$DBUS_SESSION_CONF" --fork --print-address=1 --print-pid=1 | {
  read -r a; read -r p; echo "export DBUS_SESSION_BUS_ADDRESS='$a'; DBUS_PID=$p"; })"
PIDS+=("$DBUS_PID")
case "$DBUS_SESSION_BUS_ADDRESS" in *"$T"*|unix:abstract=*|unix:path=/tmp/dbus-*) ;; esac
[ -n "$DBUS_SESSION_BUS_ADDRESS" ] || { echo "no private D-Bus"; exit 2; }
"$ATSPI_BUS_LAUNCHER" --launch-immediately >"$T/atspi.log" 2>&1 &
PIDS+=($!)
sleep 1
echo "private display $DISPLAY, D-Bus $DBUS_SESSION_BUS_ADDRESS, runtime $XDG_RUNTIME_DIR"
"$APP" >"$T/app.log" 2>&1 &
APP_PID=$!
PIDS+=("$APP_PID")
export BBR_APP_PID="$APP_PID"
python3 -I "$CHECK"
RC=$?
echo "check exit $RC"
[ -s "$T/speech.log" ] && { echo "Speech stand-in was called:"; cat "$T/speech.log"; }
exit $RC
