#!/bin/sh
# Compatibility shim.  The old version killed robotd/robot_run and started
# demo directly; that is intentionally retired.  The only supported managed
# launch path is bin/ymd, which is installed by the autostart setup.
echo "run-demo.sh is retired; this build uses the ymd boot supervisor."
echo "Use: sh /mnt/app/lvgl-port/ctl.sh status"
echo "     sh /mnt/app/lvgl-port/ctl.sh toggle"
echo "     sh /mnt/app/lvgl-port/ctl.sh stop"
exit 0
