# SPI1 A/B · 实验性 HDS272S VE 配置

[English overview](../../README.md#experimental-spi1-ab-and-upstream-applications) · [中文首页](../../README.zh-CN.md)

## V47 正常启动和恢复

通过 SWD 安装新版 Stage 0。单独更新 full.ubl 只更新 BIOS 和 U 盘模块。内部 0x08001800 至 0x08001FFF 的 2 KiB 页可追加 128 条记录。Stage 0 和 Loader 均为 V47 或更新版本、最近记录中的 CRC 和反码匹配、没有待处理标记且内部 Loader 完整时，Stage 0 直接交接，不访问 SPI1，也不写状态页。Stage 1 仍校验 APP 和所需 FPGA 镜像。

外部 SPI1 日志仍负责升级和回滚。在发布 INSTALL 之前先使当前快速启动记录失效。首次安装、记录不匹配或写入中断时，Stage 0 查询外部日志。首次正常启动、确认或回滚完成后再记录有效 CRC，页满时才回收。旧版 Loader 继续走外部日志路径。

## V37 的启动分工

Stage 0 负责复位、事务恢复和交接。VE 实测 3704 B，4 KiB 与 6 KiB 链接结果逐字节相同。采用 6 KiB 上限，末尾留空 2 KiB，保持 4 KiB 保护粒度和既有分区。Stage 1 实测 37160 B，负责图形菜单、SCPI、校验、更新和选择入口。正常开机直接启动有效 APP。菜单使用内置英文字体，不依赖外部字库。

按住 F1 开机，进入后松开。上下键选择，PLAY 执行，BACK 返回启动页。

| F1 启动 | F2 固件 |
|---|---|
| ![上游入口选择](../images/bios-upstream.png) | ![原生固件信息](../images/bios-firmware.png) |
| F3 硬件 | F4 恢复 |
| ![硬件检测](../images/bios-hardware.png) | ![恢复工具](../images/bios-recovery.png) |

- F1 只列出当前有效镜像的入口，启动时再次校验。上游可选前导页或应用向量。选项仅当次有效。
- F2 显示格式、入口、字节数、CRC32 和 SPI1 事务记录指向的槽。记录不代表已重新校验该外部槽。首次备份前可显示 No active record。
- F3 读 MCU ID、内部 Flash 容量、FPGA 标识、SPI1 JEDEC ID 和 USB 配置状态。PLAY 重新检测，右键进入 [FPGA 检查与临时重载](08-fpga-recovery.md)。Ready / other 表示 FPGA 已就绪但没有识别到 FreeHDS 标识。
- F4 支持校验 APP、校验内部 BIOS、通过 Stage 0 重新进入救援。没有手动擦写或还原入口。实际上传使用主机工具。

传输中禁用菜单操作。V42 起，试运行可在屏幕上按 PLAY 确认，也可通过 WinUSB 工具确认。若 FPGA 未就绪仍可使用串口，按键松开后再按 F1 可无屏启动有效应用。

查询 `:UBL:BIOS?` 返回 HDS272S,VE,SPI1-AB 和 FREEHDS_V4、UPSTREAM_V3、OWON864、OWON882、OPENHDS30469525 或 INVALID。V39 支持[同机 V8.6.4 备份与指定升级包](02-stock-app-compatibility.md)，原厂和 OpenHDS 入口为 0800C800。所有格式共用一个 APP 区。

## 两个槽和一个运行区

只在启用 `-DUBL=ve -DUBL_SPI1_AB=ON` 时生效。主板的 GD32F303 不能把 SPI1 上的 GD25Q16 当作指令存储器。两个外部槽保存两个版本，MCU 里只有一个固定执行地址。例子中，第一次更新把内部 V32 保存到 A，V33 直接写入 B，校验完才由 Stage 0 把差异页写回内部。试运行得到确认后，下次直接更新 A。正常启动只检查事务与内部镜像，无需重写内部页。

| 位置 | 半开区间 | 容量 | 用途 |
|---|---|---:|---|
| MCU | `[0x08002000,0x0800C000)` | 40 KiB | Loader 运行区，复用 V4 既有分区 |
| SPI1 | `[0x000000,0x0C0000)` | 768 KiB | FPGA Primary，A/B 更新不得写入 |
| SPI1 | `[0x0D0000,0x190000)` | 768 KiB | FPGA Golden，A/B 更新不得写入 |
| SPI1 | `[0x190000,0x192000)` | 8 KiB | 两个交替提交的 4 KiB 事务扇区 |
| SPI1 | `[0x192000,0x19C000)` | 40 KiB | Loader A |
| SPI1 | `[0x19C000,0x1A6000)` | 40 KiB | Loader B |
| SPI1 | `[0x1A6000,0x1A9000)` | 12 KiB | [BIOS U 盘模块](13-bios-disk.md) A，使用前 8448 字节 |
| SPI1 | `[0x1A9000,0x1AC000)` | 12 KiB | U 盘模块 B，使用前 8448 字节 |
| SPI1 | `[0x1AC000,0x200000)` | 336 KiB | 未分配 |

事务区与 A/B 槽共使用 SPI1 尾部 88 KiB。V42 起配套的 U 盘模块各预留三个扇区，跟随同一个事务记录切换。首次申请先检查 JEDEC 和空白区。没有有效事务时只允许空白区初始化。两个槽的版本和 CRC 由镜像与事务记录校验，CRC 不提供签名认证。未确认的试运行重启后回退，已确认槽可修复损坏的内部运行副本。首次成功保存之前没有外部备份，读不到有效记录或有效镜像时仍可能需要 SWD。

现有 V29 采用 SPI0 保存事务。SPI1 版的 Stage 0、Loader 标记和事务格式均有变化，不能单独替换 Loader。原生 V4 APP 仍按缩短后的日志区构建。上游 V3 APP 可使用完整的 1175 个日志扇区，因此从旧 SPI0 方案迁移之前必须先处理旧事务，切回旧架构也要重新检查日志尾部。已在一台 HDS272S VE 上完成专用 SWD 迁移，仓库中的 `tools/ubl_swd.py` 仍只支持旧的 SPI0 目标。V3 和原生 V4 切换前请导出测量日志，两者日志环长度不同。

## 直接使用上游 APP 文件

```sh
cmake --preset full -G "Unix Makefiles" -B build-preboot -DUBL=ve -DUBL_SPI1_AB=ON -DLOADER_VERSION=42
cmake --build build-preboot -j8
python3 tools/ublupdate.py ve build-preboot/full.ubl
python3 tools/ublupdate.py ve path/to/app.bin --upstream
```

最后一条只离线验证。仅支持可信来源、带 OSLP 前导页及 OSAT 标记的 512 KiB V3 主程序。主机在原文件之前加一个 2 KiB 返回页，整份原文件从 `0x0800D000` 起原样保存。Loader 校验提交记录、CRC、入口、标签和返回页后跳到 `0x0800D800`。上游发起 `:SYST:LOAD` 时，返回页转交 Stage 0。返回页没有 OSS0 标记，上游 v0.26.0 的槽管理器因此不维护旧双槽。不能据此保证未来所有上游版本都兼容。导入操作不安装上游字库，使用外置字体的构建需要另行核对字库。不要使用上游安装包或网页刷写器改写 UBL。

进入实验 Loader 后，通过 SCPI 查询 `:UBL:BOOT?`。原生包显示 `0800C800`，上游包显示 `0800D800,0800D000`。执行 `:UBL:BOOT 0800D800` 或 `:UBL:BOOT 0800D000` 可一次性选择该上游镜像的向量表或前导页。两者最终启动同一 APP。只允许当前有效提交对应的入口，不开放任意 PC，也不持久化启动顺序。Stage 0 始终先处理恢复，Loader 负责交互。

## 测试边界

`tests/test_ubl_ab.c` 在模拟 Flash 上检查 A/B 轮换、写入中断和回滚。`tests/ubl_spi1_lab.py` 需要独立的 HDS272S Unicorn 模型、上游 v0.26.0 原文件及可选的 V38 同配置 Loader。使用另一个构建目录并将 LOADER_VERSION 改为 38 可生成试运行镜像。

```sh
python3 tests/ubl_menu_lab.py ../hds272s/simulator build-preboot
python3 tests/ubl_spi1_lab.py ../hds272s/simulator build-preboot path/to/freehds-v0.27.0.bin
python3 tests/ubl_spi1_lab.py ../hds272s/simulator build-preboot path/to/freehds-v0.26.0.bin build-preboot-trial/loader.bin
```

已对 v0.26.0 文件和从上游 c8c3ddc 未修改源码构建的 0.27.0 分别进行完整主机传输与 ARM 启动测试。传输通过 Python 客户端连接 C 语言 SCPI 模型，启动测试单独预装对应字节。两个版本均进入首帧、返回 Loader、拒绝校准区地址并通过前导页再次启动。v0.26.0 用例还在 ARM 模型中通过虚拟串口将 V37 更新至 V38，重写 4 个内部页。主机测试另覆盖 1962 个 A/B 写入中断点与撕裂组合。

~~~sh
python3 tests/ubl_bios_transfer.py build-ubl-host-linux/test_ubl_transport_ab build-preboot BACKUP path/to/upstream.bin
python3 tests/ubl_bios_lab.py ../hds272s/simulator build-preboot BACKUP
~~~

第一项通过模拟设备记录测试三种格式的传输。第二项使用同机备份验证原厂启动和 Golden 单字节变化时的拒绝路径。仅使用本地备份，仓库不分发原厂固件。

仿真加速用于等待总线稳定的周期计数器。测试涵盖首帧、返回、非法地址拒绝、前导页启动、串口传输 V38、确认和邻区保护。尚未验证冷启动时 FPGA 释放引脚的时序、SPI1 总线竞争、真实掉电和 USB 枚举。固定等待时间不能证明总线空闲。

## V40 验证记录

一台 HDS272S VE 已从 V29 SPI0 迁移到 V40 SPI1 A/B，写入后回读 SPI1 尾部 448 KiB 和 MCU 全部 512 KiB。内核复位后原生 V4 APP 主循环运行，FPGA 就绪。另用 V40 重跑上游 0.26.0 和 0.27.0 的 ARM 仿真，均显示首帧、返回 BIOS，并从 V3 前导页再次启动。上游 APP 的实机验证仍待完成。
