#!/bin/sh
# gui - Feather Linux framebuffer desktop launcher
#
#   gui            start the desktop (foreground); return to the shell on exit
#   gui stop       stop a running desktop (also works from the GUI terminal)
#   gui status     show whether the desktop is running
#
# Inside the desktop: Esc / F10 / dock "Quit" / typing 'gui stop' in the
# terminal window all return to the text shell.
PIDFILE=/tmp/gui.pid

gui_running() {
    [ -f "$PIDFILE" ] || return 1
    _pid=$(cat "$PIDFILE" 2>/dev/null)
    [ -n "$_pid" ] && kill -0 "$_pid" 2>/dev/null
}

case "$1" in
stop|off)
    if gui_running; then
        kill "$(cat "$PIDFILE")" 2>/dev/null
        echo "gui: stopped"
    else
        echo "gui: not running"
    fi
    exit 0
    ;;
status)
    if gui_running; then echo "gui: running (pid $(cat "$PIDFILE"))"; else echo "gui: not running"; fi
    exit 0
    ;;
""|start|on)
    if gui_running; then
        echo "gui: already running (pid $(cat "$PIDFILE"))"
        echo "     type 'gui stop' in the desktop terminal to exit"
        exit 0
    fi
    ;;
*)
    echo "usage: gui [start|stop|status]"
    exit 1
    ;;
esac

# Only the tiny module set shipped with Feather Linux is loaded on demand:
#   bochs    - DRM/KMS driver for the standard QEMU/QEMU-like VGA adapter
#   psmouse  - PS/2 mouse
modprobe -q bochs 2>/dev/null
modprobe -q psmouse 2>/dev/null

if [ ! -e /dev/fb0 ]; then
    echo "gui: no framebuffer device (/dev/fb0) - display driver not available"
    exit 1
fi

exec /bin/feather-gui 2>>/tmp/gui.log