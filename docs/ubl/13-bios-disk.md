# Stage 1 USB recovery disk / BIOS U 盘升级

Experimental VE SPI1 A/B V42+. Paired updates have been exercised in simulation. USB enumeration and disk updates still require hardware testing. Upstream V3 and the V29 SPI0 loader do not provide this feature. The BIOS remains in charge of the panel, keys, flash policies and application handoff. Disk updates preserve Stage 0 and the APP link address.

## Enter BIOS from the APP / 从主程序进入 BIOS

On SPI1 A/B builds, open Settings → System → Reboot to BIOS in scope, meter or generator mode. F1 confirms and F4 cancels. The APP checks the BIOS CRC, flushes settings and turns off generator output before handing control to Stage 0. The existing SCPI command is `:SYSTem:LOADer`.

示波器、万用表和信号发生器模式均可按 SYSTEM，进入 System → Reboot to BIOS。按 F1 确认或 F4 取消。确认后会中断测量并关闭信号源输出。若仪器正忙或 BIOS 校验失败，主程序会保留当前界面并提示原因。

## Build and storage

```sh
cmake -S . -B build-v44 -DCMAKE_TOOLCHAIN_FILE=cmake/arm-none-eabi.cmake -DCMAKE_BUILD_TYPE=Release -DUBL=ve -DUBL_SPI1_AB=ON -DLOADER_VERSION=44
cmake --build build-v44 --target ubl_images -j8
```

The [streaming reader](../../src/loader/upp.c) builds with the BIOS disk by default. Set `-DUBL_DISK_UPP=OFF` to omit it. The host still prepares VERIFY.OK using the original backup of the target instrument. The linker places the USB mass storage engine, staging code and optional reader in one RAM section. The disk image must match the exact loader build. For a fresh installation with an empty journal, provision the core and its matching `loader.disk` at SPI1 offset 0x1A6000 (A). An existing journal must match the installed core and slot. V40/V41 prototypes need separate initial provisioning. Never flash the combined update or ELF as a flat MCU image.

The 49,664-byte `full.ubl` contains a 40,960-byte core, an 8,448-byte disk module and a 256-byte footer. The footer contains DSK2, version and both lengths as little-endian words, 236 zero bytes and CRC32 of all preceding bytes. The core embeds the module CRC at offset 264. Stage 1 checks both images before committing the inactive slot. Stage 0 installs changed core pages. The trial BIOS checks the matching module again on confirmation. CRC detects corruption only. Use trusted packages.

## Workflow

Prepare a new local directory with one of these commands. For UPP use the original backup of this unit. Keep all device-specific files private.

```sh
python tools/ubl_disk.py build-v44/app.bin prepared-v4
python tools/ubl_disk.py upstream/app.bin prepared-v3 --upstream
python tools/ubl_disk.py Scope.upp prepared-upp --backup /path/to/original-backup
python tools/ubl_disk.py newer/full.ubl prepared-bios
```

Choose F4 → RIGHT. Copy the contents of one prepared directory to the disk root, eject on the host and press PLAY after the BIOS reports ejection. BACK cancels. A USB disconnect or a quiet period cannot trigger installation. Automatic detection uses SCSI START STOP UNIT with LoEj. On V44+, if the host has already ejected the disk but the BIOS is still waiting, press RIGHT again. This disconnects the USB disk and enables PLAY. If USB is busy, wait and retry RIGHT. Never use RIGHT in place of flushing and ejecting on the host. USB switches from WinUSB to MSC and UART command handling pauses. The BIOS restores the command interfaces on exit. For a BIOS update, after restart release PLAY and press it again on the trial screen within 60 seconds. BACK or timeout restores both previous components. WinUSB users can instead run `python tools/ublupdate.py ve newer/full.ubl --apply` for automatic confirmation on a V42+ system.

V42 及以上版本可直接把新版 `full.ubl` 单独复制到根目录，无需改名。在电脑上安全弹出。如果电脑已移除设备，但屏幕仍显示 `Eject on computer when done`，V44 起可再按一次右方向键手动确认。传输忙时请稍等再按，切勿在复制过程中使用。确认后 USB 磁盘断开，屏幕显示 `Ejected`，此时按 PLAY 校验并安装，松开按键，在新版试运行页 60 秒内再按 PLAY 确认。BACK 或超时将回退两个组件。旧样机需要先单独部署新版 BIOS 和对应模块。

The disk accepts APP.BIN plus VERIFY.OK, SCOPE.UPP plus VERIFY.OK, or a single paired .UBL file (full.ubl or the helper’s LOADER.UBL). The helper verifies the V4 commit, wraps V3, or performs the existing UPP release and unit audit. The 16-byte record carries integrity information, not a signature. UPP uses the existing stock FPGA compatibility checks and installs only the MCU payload. No FPGA programming. A single APP slot means loss of power during installation can require recovery even though a partial upload cannot commit an APP.

## 日志与内存

进入 F4 → 右键后，串口命令队列所在的 RAM 用来执行 BIOS 自带的磁盘功能，8 KiB 接收窗口用于 FAT、扇区和写入缓冲。屏幕持续保留。按 BACK 取消，弹出后按 PLAY 校验并安装。原厂包和 FreeHDS 主程序需要同时复制工具生成的 VERIFY.OK。只拖入裸 UPP 或 BIN 会被拒绝。

SPI0 在 [0x200000, 0x67F000) 内动态借用 366 个 4 KiB 扇区，共 1464 KiB，提供 1280 KiB 数据容量。只选原厂 FAT 空闲且全 FF 的扇区，排除测量记录。每块保留 512 B 存放归属标记，另外 7 个逻辑扇区供主机写入。退出时只清理本次写过且标记和 FAT 复核通过的块。断电丢弃传输，下次打开时遇到完整标记可回收，破损标记跳过。空间不足时使用原有命令升级。未永久缩小日志区。

## Verification

The host target `test_ubl_upp_reader` checks short and malformed input without external files. Pass local UPP paths as arguments to test 127-byte and 512-byte chunks, a damaged payload and trailing data. Keep device backups and vendor packages outside Git.

The host test tests/ubl_disk.c exercises BOT and the production installer against fake storage. tests/ubl_disk_lab.py runs the linked ARM code with accelerated SPI0 reads and checks bad overlay rejection, repeated entry, UART return and APP launch. The lab does not model Windows USB enumeration, physical flash timing or actual power cuts.

`tests/ubl_pair_lab.py` starts from the INSTALL journal on a simulated board and exercises PLAY, BACK and an accelerated timeout. `tests/ubl_pair_host.py` runs the WinUSB command protocol over a pipe with a lost acknowledgement.
