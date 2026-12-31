#!/usr/bin/env bash
# Desktop launcher for the C++ front ends.  gui/gtk/tui are clients of the
# Python console, so the console is started first (reusing one that is already
# up) and then the window is opened against it.  "station" is different: it is
# the self-contained native station (no console, no browser), so it runs alone.
#
#   halcyon-launch.sh gui|gtk|tui|station
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PORT="${HALCYON_PORT:-8730}"
BIN="$ROOT/cpp/build"
WHAT="${1:-gui}"

URL="http://127.0.0.1:${PORT}/"
LOG="${XDG_STATE_HOME:-$HOME/.local/state}/halcyon/console.log"
mkdir -p "$(dirname "$LOG")"

listening() { (exec 3<>"/dev/tcp/127.0.0.1/$1") >/dev/null 2>&1; }

# ------------------------------------------- the self-contained station needs
# no console at all: build it and open it, done.
if [ "$WHAT" = "station" ]; then
    # A first launch compiles the station from scratch: 30-60 s of silence
    # that reads as "the icon does not work".  Say so up front, but only when
    # a build is actually due (an up-to-date make no-ops in well under a
    # second, so it never justifies a notification).
    if [ ! -x "$BIN/halcyon-station-gui" ] && command -v notify-send >/dev/null 2>&1; then
        notify-send "Halcyon" "Building the station (first launch only), one moment…" || true
    fi
    make -C "$ROOT/cpp" station-gui >>"$LOG" 2>&1 || {
        command -v notify-send >/dev/null 2>&1 && \
            notify-send "Halcyon" "halcyon-station-gui did not build; see $LOG"
        exit 1
    }
    exec "$BIN/halcyon-station-gui"
fi

# ---------------------------------------------------------- the console first
if ! listening "$PORT"; then
    ( cd "$ROOT" && setsid python3 -m halcyon.ui --port "$PORT" >>"$LOG" 2>&1 & )
    for _ in $(seq 1 50); do
        listening "$PORT" && break
        sleep 0.2
    done
fi

# ------------------------------------------------------------ build if needed
make -C "$ROOT/cpp" "${WHAT}" >>"$LOG" 2>&1 || {
    command -v notify-send >/dev/null 2>&1 && \
        notify-send "Halcyon" "halcyon-${WHAT} did not build; see $LOG"
    exit 1
}

case "$WHAT" in
    gui) exec "$BIN/halcyon-gui" --url "$URL" ;;
    gtk) exec "$BIN/halcyon-gtk" --url "$URL" ;;
    tui)
        # A terminal window is the front end itself; pick whatever the desktop has.
        for term in xfce4-terminal x-terminal-emulator gnome-terminal konsole xterm; do
            if command -v "$term" >/dev/null 2>&1; then
                exec "$term" --quiet -e "$BIN/halcyon-tui --url $URL" 2>/dev/null \
                  || exec "$term" -e "$BIN/halcyon-tui --url $URL"
            fi
        done
        echo "no terminal emulator found; run: $BIN/halcyon-tui --url $URL"
        ;;
    *) echo "usage: halcyon-launch.sh gui|gtk|tui|station" >&2; exit 2 ;;
esac