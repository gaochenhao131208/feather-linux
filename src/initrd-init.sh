#!/bin/sh
# Feather Linux initramfs /init
#
# The smallest possible "early init": mount the disk root partition, then
# hand PID 1 over to /sbin/init (our static init) on the real root filesystem.
# Everything else (devtmpfs/proc/sysfs/devpts/tmpfs, shell, netup) is done
# there, the same as in the initramfs-only version.

export PATH=/bin:/sbin

mount -t devtmpfs devtmpfs /dev 2>/dev/null
mount -t proc proc /proc 2>/dev/null
mount -t sysfs sysfs /sys 2>/dev/null
mkdir -p /mnt

# virtio-blk is the only storage driver that is a module; for IDE/SATA disks
# ata_piix + sd_mod + ext4 are built into the Ubuntu kernel.
modprobe virtio_blk 2>/dev/null

dev=""
i=0
while [ "$i" -lt 15 ]; do
    for d in /dev/vda1 /dev/sda1 /dev/vda /dev/sda; do
        if [ -b "$d" ]; then dev="$d"; break; fi
    done
    [ -n "$dev" ] && break
    sleep 1
    i=$((i + 1))
done

if [ -z "$dev" ]; then
    echo "[initramfs] no root disk found (tried vda1/sda1)"
    exec /bin/sh
fi

if ! mount -t ext4 -o rw "$dev" /mnt; then
    echo "[initramfs] failed to mount $dev as ext4"
    exec /bin/sh
fi

echo "[initramfs] root is $dev -> switching to /sbin/init"
exec switch_root /mnt /sbin/init