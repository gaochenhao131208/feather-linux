#!/usr/bin/env bash
#
# Feather Linux build script (disk image edition)
#   - compiles the static PID 1 init and the framebuffer GUI (feather-gui)
#   - assembles a BusyBox-only root filesystem + a tiny kernel module set
#     (display, PS/2 mouse, wired NICs) directly on an ext4 partition
#   - packs a tiny initramfs that only mounts the disk root and switch_roots
#     into /sbin/init
#   - builds a 256 MB disk: MBR + ext4(root) + EFI System Partition, GRUB for
#     both BIOS and UEFI, then converts it to qcow2
#
# Usage:
#   ./build.sh                # auto-detect kernel under /boot
#   KERNEL=/path/to/vmlinuz ./build.sh
#   DISK_MB=512 ./build.sh    # larger virtual disk
#
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
BUILD="$ROOT/build"
OUT="$ROOT/out"
# The staged root filesystem must live on a filesystem that supports xattr
# listing (mke2fs -d copies xattrs). The shared project volume is FUSE and
# cannot llistxattr(), so stage under /tmp (overlayfs here).
STAGE="${FEATHER_STAGE:-/tmp}/feather-stage-$$"
ROOTFS="$STAGE/rootfs"          # the disk's root filesystem (staged as a directory)

SUDO=""
if [ "$(id -u)" -ne 0 ] && sudo -n true 2>/dev/null; then SUDO="sudo -n"; fi
cleanup() { [ -n "$SUDO" ] && $SUDO rm -rf "$STAGE" 2>/dev/null; rm -rf "$STAGE" 2>/dev/null || true; }
trap cleanup EXIT

VERSION="0.1"
NAME="Feather Linux"
DISK_IMG="$OUT/feather-linux-${VERSION}.qcow2"
DISK_MB="${DISK_MB:-256}"       # virtual disk size in MiB

# 只打包 GUI 和有线联网必需的极少数驱动模块
MODLIST="bochs psmouse e1000 e1000e virtio_net 8139too 8139cp r8169 pcnet32"

# Alpine 软件源与版本（apk = Alpine 的包管理器，静态二进制，不需要 glibc）
ALPINE_VER="v3.20"
ALPINE_MIRROR="http://dl-cdn.alpinelinux.org/alpine"
APK_TOOLS_PKG="apk-tools-static-2.14.15-r0.apk"
APK_KEYS_PKG="alpine-keys-2.4-r1.apk"

need() {
    command -v "$1" >/dev/null 2>&1 || { echo "missing tool: $1" >&2; exit 1; }
}
need gcc; need cpio; need gzip; need busybox; need curl
need depmod; need modprobe
need mkfs.ext4; need mkfs.vfat; need mcopy; need mmd; need sfdisk
need grub-mkimage; need qemu-img

# ---- locate kernel ----------------------------------------------------------
if [ -z "${KERNEL:-}" ]; then
    KERNEL="$(ls -1 /boot/vmlinuz-* 2>/dev/null | sort -V | tail -n 1 || true)"
fi
[ -n "$KERNEL" ] && [ -f "$KERNEL" ] || { echo "no kernel found (install linux-image-virtual + linux-modules-extra or set KERNEL=)" >&2; exit 1; }
KREL="$(basename "$KERNEL" | sed 's/^vmlinuz-//')"
echo "==> kernel: $KERNEL ($KREL)"

# ---- clean ------------------------------------------------------------------
rm -rf "$BUILD" "$OUT" "$STAGE"
mkdir -p "$ROOTFS"/{bin,sbin,usr/bin,usr/sbin,etc,lib,proc,sys,dev,tmp,root,home,run,mnt,var/log,boot/grub}
mkdir -p "$BUILD" "$OUT"
chmod 1777 "$ROOTFS/tmp"

# ---- 1. static init ---------------------------------------------------------
echo "==> building /sbin/init (static)"
gcc -static -Os -s -Wall -o "$BUILD/init" "$ROOT/src/init.c"
install -m 0755 "$BUILD/init" "$ROOTFS/sbin/init"

# ---- 2. framebuffer GUI -----------------------------------------------------
echo "==> building /bin/feather-gui (static, framebuffer + fbcon, no X11)"
gcc -O2 -static -s -Wall -o "$ROOTFS/bin/feather-gui" "$ROOT/src/feather_gui.c"
chmod 0755 "$ROOTFS/bin/feather-gui"

# ---- 2b. tiny static HTTP client (busybox wget is broken on 22.04) -----------
echo "==> building /bin/httpget (static, HTTP/1.0 client)"
gcc -O2 -static -s -Wall -o "$ROOTFS/bin/httpget" "$ROOT/src/httpget.c"
chmod 0755 "$ROOTFS/bin/httpget"

# ---- 2c. zstd decompressor for dpkg (.deb control/data archives) ------------
echo "==> building /bin/zstdcat (static, zstd decoder for dpkg)"
gcc -O2 -static -s -Wall -o "$ROOTFS/bin/zstdcat" "$ROOT/src/zstdcat.c" -lzstd
chmod 0755 "$ROOTFS/bin/zstdcat"

# ---- 3. busybox userland ----------------------------------------------------
echo "==> installing BusyBox userland"
cp "$(command -v busybox)" "$ROOTFS/bin/busybox"
chmod 0755 "$ROOTFS/bin/busybox"
for app in $(busybox --list); do
    [ "$app" = "init" ] && continue          # our own /init is PID 1
    [ "$app" = "dpkg" ] && continue          # real file: our dpkg-lite script
    [ -e "$ROOTFS/bin/$app" ] && continue
    ln -s busybox "$ROOTFS/bin/$app"
done
# handy helpers / launchers
install -m 0755 "$ROOT/src/feather-info.sh" "$ROOTFS/bin/feather-info"
install -m 0755 "$ROOT/src/gui.sh"          "$ROOTFS/bin/gui"
install -m 0755 "$ROOT/src/netup.sh"        "$ROOTFS/bin/netup"
install -m 0755 "$ROOT/src/dpkg.sh"         "$ROOTFS/bin/dpkg"
ln -s ../bin/busybox "$ROOTFS/sbin/poweroff" 2>/dev/null || true

# ---- 4. config files ---------------------------------------------------------
echo "==> writing /etc"
install -m 0644 "$ROOT/src/profile.sh" "$ROOTFS/etc/profile"
install -m 0644 "$ROOT/src/motd.txt"   "$ROOTFS/etc/motd"
install -m 0644 "$ROOT/src/passwd"     "$ROOTFS/etc/passwd"
install -m 0644 "$ROOT/src/group"      "$ROOTFS/etc/group"
install -m 0755 "$ROOT/src/udhcpc.script" "$ROOTFS/etc/udhcpc.script"
: > "$ROOTFS/etc/shadow"; chmod 0600 "$ROOTFS/etc/shadow"

BUILD_DATE="$(date -u '+%Y-%m-%d %H:%M UTC')"
cat > "$ROOTFS/etc/feather-release" <<EOF
$NAME $VERSION
Built $BUILD_DATE
$(uname -m) / kernel $KREL
EOF

cat > "$ROOTFS/etc/os-release" <<EOF
NAME="$NAME"
PRETTY_NAME="$NAME $VERSION"
ID=feather
VERSION_ID="$VERSION"
VERSION="$KREL"
BUILD_ID="$BUILD_DATE"
EOF

echo "feather" > "$ROOTFS/etc/hostname"
printf '127.0.0.1\tlocalhost feather\n::1\t\tlocalhost feather\n' > "$ROOTFS/etc/hosts"
printf 'nameserver 223.5.5.5\nnameserver 8.8.8.8\n' > "$ROOTFS/etc/resolv.conf"

# ---- 5. minimal kernel modules (display + mouse + wired NICs) ----------------
echo "==> copying kernel modules for $KREL"
MODDIR="$ROOTFS/lib/modules/$KREL"
mkdir -p "$MODDIR"
for m in $MODLIST; do
    while read -r _ ko; do
        [ -f "$ko" ] || continue
        rel="${ko#/lib/modules/$KREL/}"
        mkdir -p "$MODDIR/$(dirname "$rel")"
        cp -f "$ko" "$MODDIR/$rel"
    done < <(modprobe --show-depends -S "$KREL" "$m" 2>/dev/null | awk '/^insmod /{print $1, $2}')
done
depmod -b "$ROOTFS" "$KREL" 2>/dev/null || echo "    (warning: depmod failed)"
echo "    modules: $(du -sh "$MODDIR" | cut -f1) (uncompressed)"

# ---- 5c. apk (Alpine package manager, static, real repos) --------------------
echo "==> installing apk (static apk-tools from Alpine $ALPINE_VER)"
CACHE="$ROOT/cache"
mkdir -p "$CACHE" "$ROOTFS/etc/apk/keys" "$ROOTFS/lib/apk/db" "$ROOTFS/var/cache/apk"
for pkg in "$APK_TOOLS_PKG" "$APK_KEYS_PKG"; do
    [ -s "$CACHE/$pkg" ] || curl -fsSL --retry 2 -o "$CACHE/$pkg" "$ALPINE_MIRROR/$ALPINE_VER/main/x86_64/$pkg"
done
rm -rf "$BUILD/apkx" && mkdir -p "$BUILD/apkx"
tar -xzf "$CACHE/$APK_TOOLS_PKG" -C "$BUILD/apkx" 2>/dev/null || true
install -m 0755 "$BUILD/apkx/sbin/apk.static" "$ROOTFS/sbin/apk"
ln -sf ../sbin/apk "$ROOTFS/bin/apk"
rm -rf "$BUILD/apkkeys" && mkdir -p "$BUILD/apkkeys"
tar -xzf "$CACHE/$APK_KEYS_PKG" -C "$BUILD/apkkeys" 2>/dev/null || true
install -m 0644 "$BUILD/apkkeys"/etc/apk/keys/*.pub "$ROOTFS/etc/apk/keys/"
# 默认只开 main：community 的索引太大，128 MB 内存的机器会被 OOM kill
printf '%s\n' "$ALPINE_MIRROR/$ALPINE_VER/main" > "$ROOTFS/etc/apk/repositories"
echo x86_64 > "$ROOTFS/etc/apk/arch"
: > "$ROOTFS/etc/apk/world"
: > "$ROOTFS/lib/apk/db/installed"
: > "$ROOTFS/lib/apk/db/lock"
: > "$ROOTFS/lib/apk/db/triggers"
echo "    apk: $(du -h "$ROOTFS/sbin/apk" | cut -f1), repos: $ALPINE_VER main (http)"

# ---- 6. tiny initramfs: just enough to find and mount the disk root ---------
echo "==> packing initramfs (early: mount root partition + switch_root)"
INITRD_DIR="$BUILD/initrd"
mkdir -p "$INITRD_DIR"/{bin,dev,proc,sys,mnt} "$INITRD_DIR/lib/modules/$KREL"
install -m 0755 "$ROOT/src/initrd-init.sh" "$INITRD_DIR/init"
cp "$(command -v busybox)" "$INITRD_DIR/bin/busybox"
chmod 0755 "$INITRD_DIR/bin/busybox"
for app in $(busybox --list); do
    [ "$app" = "init" ] && continue
    [ -e "$INITRD_DIR/bin/$app" ] || ln -s busybox "$INITRD_DIR/bin/$app"
done
# only virtio-blk is a module; IDE/SATA (ata_piix, sd_mod) and ext4 are built in
for ko in $(modprobe --show-depends -S "$KREL" virtio_blk 2>/dev/null | awk '/^insmod /{print $2}'); do
    [ -f "$ko" ] || continue
    rel="${ko#/lib/modules/$KREL/}"
    mkdir -p "$INITRD_DIR/lib/modules/$KREL/$(dirname "$rel")"
    cp -f "$ko" "$INITRD_DIR/lib/modules/$KREL/$rel"
done
depmod -b "$INITRD_DIR" "$KREL" 2>/dev/null || true
( cd "$INITRD_DIR" && find . -print0 | cpio --null -o -H newc -R 0:0 --quiet | gzip -9 ) > "$BUILD/initrd.img"
echo "    initrd: $(du -h "$BUILD/initrd.img" | cut -f1) (was 5.7M when the whole root lived in RAM)"

# ---- 7. /boot lives on the root filesystem ----------------------------------
echo "==> installing /boot (kernel, initrd, grub.cfg)"
cp "$KERNEL" "$ROOTFS/boot/vmlinuz" 2>/dev/null || $SUDO cat "$KERNEL" > "$ROOTFS/boot/vmlinuz"
chmod 0644 "$ROOTFS/boot/vmlinuz"
cp "$BUILD/initrd.img" "$ROOTFS/boot/initrd.img"
cat > "$ROOTFS/boot/grub/grub.cfg" <<EOF
set timeout=0
set default=0

menuentry "$NAME $VERSION" {
    linux /boot/vmlinuz console=tty0 quiet loglevel=3
    initrd /boot/initrd.img
}

menuentry "$NAME $VERSION (verbose boot)" {
    linux /boot/vmlinuz console=tty0
    initrd /boot/initrd.img
}
EOF

# ---- 8. build the raw disk image ---------------------------------------------
echo "==> building disk image (${DISK_MB} MiB: MBR + ext4 root + EFI System Partition)"
TOTAL_SECTORS=$((DISK_MB * 2048))
P1_START=2048                       # 1 MiB gap in front of the partition holds GRUB core.img
ESP_SECTORS=32768                   # 16 MiB EFI System Partition (FAT16)
TAIL_SECTORS=2048
P1_SECTORS=$((TOTAL_SECTORS - P1_START - ESP_SECTORS - TAIL_SECTORS))
P2_START=$((P1_START + P1_SECTORS))
RAW="$BUILD/disk.raw"
truncate -s "${DISK_MB}M" "$RAW"
printf 'label: dos\nunit: sectors\n\nstart=%d, size=%d, type=83, bootable\nstart=%d, size=%d, type=ef\n' \
    "$P1_START" "$P1_SECTORS" "$P2_START" "$ESP_SECTORS" | sfdisk -q --no-reread "$RAW" >/dev/null

# root filesystem: ext4 built straight from the staged directory (no mount needed)
ROOT_FS="$BUILD/root.fs"
truncate -s $((P1_SECTORS * 512)) "$ROOT_FS"
if [ -n "$SUDO" ]; then
    # mke2fs -d copies ownership from the source tree; hand it a root-owned tree
    $SUDO chown -R 0:0 "$ROOTFS"
    $SUDO mkfs.ext4 -q -F -O ^metadata_csum,^64bit -d "$ROOTFS" -L feather "$ROOT_FS"
else
    mkfs.ext4 -q -F -O ^metadata_csum,^64bit -d "$ROOTFS" -L feather "$ROOT_FS"
fi
dd if="$ROOT_FS" of="$RAW" bs=512 seek="$P1_START" conv=notrunc status=none

# EFI System Partition: GRUB EFI image with the same prefix as the BIOS core
# (Ubuntu's GRUB loads the kernel through the linuxefi module)
ESP_IMG="$BUILD/esp.img"
truncate -s $((ESP_SECTORS * 512)) "$ESP_IMG"
mkfs.vfat -F 16 -n FEATHEREFI "$ESP_IMG" >/dev/null
grub-mkimage -O x86_64-efi -o "$BUILD/BOOTX64.EFI" -p '(hd0,msdos1)/boot/grub' \
    part_msdos ext2 normal linuxefi linux echo search search_fs_file configfile ls cat boot test sleep
mmd -i "$ESP_IMG" ::/EFI ::/EFI/BOOT
mcopy -i "$ESP_IMG" "$BUILD/BOOTX64.EFI" ::/EFI/BOOT/BOOTX64.EFI
dd if="$ESP_IMG" of="$RAW" bs=512 seek="$P2_START" conv=notrunc status=none

# BIOS: boot.img in the MBR, core.img in the 1 MiB gap at LBA 1
grub-mkimage -O i386-pc -o "$BUILD/core.img" -p '(hd0,msdos1)/boot/grub' \
    part_msdos ext2 normal linux echo search search_fs_file configfile ls cat boot test sleep biosdisk
dd if=/usr/lib/grub/i386-pc/boot.img of="$RAW" bs=1 count=440 conv=notrunc status=none
dd if="$BUILD/core.img" of="$RAW" bs=512 seek=1 conv=notrunc status=none

# ---- 9. raw -> qcow2 ---------------------------------------------------------
echo "==> converting raw -> qcow2"
# convert on the local overlay fs: the shared project volume doesn't support
# the file locking qemu-img wants for its resize lock
qemu-img convert -f raw -O qcow2 -c "$RAW" "$STAGE/disk.qcow2"
cp "$STAGE/disk.qcow2" "$DISK_IMG"
echo "    qcow2: $(du -h "$DISK_IMG" | cut -f1) (virtual ${DISK_MB} MiB)  ->  $DISK_IMG"
echo "==> done. Boot it with:"
echo "    qemu-system-x86_64 -m 128 -drive file=$DISK_IMG,format=qcow2"
echo "    qemu-system-x86_64 -m 128 -drive file=$DISK_IMG,format=qcow2,if=virtio"
echo "    (UEFI, OVMF needs more RAM) qemu-system-x86_64 -m 256 -bios /usr/share/ovmf/OVMF.fd -drive file=$DISK_IMG,format=qcow2"
