#!/bin/sh
# Feather Linux installer — runs as PID 1 inside the ISO's initramfs.
#
# The ISO carries the finished disk image as /payload.gz. Installing is a plain
# byte copy onto a whole block device: the image already contains the MBR, the
# GRUB BIOS core, the ext4 root and the 16 MiB EFI system partition, so after
# the copy the target boots on both BIOS and UEFI with no extra bootloader step.

export PATH=/bin
mkdir -p /proc /sys /dev /tmp
mount -t proc     none /proc 2>/dev/null
mount -t sysfs    none /sys  2>/dev/null
if ! mount -t devtmpfs none /dev 2>/dev/null; then
	mount -t tmpfs none /dev 2>/dev/null
	mdev -s 2>/dev/null
fi

KVER=5.15.0-217-generic
for m in libata scsi_mod sd_mod ata_piix ata_generic virtio virtio_ring virtio_pci virtio_blk; do
	modprobe "$m" 2>/dev/null
done
sleep 1

# 256 MiB of 512-byte sectors — the virtual size baked into the image.
NEED_SEC=524288

AUTO=0
case "$(cat /proc/cmdline)" in *feather.auto=1*) AUTO=1 ;; esac

echo
echo "  Feather Linux 0.1 - installer"
echo
echo "  disks found:"
for d in /sys/block/*; do
	n=${d##*/}
	case "$n" in loop*|ram*|sr*|zram*) continue ;; esac
	[ -e "/dev/$n" ] || continue
	printf '    /dev/%-10s %6s MB\n' "$n" "$(( $(cat "$d/size") / 2048 ))"
done
echo

if [ "$AUTO" = "1" ]; then
	T=/dev/sda
	echo "  auto mode (feather.auto=1): target $T, no questions asked"
else
	printf '  target disk [/dev/sda]: '
	read T
	[ -z "$T" ] && T=/dev/sda
fi

if [ ! -b "$T" ]; then
	echo "!! $T is not a block device"
	exec sh
fi

n=${T##*/}
sz=$(cat "/sys/block/$n/size" 2>/dev/null || echo 0)
if [ "$sz" -lt "$NEED_SEC" ]; then
	echo "!! $T is $(( sz / 2048 )) MB; the image needs 256 MB"
	exec sh
fi

if [ "$AUTO" != "1" ]; then
	echo
	echo "!! everything already on $T will be overwritten."
	printf '   type YES to continue: '
	read C
	[ "$C" = "YES" ] || { echo "   aborted, nothing written."; exec sh; }
fi

echo
echo "  writing image to $T ..."
gzip -dc /payload.gz | dd of="$T" bs=1M conv=notrunc 2>/dev/null
sync
echo "  done."
echo
echo "  Remove the ISO and boot from $T - BIOS and UEFI both work."
if [ "$AUTO" = "1" ]; then
	echo "  halting."
	poweroff -f
fi
printf '  press Enter to power off: '
read _
poweroff -f
