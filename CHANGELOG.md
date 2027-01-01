# Changelog

## 0.1.1 — 2027-01-01

镜像的**内容**没有变，仍然是 0.1 那块盘（qcow2 19,913,216 字节，sha256 `e5a91fdba297d432df033dcf9e1d4953a0aec01f8969846ce5a784e0fd3912bd`；本次另加了同一块盘的 vmdk 封装）。这一版动的主要是仓库本身：

- README 补上镜像的下载入口：一行 `curl` 加 sha256，之前只写"见 Releases"，没有链接，新访客找不到文件。
- GUI 章节补三张界面截图（整机首屏、Files 窗口、System 窗口），仓库里的 12 张截图现在全部在 README 中有引用。
- 新增本文件。
- Release `v0.1` 追加 VMDK 封装 `feather-linux-0.1.vmdk`（30,081,024 字节，sha256 `6b448155…7e4cdd`）：和 qcow2 是同一块盘，`qemu-img compare` 逐簇验证内容一致；VMware / VirtualBox 可以直接打开，README 补了对应步骤。
- 新增 ISO 安装介质 `feather-linux-0.1-installer.iso`（40,093,696 字节，sha256 `447821d0…de54a`）：`grub-mkrescue` 生成的 BIOS/UEFI 双引导混合镜像，也可以 `dd` 到 U 盘。引导后列出磁盘、确认一次，就把同一块盘逐字节写入所选设备——装完的盘与 qcow2 `cmp` 逐字节相同（QEMU 下实测）。构建脚本 `tools/make-iso.sh`，安装器 `tools/installer-init.sh`。
- `v0.1` 标签仍指向修正作者之前的那个提交 `2ff5357`，因此 Release 页显示落后 `main` 一个提交，贡献者列表里挂着一个无关账号（`feather Derek Featherstone`）。修正只需移动标签指针、不动任何文件，资产不受影响：`git tag -f v0.1 f639eb5 && git push -f origin v0.1`。

## 0.1 — 2026-12-26

首个版本，磁盘镜像版：qcow2 19 MB（虚拟 256 MiB），Linux 5.15 + BusyBox + 自写 `init` + 自写 framebuffer GUI，BIOS 与 UEFI 均可启动，根文件系统在 ext4 上、改动可持久化。

- 内核 Linux 5.15 LTS，24 个 `.ko`，只带有线与显示需要的驱动
- initramfs 1.1 MB，只负责找到根分区、挂载、`switch_root`
- `dpkg`（装单个 `.deb`）与 `apk`（Alpine 官方源，在线解依赖）
- `httpget`、`netup`、`feather-info` 等自带小工具，无 systemd、无 Xorg
