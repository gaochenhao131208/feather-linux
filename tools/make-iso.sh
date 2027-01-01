#!/bin/sh
# Build a bootable installer ISO from the finished qcow2 image.
#
#   ./tools/make-iso.sh                 # reads out/feather-linux-0.1.qcow2
#   IMG=out/other.qcow2 ./tools/make-iso.sh
#
# The ISO carries the whole disk image gzipped inside its initramfs and the
# installer init (tools/installer-init.sh) writes it to a target disk with a
# byte copy. Nothing on the ISO is rebuilt from source: the ISO installs exactly
# the image that was verified, so what you boot afterwards is bit-identical.
#
# Host tools: qemu-utils, e2fsprogs (debugfs), cpio, busybox-static,
#             grub-pc-bin, grub-efi-amd64-bin, grub-common, xorriso, mtools.
set -eu

IMG=${IMG:-out/feather-linux-0.1.qcow2}
OUT=${OUT:-out/feather-linux-0.1-installer.iso}
KVER=${KERNEL_VER:-5.15.0-217-generic}
WORK=${FEATHER_STAGE:-/tmp/feather-iso-$$}
ROOT=$(cd "$(dirname "$0")/.." && pwd)

cd "$ROOT"
[ -f "$IMG" ] || { echo "!! $IMG not found (build the image first)"; exit 1; }
for t in qemu-img debugfs cpio busybox grub-mkrescue xorriso mformat; do
	command -v "$t" >/dev/null 2>&1 || { echo "!! missing host tool: $t"; exit 1; }
done

mkdir -p "$WORK"
trap 'rm -rf "$WORK"' EXIT INT TERM
RAW=$WORK/disk.raw
EXT4=$WORK/root.ext4

echo "== 1/5  qcow2 -> raw"
qemu-img convert -f qcow2 -O raw "$IMG" "$RAW"

echo "== 2/5  slice the ext4 root partition (1 MiB offset, 238 MiB)"
dd if="$RAW" of="$EXT4" bs=1M skip=1 count=238 status=none

echo "== 3/5  pull the kernel and its modules out of the image"
mkdir -p "$WORK/iso/boot" "$WORK/initramfs/bin" "$WORK/initramfs/lib/modules"
debugfs -R "dump /boot/vmlinuz $WORK/iso/boot/vmlinuz" "$EXT4" >/dev/null 2>&1
debugfs -R "rdump /lib/modules/$KVER $WORK/initramfs/lib/modules" "$EXT4" >/dev/null 2>&1 || true
[ -d "$WORK/initramfs/lib/modules/$KVER" ] || { echo "!! modules not found for $KVER"; exit 1; }

echo "== 4/5  pack the initramfs (busybox + modules + gzipped image + installer)"
cp /usr/bin/busybox "$WORK/initramfs/bin/busybox"
( cd "$WORK/initramfs/bin" && for a in $(./busybox --list); do [ "$a" = busybox ] && continue; ln -sf busybox "$a"; done )
gzip -9 -c "$RAW" > "$WORK/initramfs/payload.gz"
cp tools/installer-init.sh "$WORK/initramfs/init"
chmod +x "$WORK/initramfs/init"
( cd "$WORK/initramfs" && find . | cpio -H newc -o --quiet | gzip -9 ) > "$WORK/iso/boot/initrd.gz"

echo "== 5/5  build the ISO (BIOS + UEFI)"
mkdir -p "$WORK/iso/boot/grub"
cat > "$WORK/iso/boot/grub/grub.cfg" <<'EOF'
set timeout=10
set default=0

menuentry "Feather Linux 0.1 - install to disk" {
	linux /boot/vmlinuz console=tty0 quiet loglevel=3
	initrd /boot/initrd.gz
}

menuentry "Feather Linux 0.1 - install to disk (verbose boot)" {
	linux /boot/vmlinuz console=tty0 loglevel=7
	initrd /boot/initrd.gz
}
EOF

mkdir -p "$(dirname "$OUT")"
grub-mkrescue --compress=xz -o "$OUT" "$WORK/iso" >/dev/null 2>&1
ls -l "$OUT"
echo
echo "sha256: $(sha256sum "$OUT" | cut -d' ' -f1)"
echo "size:   $(stat -c %s "$OUT") bytes"
echo
echo "test it:  qemu-system-x86_64 -m 256 -cdrom $OUT \\"
echo "            -drive file=/tmp/target.qcow2,format=qcow2,if=ide -boot d"
echo "boot the result from the target disk afterwards; BIOS and UEFI both work."
