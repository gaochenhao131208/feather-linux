#!/bin/sh
# feather-info - print a short system overview

echo "  Feather Linux 0.1  (Tiny by design, open by nature)"
echo "  --------------------------------------------------"
printf "  kernel  : %s\n" "$(uname -srm)"
printf "  host    : %s\n" "$(hostname)"
printf "  userland: %s\n" "$(busybox | head -n 1)"
printf "  applets : %s busybox commands\n" "$(busybox --list | wc -l)"
printf "  extras  : feather-gui (fb desktop), httpget, netup, gui\n"
printf "  uptime  : %s seconds\n" "$(cut -d. -f1 /proc/uptime)"
printf "  memory  : %s\n" "$(free -m | awk '/^Mem:/ {print $2 " MiB total, " $4 " MiB free"}')"