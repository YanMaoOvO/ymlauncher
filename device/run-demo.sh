#!/bin/sh
# Start the port in foreground-debug mode, detached from adb, logging to a file.
BASE=/mnt/app/lvgl-port
PIDFILE="$BASE/run.pid"

if [ -f "$PIDFILE" ]; then
    oldpid=$(cat "$PIDFILE" 2>/dev/null)
    if [ -n "$oldpid" ] && [ -d "/proc/$oldpid" ]; then
        kill "$oldpid" 2>/dev/null
        sleep 1
    fi
fi

cd "$BASE" || exit 1
: > "$BASE/log/run.log"
export LD_LIBRARY_PATH="$BASE/lib"
setsid "$BASE/bin/demo" -d "$@" >> "$BASE/log/run.log" 2>&1 < /dev/null &
newpid=$!
echo "$newpid" > "$PIDFILE"
sleep 1
if [ -d "/proc/$newpid" ]; then
    echo "started pid=$newpid"
else
    echo "demo failed to stay running; log follows:"
    cat "$BASE/log/run.log"
    exit 1
fi
