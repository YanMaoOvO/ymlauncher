#!/bin/sh
# Small ADB-side control/status helper for ymd.
BASE=/mnt/app/lvgl-port
RUN=$BASE/run

pid_alive() {
    [ -n "$1" ] && [ -d "/proc/$1" ]
}

ymd_pid() {
    if [ -f "$RUN/ymd.pid" ]; then
        p=$(cat "$RUN/ymd.pid" 2>/dev/null)
        if pid_alive "$p" && [ "$(cat "/proc/$p/comm" 2>/dev/null)" = "ymd" ]; then
            echo "$p"
            return 0
        fi
    fi
    return 1
}

case "$1" in
    status)
        p=$(ymd_pid || true)
        echo "state=$(cat "$RUN/state" 2>/dev/null || echo unknown)"
        echo "ymd=${p:-stopped}"
        echo "demo=$(cat "$RUN/demo.pid" 2>/dev/null || echo none)"
        echo "adb=$(pidof adbd 2>/dev/null || echo missing)"
        if [ -n "$p" ] && [ -r "/proc/$(cat "$RUN/robot_run.pid" 2>/dev/null)/stat" ]; then
            echo "robot_stat=$(cat "/proc/$(cat "$RUN/robot_run.pid")/stat" 2>/dev/null)"
        fi
        ;;
    toggle)
        p=$(ymd_pid) || { echo "ymd is not running"; exit 1; }
        kill -USR1 "$p"
        echo "toggle requested"
        ;;
    stop)
        p=$(ymd_pid) || { echo "ymd is not running"; exit 0; }
        kill -TERM "$p"
        i=0
        while [ "$i" -lt 40 ]; do
            pid_alive "$p" || { echo "ymd stopped"; exit 0; }
            sleep 1
            i=$((i + 1))
        done
        echo "ymd did not stop within 40s"
        exit 1
        ;;
    *)
        echo "Usage: $0 status|toggle|stop"
        exit 2
        ;;
esac
