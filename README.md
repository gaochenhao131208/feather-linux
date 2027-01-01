# Feather Linux 0.1（轻羽）· 磁盘镜像版（qcow2）

![license](https://img.shields.io/badge/license-MIT-blue)
![kernel](https://img.shields.io/badge/kernel-5.15%20LTS-lightgrey)
![image](https://img.shields.io/badge/qcow2-19%20MB%20%2F%20256%20MiB-success)

一个**从零组装、可直接启动**的极轻量 Linux 系统：真实可用的开源 Linux 内核 + BusyBox 单二进制用户态 + 自写 C 语言 `init` + **自写的 Framebuffer 图形界面**（不用 Xorg / Wayland）+ 最小化的有线联网能力 + dpkg-lite 与 apk。

![Feather Linux 桌面](docs/screenshot-disk-gui.png)

> 与 2003–2008 年那个同名的 Feather Linux 发行版没有关系，只是名字撞了。本项目从空目录一行行搭起来，全部源码在 `src/`，约 3000 行。

和上一版（整个根文件系统打包进 initramfs 内存盘、以 ISO 交付）的区别：**现在根文件系统在一块 ext4 磁盘分区上**——交付物是一个 256 MiB 虚拟盘的 **qcow2 镜像**（实际占 19 MB）。initramfs 缩小到 1.1 MB，只做一件事：找到根分区、挂载它、`switch_root` 到磁盘上的 `/sbin/init`。**所以改动可以保存**：写的文件、`apk add` 装的包，重启后都还在。BIOS 与 UEFI 两种固件都能启动。不装 systemd、不装显卡驱动栈、只带 24 个 `.ko` 驱动模块；开机直接进入交互式 shell，敲 `gui` 进入桌面，`F10` 或 `gui stop` 退出回到 shell。

| 项目 | 规格 |
|---|---|
| 内核 | Linux 5.15 LTS（Ubuntu 官方开源内核包，GPLv2），位于磁盘 `/boot/vmlinuz` |
| 用户态 | BusyBox 1.30 静态二进制（263 个命令）+ feather-gui + httpget + netup + **dpkg** + **apk** |
| init（PID 1） | 自写 C 程序 `src/init.c`，静态编译约 800 KB，位于磁盘 `/sbin/init` |
| 早期 initramfs | **1.1 MB**：BusyBox + `virtio_blk.ko` + 一个 init 脚本（`src/initrd-init.sh`）：挂载 ext4 根分区 → `switch_root` |
| 磁盘镜像 | **qcow2 19 MB**（虚拟 256 MiB）：MBR + ext4 根分区 238 MiB（已用约 27 MB）+ 16 MiB EFI 系统分区；GRUB 支持 BIOS 与 UEFI |
| 图形界面 | `src/feather_gui.c` 自写：直接 mmap `/dev/fb0` 画像素，evdev 键盘 + PS/2 鼠标，零外部库（只依赖 libc） |
| 驱动模块 | 24 个 `.ko`，未压缩 4.6 MB：bochs-drm（显示）、psmouse（鼠标）、e1000/e1000e/virtio_net/8139too/8139cp/r8169/pcnet32（有线网卡） |
| 运行内存 | 128 MB 虚拟机流畅运行（内核 + 桌面占用约 30 MB）；OVMF UEFI 需 256 MB |
| 启动时间 | 无 KVM 的纯软件仿真（TCG）下约 8 秒到 `feather:/#` 提示符 |
| 网络 | DHCP（udhcpc）自动配置；`ping`、`nslookup`、`nc`、`httpget` 可用 |
| 包管理 | `dpkg`（dpkg-lite，装单个 `.deb`）+ `apk`（Alpine 官方源，在线装、自动解依赖，装完能跑） |
| 持久化 | **有**：根文件系统在 ext4 磁盘上，重启保留（实测文件与 apk 装的 sqlite 冷重启后都在） |

## 快速开始

**方式 A：跑现成镜像**（19 MB，下载即用，在 [Releases](https://github.com/gaochenhao131208/feather-linux/releases) 里）

```bash
curl -LO https://github.com/gaochenhao131208/feather-linux/releases/download/v0.1/feather-linux-0.1.qcow2
qemu-system-x86_64 -m 128 -drive file=feather-linux-0.1.qcow2,format=qcow2
```

镜像 19,913,216 字节，sha256 `e5a91fdba297d432df033dcf9e1d4953a0aec01f8969846ce5a784e0fd3912bd`，下完可以核对一下（`sha256sum`）。

几秒后出现 `feather:/#`，敲 `gui` 进桌面，`F10` 回 shell。加 `-snapshot` 则改动不落盘。

**方式 A′：VMware / VirtualBox**（同一块盘的 VMDK 封装，内容逐簇一致，`qemu-img compare` 验证过）

```bash
curl -LO https://github.com/gaochenhao131208/feather-linux/releases/download/v0.1/feather-linux-0.1.vmdk
```

VMDK 30,081,024 字节，sha256 `6b4481553610655bf55763bff05597d11ff7bb30806713097f70326e6d7e4cdd`。monolithicSparse 单文件：VMware 用「打开虚拟机 → 选择已有虚拟磁盘」，VirtualBox 用「新建 → 使用已有的虚拟硬盘文件」。磁盘控制器选 IDE，内存 128 MB，BIOS 引导即可（UEFI 需要 256 MB）。装完之后改动会写回这个 vmdk。

**方式 A″：ISO 安装介质**（40 MB，装到硬盘、U 盘或虚拟机，装完就是方式 A 那块盘）

```bash
curl -LO https://github.com/gaochenhao131208/feather-linux/releases/download/v0.1/feather-linux-0.1-installer.iso
dd if=feather-linux-0.1-installer.iso of=/dev/sdX bs=4M && sync   # 写 U 盘；装虚拟机直接把它当光驱
```

ISO 40,093,696 字节，sha256 `447821d0292630422b96eb5fd2e9228f330bff2073ff10f1c9f49e6faf5de54a`。`grub-mkrescue` 生成的混合镜像，BIOS 与 UEFI 都能引导，也能直接 `dd` 到 U 盘。

引导后是文本界面，不是图形安装器：它列出检测到的磁盘，问你装到哪块（默认 `/dev/sda`），输入 `YES` 确认，然后把镜像逐字节写进去。目标盘至少 256 MB，**盘上原有内容全部被覆盖**。写完拔掉 ISO、从那块盘启动即可，BIOS 和 UEFI 都行。

安装器不重新构建任何东西——它装的就是 release 里那块盘，所以装完的盘和 qcow2 `cmp` 逐字节相同。想自己重建 ISO：`sh tools/make-iso.sh`（依赖见第六节），安装器逻辑在 `tools/installer-init.sh`。

无人值守装机（测试或批量）在 GRUB 里按 `e` 给内核加 `feather.auto=1`，跳过所有提问直接写 `/dev/sda`。

**方式 B：从源码构建**（Ubuntu 22.04 x86_64，约 5 分钟，无需 root 运行）

```bash
git clone <this-repo> feather-linux && cd feather-linux
./build.sh          # 依赖见第六节
```

产出 `out/feather-linux-0.1.qcow2`，命令同上。

## 更多截图

<p align="center">
  <img src="docs/screenshot-disk-shell.png"  width="47%">
  <img src="docs/screenshot-disk-df.png"     width="47%">
  <br>
  <img src="docs/screenshot-disk-persist.png" width="47%">
  <img src="docs/screenshot-disk-apk-reboot.png" width="47%">
</p>

左起：启动到 shell；`df` 显示根在 `/dev/sda1`（207 M，已用 27.4 M）；冷重启后 `/root/persist.txt` 还在；冷重启后 `sqlite3 --version` 仍可用。

## 一、图形界面（Framebuffer GUI）

![启动桌面后：左 Terminal、右 Clock，底部 Dock](docs/screenshot.png)

没有 Xorg、没有 Wayland、没有 GTK/Qt、没有字体库——`feather-gui` 是一个约 1 MB 的静态 C 程序，自己画窗口、自己排字（内置 8×16 点阵字体）、自己做终端模拟（pty + VT100 解析器）。

**桌面内容**

- 壁纸渐变 + 顶栏（系统名、快捷键提示、实时日期时间）+ 底部 Dock 五个按钮
- **Terminal 终端窗口**：跑真正的 `/bin/sh`（pty），可以输命令、`ls`、`cat`、`vi`…，输出实时渲染；`exit` 后按 `F1` 重开
- **Clock 时钟窗口**：大号 `HH:MM` 数字时钟 + 秒 + 日期星期 + 运行时长
- **Files 文件查看窗口**：`/` 目录浏览，方向键选择，`Enter` 进目录或查看文本文件（`PgUp/PgDn` 翻页），`Backspace` 返回上级
- **System 系统信息窗口**：主机名、内核、运行时长、内存、CPU 型号、显示分辨率、网卡 IP、GUI 信息

<p align="center">
  <img src="docs/screenshot-files.png"  width="47%">
  <img src="docs/screenshot-system.png" width="47%">
</p>

左：`F3` 打开的 Files 窗口，方向键选择、`Enter` 进目录或看文件；右：`F4` 打开的 System 窗口，内核、内存、CPU、网卡一屏看完。

**操作方式**

| 操作 | 按键 / 鼠标 |
|---|---|
| 打开/切换到窗口 | `F1` 终端、`F2` 时钟、`F3` 文件、`F4` 系统；或点击 Dock 按钮 |
| 退出桌面回到 shell | `F10`、Dock 的 `Quit`、焦点不在终端时的 `Esc`、或终端里输入 `gui stop` |
| 拖动窗口 | 鼠标按住标题栏拖动 |
| 关闭窗口 | 点击标题栏右侧的红色 `x` |
| 终端输入 | 终端窗口获得焦点（默认）时直接打字；`F1~F4` 仍可切窗口 |

**命令开关**

```sh
gui            # 开关入口：启动桌面（前台运行）；退出后回到 shell 提示符
gui stop       # 停止正在运行的桌面（在桌面终端窗口里输入也生效）
gui status     # 查看桌面是否在运行
```

退出时会把控制台切回 `KD_TEXT`、清屏并恢复终端设置，`feather:/#` 提示符原样回来。

启动流程：`gui` 脚本按需 `modprobe bochs`（DRM 显示驱动）和 `psmouse`（鼠标）→ 出现 `/dev/fb0` → `exec /bin/feather-gui`。

## 二、联网

`init` 开机后会在后台执行一次 `/bin/netup`（日志 `/tmp/net.log`），也可以随时手动重跑：

```sh
netup                                   # 加载网卡驱动 + 对第一个 eth*/en* 网卡做 DHCP
ip -4 addr show eth0                    # 查看 IP
ip route                                # 查看默认路由
cat /etc/resolv.conf                    # DHCP 下发的 DNS
ping www.baidu.com                      # 测试连通性
nslookup www.baidu.com                  # 测试 DNS
httpget http://www.baidu.com /tmp/x     # 下载网页（自带的小型 HTTP/1.0 客户端）
```

- 网卡模块按 `e1000 e1000e virtio_net 8139too 8139cp r8169 pcnet32` 依次尝试加载；QEMU 默认 e1000 网卡直接可用。
- `udhcpc` 拿到地址后由 `/etc/udhcpc.script` 配置 IP、默认路由与 DNS。
- 为什么不用 BusyBox 的 `wget`：Ubuntu 22.04 的 busybox-static 1.30.1 里 `wget` 会段错误（宿主机上同样崩溃），所以系统自带了一个 100 多行的静态 `httpget`（仅支持 `http://`）。
- 实测（QEMU user-mode 网络）：DHCP 获得 `10.0.2.15/24`，DNS 通过 `10.0.2.3`，`ping www.baidu.com` 平均 7.8 ms，`httpget http://www.baidu.com` 返回 `HTTP/1.0 200 OK` 并下载 17143 字节。

## 三、包管理（dpkg / apk）

系统自带一个 **dpkg-lite**（`/bin/dpkg`，约 300 行 POSIX shell）：用 BusyBox 的 `ar`/`tar`/`gzip`/`xz`/`bzip2`，加上一个 100 行的静态 `zstdcat`（`.deb` 在 Ubuntu 上默认是 zstd 压缩），直接解析并安装真正的 Debian 包，不依赖 glibc、不依赖 perl、不依赖 apt。

```sh
dpkg -i /root/examples/hello-feather_1.0_all.deb   # 安装（自带演示包）
dpkg -i /tmp/hello.deb                             # 安装下载来的 .deb
dpkg -l                                            # 已安装列表（ii 状态列）
dpkg -s hello-feather                              # 查看 control 字段
dpkg -L hello-feather                              # 该包安装的所有文件
dpkg -c /tmp/hello.deb                             # 只看包里有什么，不安装
dpkg -r hello-feather                              # 卸载（删除文件 + 清数据库条目）
```

- 数据库在 `/var/lib/dpkg/status` 与 `/var/lib/dpkg/info/<pkg>.list`，格式与 Debian 一致（`Package / Status / Version` 段落）；在磁盘上，**重启后保留**。
- 会执行包里的 `preinst` / `postinst` 维护脚本（`install`、`configure` 参数），支持覆盖安装（先卸旧再装新）。
- `Depends` 不做解析：只打印 `dpkg: warning: dependency 'libc6' is not installed (continuing)` 然后继续装，没有 apt 那样的依赖求解。
- **注意**：本系统没有 glibc，包里的**动态链接**二进制装上了也跑不起来（shell 脚本、静态二进制正常）。演示包 `hello-feather` 就是 shell 脚本，装完直接可执行。
- 图形界面里同样可用：`docs/screenshot-dpkg-install.png`、`docs/screenshot-dpkg-list.png` 是把桌面终端切到 `dpkg -i` / `dpkg -l` 时的截图。
- 实测（`docs/dpkg-transcript.txt`）：安装演示包 → 运行 → `dpkg -l/-L/-s` → `httpget` 从 archive.ubuntu.com 下载真实 `hello_2.10-3build1_amd64.deb`（26 KB）→ `dpkg -c` 列表 → `dpkg -i` 解包并写入数据库（含 `libc6` 依赖告警）→ `dpkg -r` 依次卸载两个包 → 列表清空 → `poweroff` 正常关机。

### 用 apk 装软件（推荐，Alpine 官方源）

`/sbin/apk` 是 Alpine 官方的 apk-tools **静态二进制**（4.6 MB，不需要 glibc、不需要 perl），配好了 Alpine v3.20 的 `main` 源，第一次装东西前先更新索引：

```sh
apk update                 # 拉 APKINDEX，实测 5525 个包可用（main 源）
apk add sqlite             # 自动装依赖：musl + ncurses + readline + sqlite
sqlite3 --version          # 3.45.3 2024-04-15 —— 真跑起来了
apk info                   # 已装包列表
apk del sqlite             # 连同依赖一起清掉
```

- 关键在 `apk add musl`：Alpine 的包都是 musl 动态链接的，装上 `musl` 就有了 `/lib/ld-musl-x86_64.so.1`，之后**包里的程序能直接执行**（这点是 dpkg 那条路做不到的，因为系统里没有 glibc）。
- 有依赖求解、有 SHA 校验和签名（`/etc/apk/keys/` 里放了 3 个 alpine-devel 公钥），`apk add` 会一次把依赖树装全。
- 装进 `/lib`、`/usr`、`/etc` 的东西都在磁盘根分区上，**重启后保留**（见第四节实测）。
- 源走 `http://`（不装 CA 证书省体积）；要换源改 `/etc/apk/repositories` 即可。想要 `community` 的包就往里再加一行 `…/v3.20/community`，但 community 索引很大，**128 MB 内存的机器 `apk update` 会被 OOM kill**，加了源请用 `-m 256` 启动。
- 图形界面里也一样能用：`docs/screenshot-apk-sqlite.png` 是桌面终端里 `apk update` → `apk add sqlite` → `sqlite3 --version` 的截图（为此也给终端模拟器补了 `ESC 7 / ESC 8` 光标保存恢复，进度条不再刷成一片）。
- 实测记录：`docs/apk-transcript.txt`（上一版 ISO）、`docs/screenshot-disk-apk-reboot.png`（磁盘版重启后 sqlite3 仍在）。

### 为什么没有 apt

apt 不是“再塞一个二进制”能解决的：它本身是 C++ 程序，要 glibc + libstdc++ + libapt-pkg + 完整版 dpkg（dpkg-deb/`dpkg` 真货要 glibc 和 perl）+ gpgv + https 支持与 CA 证书。粗算 **30–40 MB**，比整个系统还大，也和“极轻量”的目标相反。想要 apt 的世界只有一条路：把发行版整个换成 Debian/Ubuntu 的 rootfs（那就不是 Feather Linux 了）。

## 四、磁盘镜像（qcow2）

### 磁盘布局（虚拟 256 MiB）

| 偏移 | 大小 | 内容 |
|---|---|---|
| 0 | 512 B | MBR（前 440 字节是 GRUB `boot.img`） |
| 512 B | 约 1 MiB | GRUB BIOS 的 `core.img`（从 LBA 1 起） |
| 1 MiB | 238 MiB | **p1** ext4，卷标 `feather`：整个根文件系统 + `/boot`（vmlinuz、initrd.img、grub/grub.cfg） |
| 239 MiB | 16 MiB | **p2** FAT16 EFI 系统分区：`/EFI/BOOT/BOOTX64.EFI` |
| 255 MiB | 1 MiB | 尾部对齐空隙 |

### 启动链

1. **BIOS**：SeaBIOS 执行 MBR 里的 `boot.img` → 载入 `core.img`（含 `biosdisk`、`part_msdos`、`ext2` 模块，prefix 写死为 `(hd0,msdos1)/boot/grub`）→ 读根分区 `/boot/grub/grub.cfg` → 加载 `/boot/vmlinuz` 和 `/boot/initrd.img`。
2. **UEFI**：OVMF 执行 ESP 上的 `/EFI/BOOT/BOOTX64.EFI`（`grub-mkimage -O x86_64-efi`，相同 prefix，用 Ubuntu GRUB 的 `linuxefi` 模块加载内核）→ 同一个 `grub.cfg`。
3. **早期 initramfs**（1.1 MB，`src/initrd-init.sh`）：挂 `devtmpfs/proc/sys` → `modprobe virtio_blk`（IDE/SATA 的 `ata_piix`、`sd_mod` 和 `ext4` 都编译进内核了，不需要模块）→ 依次探测 `/dev/vda1 /dev/sda1 /dev/vda /dev/sda` → `mount -t ext4 -o rw` 到 `/mnt` → `exec switch_root /mnt /sbin/init`。
4. **系统的 init**（`/sbin/init`，`src/init.c`）：挂载 `/proc /sys /dev /tmp`，设置控制台与信号，后台跑 `netup`，拉起交互 shell `feather:/#`。

`grub.cfg` 有两条菜单：默认 `quiet loglevel=3`，另一条 `(verbose boot)` 显示内核日志。默认 `timeout=0` 不停留；要看详细日志，把磁盘上 `/boot/grub/grub.cfg` 的 `set timeout=0` 改大（比如 3），重启后在菜单里选。

### 运行

```bash
# 1) QEMU 从 qcow2 硬盘启动（BIOS，默认 IDE 盘 → 系统里是 /dev/sda1）
qemu-system-x86_64 -m 128 -drive file=out/feather-linux-0.1.qcow2,format=qcow2

# 2) virtio 磁盘（系统里是 /dev/vda1）
qemu-system-x86_64 -m 128 -drive file=out/feather-linux-0.1.qcow2,format=qcow2,if=virtio

# 3) UEFI 启动（OVMF 要 256 MB 内存，128 MB 时 GRUB 的 linuxefi 会报 can't allocate kernel）
qemu-system-x86_64 -m 256 -bios /usr/share/ovmf/OVMF.fd -drive file=out/feather-linux-0.1.qcow2,format=qcow2
```

- 关机用系统里的 `poweroff`（或 `reboot`），QEMU 会自己退出（实测退出码 0）。
- **文件锁注意**：QEMU 打开镜像要拿写锁，放在不支持 `fcntl` 文件锁的盘上（比如本项目的 FUSE 共享盘）会报 `Failed to get "write" lock` 然后退出。把镜像拷到本地磁盘（如 `/tmp`）再启动即可：
  ```bash
  cp out/feather-linux-0.1.qcow2 /tmp/
  qemu-system-x86_64 -m 128 -drive file=/tmp/feather-linux-0.1.qcow2,format=qcow2
  ```
  下载到自己电脑或手机存储上跑没有这个问题。
- 想“用完即弃、不改原镜像”：给 QEMU 加 `-snapshot`。想留一个干净基线：`qemu-img snapshot -c clean out/feather-linux-0.1.qcow2`，之后 `qemu-img snapshot -a clean out/feather-linux-0.1.qcow2` 回滚。
- 安卓 Termux：装好 qemu-system-x86_64 后命令一样；比 ISO 版好的是关机后改动留在 qcow2 里。
- 要更大虚拟盘：重建时指定 `DISK_MB`，如 `DISK_MB=512 ./build.sh` 生成 512 MiB 的新镜像（系统里没有 `resize2fs`/`mkfs.ext4`，不支持在线扩容）。

### 持久化实测（磁盘版）

- 写文件：`echo persisted-across-reboot > /root/persist.txt` → `poweroff` → 重新启动同一个 qcow2 → `cat /root/persist.txt` 输出 `persisted-across-reboot`（`docs/screenshot-disk-persist.png`）。
- 装软件：`apk update`（5525 个包）→ `apk add sqlite`（装 musl、ncurses-libs、readline、sqlite-libs、sqlite 共 5 个包）→ `sqlite3 --version` 输出 `3.45.3` → 冷重启后 `sqlite3 --version` 仍可用（`docs/screenshot-disk-apk-reboot.png`）。
- 空间：`df -h / /boot` 显示 `/dev/sda1` 207.0M、已用 27.4M（`docs/screenshot-disk-df.png`）；`/proc/mounts` 首行 `/dev/sda1 / ext4 rw,…`。
- virtio 盘同样通过（`/dev/vda1`）；UEFI（OVMF）启动进 shell（`docs/screenshot-disk-uefi.png`）。

## 五、目录结构

```
feather-linux/
├── cache/                    # 构建时下载的 apk-tools-static / alpine-keys（只下一次）
├── build.sh                  # 一键构建：编译 → rootfs → 模块 → apk → 早期 initramfs → 磁盘镜像 → qcow2
├── README.md
├── src/
│   ├── init.c                # 磁盘上的 /sbin/init（PID 1：挂载、控制台、信号、拉起 shell、后台 netup）
│   ├── initrd-init.sh        # 早期 initramfs 的 /init（找根分区 → mount ext4 → switch_root）
│   ├── feather_gui.c         # Framebuffer GUI 全部源码（窗口/终端/时钟/文件/系统）
│   ├── font8x16.h            # 生成的 8x16 ASCII 点阵字体（由 genfont.py 从 DejaVu Sans Mono 烘焙）
│   ├── httpget.c             # 静态 HTTP/1.0 下载器
│   ├── zstdcat.c             # 静态 zstd 解压器（给 dpkg 解 .deb 用）
│   ├── dpkg.sh               # /bin/dpkg（dpkg-lite：-i/-r/-l/-s/-L/-c）
│   ├── examples/hello-feather/  # 演示 .deb 的源码（装进 /root/examples/）
│   ├── gui.sh                # /bin/gui 启停脚本
│   ├── netup.sh              # /bin/netup 联网脚本
│   ├── udhcpc.script         # DHCP 回调脚本
│   ├── feather-info.sh       # /bin/feather-info
│   ├── profile.sh            # /etc/profile
│   ├── motd.txt              # 登录欢迎信息
│   ├── passwd / group
├── tools/
│   ├── genfont.py            # 生成 src/font8x16.h
│   └── disk-test.py          # qcow2 端到端测试（BIOS / virtio / UEFI / 持久化 / apk / GUI）
├── docs/
│   ├── screenshot-disk-shell.png       # 磁盘版启动到 shell
│   ├── screenshot-disk-df.png          # df -h：/dev/sda1 207M，已用 27.4M
│   ├── screenshot-disk-persist.png     # 冷重启后 /root/persist.txt 还在
│   ├── screenshot-disk-apk-reboot.png  # 冷重启后 sqlite3 仍可用
│   ├── screenshot-disk-gui.png         # 磁盘版桌面（终端 uname -a）
│   ├── screenshot-disk-uefi.png        # OVMF UEFI 启动进 shell
│   ├── screenshot.png / screenshot-files.png / screenshot-system.png   # 桌面截图（界面相同，沿用）
│   ├── screenshot-dpkg-*.png / screenshot-apk-sqlite.png                # 包管理截图（沿用）
│   ├── boot-transcript.txt / dpkg-transcript.txt / apk-transcript.txt   # 上一版 ISO 的实测文字记录
├── build/                    # 中间产物：disk.raw、root.fs、esp.img、core.img、initrd.img…
└── out/
    └── feather-linux-0.1.qcow2   # 最终产物：qcow2 磁盘镜像（19 MB，虚拟 256 MiB）
```

## 六、构建

在一台 Ubuntu 22.04（x86_64）机器上：

```bash
sudo apt-get install -y gcc busybox-static cpio gzip \
     e2fsprogs fdisk dosfstools mtools \
     grub-pc-bin grub-efi-amd64-bin grub-common \
     qemu-system-x86 qemu-utils \
     linux-image-virtual linux-modules-extra-5.15.0-217-generic \
     kmod curl libzstd-dev
# 可选：UEFI 测试用 OVMF
sudo apt-get install -y ovmf

cd feather-linux
./build.sh
# 或指定内核：KERNEL=/boot/vmlinuz-5.15.0-217-generic ./build.sh
# 或更大虚拟盘：DISK_MB=512 ./build.sh
```

`build.sh` 的步骤：

1. `gcc -static -Os` 编译 `init` → 装到 rootfs 的 `/sbin/init`；`gcc -O2 -static` 编译 `/bin/feather-gui`、`/bin/httpget`、`/bin/zstdcat`（后者链接 `libzstd.a`）；
2. 复制 BusyBox 并建立 263 个命令符号链接，安装 `gui`、`netup`、`dpkg`、`feather-info`、`/etc/udhcpc.script` 等；
3. 从 Alpine 镜像下载 `apk-tools-static` 与 `alpine-keys`（缓存在 `cache/`），解出静态 `apk` 到 `/sbin/apk`，写 `/etc/apk/repositories`（v3.20 main）并初始化空数据库 `/lib/apk/db`；
4. 用 `modprobe --show-depends` 递归收集 24 个 `.ko` 到 `rootfs/lib/modules/<kver>/`，`depmod -b` 生成 `modules.dep`；
5. 打**早期 initramfs**：`src/initrd-init.sh` + BusyBox + `virtio_blk.ko` → `build/initrd.img`（1.1 MB）；
6. 把内核、initramfs 和 `grub.cfg` 写进 rootfs 的 `/boot`，用 `mkfs.ext4 -d` 直接从目录生成 238 MiB ext4 镜像（`-O ^metadata_csum,^64bit`，GRUB 2.06 的 ext2 驱动读不了这两个特性），`sfdisk` 写 MBR 分区表（p1 ext4 可引导、p2 ESP）；
7. ESP 用 `mkfs.vfat` + `mcopy` 放入 `BOOTX64.EFI`（`grub-mkimage -O x86_64-efi`，模块含 `linuxefi`）；BIOS 把 `boot.img` 前 440 字节写进 MBR、把 `core.img`（含 `biosdisk`）写从 LBA 1 开始；
8. `qemu-img convert -f raw -O qcow2 -c` 压缩成 qcow2 → `out/feather-linux-0.1.qcow2`（19 MB）。

构建注意：

- rootfs 先暂存在 `/tmp/feather-stage-$$`（`FEATHER_STAGE` 可改），结束时自动清理。`mkfs.ext4 -d` 复制 xattr 要求源目录所在文件系统支持 `llistxattr`，FUSE 共享盘不行。
- 非 root 运行且 `sudo -n` 可用时，脚本会用 sudo 把暂存目录 `chown 0:0` 再 `mkfs.ext4`，使镜像内文件属主是 root。
- `qemu-img convert` 也在 `/tmp` 做完再拷回 `out/`（共享盘不支持 qemu-img/QEMU 要的文件锁）。
- 换内核版本时：`KERNEL=` 指向对应 `vmlinuz-<ver>`，并安装对应版本的 `linux-modules-extra-<ver>`；`build.sh` 会自动按该版本解析模块依赖。

## 七、自动化验证

```bash
python3 tools/disk-test.py "$PWD"                 # BIOS IDE：启动 → df → 写文件 → 重启 → 验证持久化
python3 tools/disk-test.py "$PWD" --virtio        # virtio-blk（/dev/vda1）
python3 tools/disk-test.py "$PWD" --uefi          # OVMF UEFI 启动
python3 tools/disk-test.py "$PWD" --apk --gui     # 加测 apk update/add sqlite（重启保留）+ GUI 启动/F10 回 shell
```

脚本把 `out/feather-linux-0.1.qcow2` 拷一份到 `/tmp/feather-disk-test-<iface>.qcow2` 再跑（不动交付文件），通过 QMP `screendump` 截图到 `/tmp/disk-<iface>-*.png`，用 `sendkey` 模拟键盘输入。

实测结果（磁盘版）：

- BIOS IDE（`-m 128`）：启动到 `feather:/#`；`df -h / /boot`：`/dev/sda1` 207.0M、已用 27.4M；`echo persisted-across-reboot > /root/persist.txt` → `poweroff`（QEMU 退出码 0）→ 再启动同一镜像 → 内容还在；`apk update` 5525 个包 → `apk add sqlite` → `sqlite3 --version` 3.45.3 → 重启后仍在；`gui` 桌面正常，F3/F4 开窗、F10 回到 shell。
- virtio：根设备 `/dev/vda1`，持久化通过。
- UEFI（OVMF，`-m 256`）：启动进 shell（首行 `[initramfs] root is /dev/sda1 -> switching to /sbin/init`）。

## 八、GUI 的实现要点

- **显示**：`open("/dev/fb0")` + `FBIOGET_VSCREENINFO/FSCREENINFO` + `mmap`，双缓冲（内存 back buffer 画完 `memcpy` 到显存）；bochs-drm 默认 1024×768×32bpp，`fbcon` 接管文本控制台。
- **接管/归还控制台**：`ioctl(tty, KDSETMODE, KD_GRAPHICS)` 停掉内核文字输出；退出时 `KD_TEXT` + `ESC[2J` 清屏并 `tcflush`，避免桌面期间的按键漏进 shell。
- **键盘**：读 `/dev/input/eventX`（evdev），自动选带字母键的键盘设备；内置 US 键位表（含 Shift/Ctrl 组合、F1–F10、方向键、Home/End/PgUp/PgDn/Delete）。
- **鼠标**：读 `/dev/input/mice`（PS/2 三字节协议），支持指针、点击、拖拽移动窗口；没有鼠标设备时自动退化为纯键盘操作。
- **终端窗口**：`posix_openpt` + `fork` 启动登录 shell（`/bin/sh -sh` 读 `/etc/profile`），父进程非阻塞读 master，内置 VT 解析（`\r \n \b \t`、CSI 的 `K/J/H/A/B/C/D/G/d/P/X` 等），键盘输入按需翻译成 `\r`、`\x7f`、`\x1b[A~D`、Ctrl 码写入。
- **窗口管理**：四个固定窗口（可拖动、关闭、从 Dock/Fn 重开），z-order 数组 + 焦点；全量重绘每秒一次（时钟/光标闪烁/uptime），有输入或鼠标事件时立刻重绘。

## 九、当前限制（有意保持极简）

- 只在 QEMU 里验证过：真实显卡没打包驱动，真机上大概率只能文字 shell（未实测）。
- UEFI 下 OVMF 要 256 MB 内存（128 MB 时 GRUB `linuxefi` 报 `can't allocate kernel`）；BIOS 下 128 MB 足够。
- 磁盘容量 256 MiB 固定；系统里没有 `resize2fs`，不支持在线扩容——要更大就 `DISK_MB=512 ./build.sh` 重建。
- 镜像放在不支持文件锁的共享盘/FUSE 上时，先拷到本地盘（如 `/tmp`）再交给 QEMU。
- GUI 仅支持 32bpp、≥1024×768 的线性 framebuffer，只带 bochs-drm（QEMU `-vga std`）；`vboxvideo`/`vmwgfx`/真实显卡未打包。
- 网络只有有线网卡驱动，无 Wi-Fi；`httpget` 只支持 `http://`，不支持 HTTPS/重定向/分块传输；BusyBox 自带 `wget` 在本版本有崩溃问题不要用。
- `dpkg` 是自写的 dpkg-lite：单包安装/卸载/查询，没有仓库索引、不解析依赖；系统里没有 glibc，所以 `.deb` 里的动态链接程序装上也跑不起来。要“装完能跑”请用 `apk`。
- `apk` 只能装 Alpine（musl）包，不能装 Debian/Ubuntu 包；没有 apt，也不想为 apt 再背上 30–40 MB 的 glibc + libstdc++ + libapt-pkg + gpgv。
- 无登录认证、无声音/USB 驱动。

## 十、许可证

本仓库源码（`src/`、`tools/`、`build.sh`、文档）为 **MIT**，见 [LICENSE](LICENSE)。
构建出来的镜像里打包的第三方软件各随其原许可证：Linux 内核与 BusyBox 为 GPL-2.0，GRUB 为 GPL-3.0-or-later，apk-tools 为 GPL-2.0，运行时装的 Alpine 包（musl、sqlite…）随包自带许可。

## 十一、参与

- 想加功能：优先改 `src/`（GUI 在 `feather_gui.c`，PID 1 在 `init.c`），再在 `build.sh` 里加安装步骤。
- 改了 `build.sh` 的磁盘布局/GRUB 部分，请跑一遍 `tools/disk-test.py` 的三种固件路径（BIOS / virtio / UEFI）。
- 提 issue 时请附上 `uname -a`、`df -h /` 和目标宿主环境（QEMU 版本、是否 KVM、固件类型）。

## 十二、构建产物说明

`build/`、`out/`、`cache/` 都不入库（见 `.gitignore`）：`cache/` 是构建时自动下载的 `apk-tools-static`，`build/` 是中间镜像（约 500 MB），`out/` 是最终 qcow2。要发布新版本，把 `out/*.qcow2` 传到 GitHub Releases 即可，不要 commit 进仓库（每次重建都会新增 19 MB 历史）。