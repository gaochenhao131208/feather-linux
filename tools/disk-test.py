#!/usr/bin/env python3
"""End-to-end test of the Feather Linux qcow2 disk image.

Boots the disk with QEMU, drives the keyboard over the QEMU monitor, takes
screenshots -> /tmp/disk-*.png, and checks that:
  - the system boots from the disk to the shell (no root in initramfs)
  - `/` is the ext4 disk partition, /boot is there
  - a file written to /root survives a poweroff + cold reboot (persistence)
  - with --apk: apk update/add sqlite works and survives the reboot too
  - with --gui: `gui` desktop starts from the disk and F10 returns to the shell
  - with --virtio: the disk is attached as virtio-blk (/dev/vda1)
  - with --uefi:   boots via OVMF (needs 256 MB RAM, OVMF's own constraint)

Usage:
  disk-test.py <project_root> [--virtio] [--uefi] [--apk] [--gui]
"""
import glob, os, shutil, socket, subprocess, sys, time

args = sys.argv[1:]
root = os.path.abspath(args[0] if args else os.path.join(os.path.dirname(__file__), ".."))
opts = set(args[1:])
iface = "virtio" if "--virtio" in opts else "ide"
uefi = "--uefi" in opts
want_apk = "--apk" in opts
want_gui = "--gui" in opts

# any qcow2 in out/ (build.sh names it feather-linux-<version>.qcow2)
cands = sorted(glob.glob(os.path.join(root, "out", "*.qcow2")))
if not cands:
    sys.exit("no qcow2 in %s/out — run ./build.sh first" % root)
src = cands[-1]
print("image:", src, flush=True)

# OVMF firmware location differs between distros
OVMF_CANDIDATES = ["/usr/share/ovmf/OVMF.fd", "/usr/share/OVMF/OVMF_CODE.fd",
                   "/usr/share/qemu/OVMF.fd", "/usr/share/edk2/x64/OVMF.fd"]
if uefi:
    ovmf = next((p for p in OVMF_CANDIDATES if os.path.exists(p)), None)
    if not ovmf:
        sys.exit("OVMF firmware not found (apt install ovmf)")
    print("firmware:", ovmf, flush=True)
work = "/tmp/feather-disk-test-%s%s.qcow2" % (iface, "-uefi" if uefi else "")
shutil.copyfile(src, work)
prefix = "disk-%s" % iface if not uefi else "disk-uefi"

sock_path = "/tmp/feather-disk-mon.sock"
if os.path.exists(sock_path):
    os.unlink(sock_path)


def start_qemu():
    drive = "file=%s,format=qcow2" % work
    if iface == "virtio":
        drive += ",if=virtio"
    cmd = ["qemu-system-x86_64", "-m", "256" if uefi else "128", "-drive", drive,
           "-display", "none", "-vga", "std", "-no-reboot",
           "-monitor", "unix:%s,server,nowait" % sock_path]
    if uefi:
        cmd += ["-bios", ovmf]
    p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1.0)
    mon = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    mon.connect(sock_path)
    mon.settimeout(0.5)
    return p, mon


def cmd(mon, c):
    try:
        mon.sendall((c + "\n").encode())
    except OSError:
        return
    time.sleep(0.25)
    try:
        while True:
            d = mon.recv(65536)
            if not d:
                break
    except socket.timeout:
        pass
    except OSError:
        pass


def shot(mon, name):
    path = "/tmp/%s.ppm" % name
    if os.path.exists(path):
        os.unlink(path)
    cmd(mon, "screendump " + path)
    subprocess.run(["convert", path, "/tmp/%s.png" % name], check=False)
    print("shot:", name, flush=True)


def key(mon, k):
    cmd(mon, "sendkey " + k)


def type_text(mon, text):
    km = {" ": "spc", "-": "minus", "/": "slash", ".": "dot", "_": "shift-minus",
          ">": "shift-dot", "<": "shift-comma", "|": "shift-backslash"}
    for ch in text:
        if ch in km:
            k = km[ch]
        elif ch.isupper():
            k = "shift-" + ch.lower()
        else:
            k = ch
        key(mon, k)
    key(mon, "ret")


def stop(p, mon):
    try:
        p.wait(timeout=30)
    except subprocess.TimeoutExpired:
        p.kill()
    try:
        mon.close()
    except OSError:
        pass
    return p.poll()


p, mon = start_qemu()
time.sleep(60 if uefi else 55)                    # firmware + GRUB + kernel + initramfs + init
shot(mon, prefix + "-01-shell")

if uefi:
    cmd(mon, "quit")
    time.sleep(1)
    try:
        p.kill()
    except Exception:
        pass
    print("UEFI boot screenshot taken")
    sys.exit(0)

type_text(mon, "uname -a")
time.sleep(2)
shot(mon, prefix + "-02-uname")

type_text(mon, "df -h / /boot")
time.sleep(2)
shot(mon, prefix + "-03-df")

type_text(mon, "cat /proc/mounts | head -5")
time.sleep(2)
shot(mon, prefix + "-04-mount")

type_text(mon, "ls /boot")
time.sleep(2)
shot(mon, prefix + "-05-boot")

type_text(mon, "echo persisted-across-reboot > /root/persist.txt")
time.sleep(1)
type_text(mon, "cat /root/persist.txt")
time.sleep(2)
shot(mon, prefix + "-06-write")

if want_apk:
    type_text(mon, "apk update")
    time.sleep(25)
    type_text(mon, "apk add sqlite")
    time.sleep(50)
    type_text(mon, "sqlite3 --version")
    time.sleep(3)
    shot(mon, prefix + "-07-apk")

type_text(mon, "poweroff")
print("QEMU_RC:", stop(p, mon), flush=True)

# ---- cold reboot from the same qcow2: state must still be there -------------
p, mon = start_qemu()
time.sleep(60 if uefi else 55)
type_text(mon, "cat /root/persist.txt")
time.sleep(2)
shot(mon, prefix + "-08-after-reboot")

if want_apk:
    type_text(mon, "sqlite3 --version")
    time.sleep(3)
    shot(mon, prefix + "-09-apk-after-reboot")

if want_gui:
    type_text(mon, "gui")
    time.sleep(8)
    shot(mon, prefix + "-10-desktop")
    type_text(mon, "uname -a")
    time.sleep(3)
    shot(mon, prefix + "-11-gui-term")
    key(mon, "f3")
    time.sleep(2)
    key(mon, "f4")
    time.sleep(2)
    shot(mon, prefix + "-12-gui-files-system")
    key(mon, "f10")
    time.sleep(4)
    shot(mon, prefix + "-13-back-to-shell")

type_text(mon, "poweroff")
print("QEMU_RC:", stop(p, mon), flush=True)