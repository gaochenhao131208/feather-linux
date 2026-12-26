#!/bin/sh
# netup - load a minimal set of NIC drivers and configure the first interface
# with DHCP.  Only a handful of common wired NIC drivers ship with Feather.
MODS="e1000 e1000e virtio_net 8139too 8139cp r8169 pcnet32"

for m in $MODS; do
    modprobe -q "$m" 2>/dev/null
done

IFACE=""
for p in /sys/class/net/eth* /sys/class/net/en*; do
    [ -e "$p" ] || continue
    IFACE="${p##*/}"
    break
done

if [ -z "$IFACE" ]; then
    echo "netup: no wired network interface found"
    exit 1
fi

ip link set "$IFACE" up 2>/dev/null || ifconfig "$IFACE" up 2>/dev/null

if udhcpc -i "$IFACE" -n -q -t 4 -T 1 -s /etc/udhcpc.script >/dev/null 2>&1; then
    echo "netup: $IFACE online"
    exit 0
fi

echo "netup: DHCP failed on $IFACE"
exit 1