#!/bin/sh
# /mnt/app/run_before.sh
#
# This file is called by the UNMODIFIED stock /etc/init.d/robotd before
# /mnt/app/firmware/robot_run.  It returns immediately: the stock boot chain
# and ADB services continue normally, while ymd waits for the stock UI to be
# ready and then takes the foreground as the default launcher.

BASE=/mnt/app/lvgl-port
FLAG="$BASE/autostart.enabled"
LOG="$BASE/log/ymd.log"
PIDFILE="$BASE/run/ymd.pid"

[ -x "$BASE/bin/ymd" ] || exit 0
[ -f "$FLAG" ] || exit 0
mkdir -p "$BASE/run" "$BASE/log" 2>/dev/null

# robotd calls this hook before every robot_run cycle.  Never start a second
# supervisor if it is already alive (or if ymd's flock already rejects it).
if [ -f "$PIDFILE" ]; then
    oldpid=$(cat "$PIDFILE" 2>/dev/null)
    if [ -n "$oldpid" ] && [ -d "/proc/$oldpid" ] && \
       [ "$(cat /proc/$oldpid/comm 2>/dev/null)" = "ymd" ]; then
        exit 0
    fi
fi

# Detach from robotd so the vendor boot chain proceeds immediately.
setsid "$BASE/bin/ymd" --supervise >>"$LOG" 2>&1 </dev/null &
exit 0
