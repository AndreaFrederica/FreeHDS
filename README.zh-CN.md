# FreeHDS · full

FreeHDS 是 OWON HDS 系列手持示波器的开源固件，集成双通道示波器、万用表和 S 型号的信号发生器。本分支包含数学通道、任意波形播放、可选的 FPGA 设计，以及采用 **V4 分区布局的通用引导程序（UBL）**。

[仪器使用指南](docs/user-guide.md) · [V4 首板与恢复指南](docs/ubl/11-bringup-guide.md) · [验证报告](docs/ubl/10-test-report.md) · [SCPI 命令](docs/scpi.md)

> [!WARNING]
> **V4 首次安装会替换原厂 Bootloader 和当前应用。** 安装中断可能需要拆机通过 SWD 恢复。先保存同一台仪器的完整备份，确保探针和供电可靠。V3 的网页刷写器、安装包和更新命令不能用于 V4。实验固件可能导致设备无法启动或测量结果异常，使用者需自行承担风险。

[English](README.md) · [上游 FreeHDS](https://github.com/jlpoltrack/FreeHDS) · [SPI1 双槽实验说明](docs/ubl/12-spi1-ab.md)

## 与上游的差异

以 [c8c3ddc](https://github.com/jlpoltrack/FreeHDS/tree/c8c3ddcc17aa6e5be18fa67b688cba1339e2267f) 为比较基线。以下容量只针对 HDS272S VE。本分支还包含数学通道和扩展的任意波形功能。

| 项目 | 上游 V3 | V4 SPI0（已上机） | V4 SPI1 A/B（实验） |
|---|---|---|---|
| 复位入口 | 原厂 BL → V3 Stage 0 | 自研 Stage 0 | 支持 SPI1 的新 Stage 0 |
| Loader | 内部两个 32 KiB 槽 | 内部运行区 40 KiB，数据 Flash 保存候选与备份 | FPGA Flash 尾部两个 40 KiB 槽，内部 40 KiB 运行区 |
| APP | 382 KiB 含前导页 | 450 KiB | 原生 450 KiB，上游包仍受 V3 大小限制 |
| 安装上游 APP | 上游更新器 | 不支持 | 本分支更新器加 `--upstream`，已仿真验证 0.26.0 和上游源码构建的 0.27.0 |

V37 实验版把 Stage 0 的代码限制在 6 KiB，保留 8 KiB 分区和原有 Stage 1 地址。Stage 1 通过 SCPI 提供 BIOS 功能，`:UBL:BIOS?` 返回当前有效的镜像格式。支持原生 V4、上游 V3，以及[同机原厂 V8.6.4 备份](docs/ubl/02-stock-app-compatibility.md)。仅有一个 APP 区，安装会替换现有应用。暂不支持原厂 `.upp` 封装。

**V37 启动前 FPGA 选择** 所有启动入口均在跳转前检查 APP 兼容性。已测上游 V3 和本分支 V4 均支持 Map 1，自研扩展版仍是 Map 1。FreeHDS 也可以使用原厂驱动。OWON V8.6.4 只按原厂环境支持。在 F3 硬件页按右键，检查正在运行的 FPGA、两个镜像槽及原厂校验范围。符合条件时可以临时重载原厂镜像。普通自研 Primary 加原厂 Golden 的组合仍不能直接启动原厂 APP。[适用条件与模拟验证](docs/ubl/08-fpga-recovery.md)。

**图形 BIOS** 按住 F1 开机，松开后用 F1 至 F4 切换启动、固件、硬件和恢复页。上下键选择，PLAY 执行，BACK 返回启动页。屏幕使用内置英文字体。详见[按键说明与仿真截图](docs/ubl/12-spi1-ab.md)。

**已安装的 V29 不能通过单独更新 Loader 迁到 SPI1 A/B。** 实验版需要匹配的 Stage 0，现有 SWD 工具拒绝安装实验包。下文默认指 SPI0 版。实验版的[构建、启动选择和限制](docs/ubl/12-spi1-ab.md)单独说明。

## 先确认设备布局

Git 分支 `full` 和 CMake 预设 `full` 同名。预设选择应用功能和外部字库。**新构建目录默认使用 V3**，只有显式设置 `-DUBL=ve`、`vg` 或 `at` 才构建 V4。不同布局请使用独立的构建目录。

| 当前设备 | 要做的事 | 对应入口 |
|---|---|---|
| 原厂系统 | 了解机型支持与首次备份 | [机型列表](docs/models.md) · [SWD 接线](docs/hardware/README.md#connecting-to-the-mcu-swd) |
| FreeHDS V3 | 保留原厂引导和双 Loader 槽，更新应用 | [V3 安装与恢复](docs/install-recovery.md) · [V3 更新器](tools/oscupdate.py) |
| HDS272S V3，512 KiB | 评估迁移到 V4 | [同机备份与 SWD 预检](docs/ubl/11-bringup-guide.md) |
| 已安装 V4 | 检查或更新 APP、Loader | [V4 更新器](tools/ublupdate.py) · [协议与确认流程](docs/ubl/07-update-protocol.md) |

同一台 HDS272S 迁移前后都可能显示 FreeHDS 0.26.0 和 Loader V29。进入 Loader 后查询 `:LOAD:LAY?`，返回值第三项是布局号。VE 的 V4 正常响应为 `0800C800,460800,4,0`。无法确定布局时先停止写入。

## 硬件验证范围

| V4 配置 | 目标 | 当前证据 |
|---|---|---|
| `ve` | GD32F303，512 KiB | 一台 HDS272S 从 V3 经 SWD 迁移成功。整片回读一致，核心复位后进入 APP，FPGA 就绪，主循环和 LCD 帧计数持续增加 |
| `vg` | GD32F303，1 MiB | 构建和仿真通过，尚未实机验证 |
| `at` | AT32F403A，1 MiB | 实验性移植，仿真复用 GD32 外设模型，尚未实机验证，见 [AT32 移植说明](docs/ubl/09-at32-porting.md) |

VE 仍需验证完整断电冷启动、USB 救援、实机回滚和测量精度。原厂 HDS272S V8.6.4 APP 仅在指定备份和模拟环境中验证过引导，依赖匹配的设备记录与 FPGA 内容。V4 只保留一个 APP 区，不能在原厂 APP 和 FreeHDS 之间直接切换。详见[原厂兼容条件](docs/ubl/02-stock-app-compatibility.md)。

原有 V3 项目覆盖 HDS25、HDS242 和 HDS272 系列，具体板型和实测范围见[机型说明](docs/models.md)。HDS2102、HDS2202 使用不同 ADC，不支持安装。

## 仪器功能

| 双通道示波器与 UART 解码 | 万用表 |
|---|---|
| ![示波器](docs/images/scope-decode.png) | ![万用表](docs/images/meter.png) |
| ![信号发生器](docs/images/gen.png) | ![设置菜单](docs/images/menu-root.png) |

以上为 HDS242S 运行 FreeHDS 0.26.0 的界面示例。

- **示波器**支持触发、光标、自动测量、滚动显示和 UART、I²C、SPI、CAN 等协议解码。在 **F4 → Analyze → MATH** 中可叠加 FFT、双通道加减、平均或包络。数学通道与协议解码共用工作内存，同一时间只能启用一项。查看[数学通道操作](docs/user-guide.md#math-channel-on-the-scope)。
- **万用表**支持电压、电流、电阻、通断、二极管、电容和频率测量，以及读数保持、相对值、趋势记录和限值报警。
- **信号发生器**支持正弦、方波、脉冲、斜坡、三角波和 AWG2 任意波形。AWG2 最多 8192 点，AWG3 定时序列需要匹配的 FPGA 设计。开机时输出关闭。
- **连接与存储**支持 USB SCPI、截图盘、AWG 文件盘和串口。安装 ESP32-C3 桥接板后可通过 BLE 控制。日常操作可用 [主机工具](tools/host/) 或 [OpenOSC Panel](docs/panel.md)。界面与命令设计参考 [OpenOSC](https://github.com/bve/OpenOSC)。

## FPGA 与应用固件

FPGA 负责采集、触发和波形绘制。MCU 识别正在运行的 FPGA 设计并绘制其余界面。可选的 [FreeHDS FPGA 设计](gateware/) 提供深存储、分段采集、余辉和更多触发方式。下图展示原厂与自研设计的差异，具体板型实测见[台架记录](docs/gateware-bench.md)。

![原厂与 FreeHDS FPGA 设计对比](docs/images/gateware-vs-stock.svg)

MCU 迁移工具不会安装 FPGA 镜像。菜单中恢复原厂 FPGA 只影响 FPGA，不能恢复原厂 MCU 引导程序或应用。操作前阅读 [FPGA 安装与恢复](docs/gateware.md)。

## V4 存储布局

HDS272S VE 将 V3 的两个内部 Loader 槽改为单个常驻 Loader，APP 空间从 382 KiB 增至 **450 KiB**。以下地址均为起始地址。

| MCU 地址 | 大小 | 内容 |
|---|---:|---|
| `0x08000000` | 8 KiB | Stage 0，复位入口和 Loader 恢复逻辑 |
| `0x08002000` | 40 KiB | 常驻 Loader，包含末尾 CRC |
| `0x0800C000` | 2 KiB | APP 提交记录 |
| `0x0800C800` | 450 KiB | 一个应用镜像 |
| `0x0807D000` | 12 KiB | 保留原机升级标志、设备记录和校准数据 |

V4 从外部数据 Flash 的旧日志尾部预留 96 KiB，区间为 `[0x67F000, 0x697000)`，供事务记录、Loader 暂存、备份和预留空间使用。若已有日志或 FAT 分配，请先导出并检查。工具不会自动搬移日志。其他容量见[完整分区表](docs/ubl/04-flash-layout.md)。

## 构建与离线验包

在仓库根目录使用 CMake 3.25+、Arm GNU Toolchain 15.3.Rel2 和 Python 3。下面是 Linux 或 WSL 下的 VE 构建，依赖和 CMSIS 下载说明见[开发指南](docs/development.md)。

```sh
cmake --preset full -G "Unix Makefiles" -DUBL=ve -B build-ve
cmake --build build-ve -j8
python3 tools/ublupdate.py ve build-ve/loader.ubl
python3 tools/ublupdate.py ve build-ve/app.bin
```

最后两条命令只检查文件。核对 `build-ve/partitions.txt` 中的型号和地址，保留配套的 `stage0.bin`、`loader.ubl`、`app.commit` 和 `app.bin`。不要直接刷入 `loader.bin`。外部字库 `ui-font.bin` 单独管理。

## 安装、更新与恢复

### 从 V3 迁移到 V4

当前 [SWD 工具](tools/ubl_swd.py) 仅适配已核对的 HDS272S_1、512 KiB、V3 启动向量和 KiraLive CMSIS-DAP。断开所有测量线和输出线，使用仪器自身供电。按[首板指南](docs/ubl/11-bringup-guide.md)准备当前设备的双读备份，包括 MCU、选项字节、数据 Flash 和 FPGA Flash。原厂历史备份不能代表当前 V3 状态。

将 `BACKUP` 换成备份目录。以下命令均不连接探针，分别检查备份、生成安装与恢复计划，并用 Tcl 模型演练写入边界。

```sh
python3 tools/re/backup.py --check BACKUP
python3 tools/ubl_swd.py BACKUP --build build-ve
python3 tools/ubl_swd.py BACKUP --restore-v3
python3 tests/ubl_swd_model.py BACKUP
```

实际写入需显式指定对应方向的计划摘要，详见[首板指南](docs/ubl/11-bringup-guide.md)。任一阶段断电都可能需要 SWD 恢复。恢复 V3 仅还原 MCU 代码，无法撤回外部存储变化。

### 已安装 V4 的设备

- **更新 APP** 时保留相邻的 `app.commit`。确认布局和型号匹配后，给上面的 APP 验包命令加上 `--apply` 才会通过 USB 更新。更新中断后可尝试按住 F1 开机进入 Loader，再重传完整包。
- **更新 Loader** 时使用更高版本的 `loader.ubl`，构建时显式递增 `LOADER_VERSION`。主机在试运行阶段核对设备与版本并确认。更新时只连接一台仪器，保持供电和 USB 连接。详见[更新协议](docs/ubl/07-update-protocol.md)和[掉电恢复](docs/ubl/06-power-loss-recovery.md)。
- **无法进入 Loader** 时，Stage 0 自身没有 USB。如果内部 Loader 和外部备份均不可用，需要 SWD。请保留同机备份和探针。

## 更多资料

- [UBL 文档目录](docs/ubl/) · [启动架构](docs/ubl/05-boot-architecture.md) · [硬件兼容性](docs/ubl/03-hardware-compatibility.md)
- [仪器操作](docs/user-guide.md) · [SCPI](docs/scpi.md) · [BLE 桥接](docs/bridge-ota.md) · [开发与测试](docs/development.md)
- [FPGA 设计](docs/gateware-design.md) · [寄存器](docs/gateware-registers.md) · [固件接口](docs/gateware-firmware.md) · [硬件研究](docs/re/)
- [V3 引导与更新](docs/loader-and-updates.md) · [V3 网页刷写器](docs/web-flasher.md) · [更新历史](CHANGELOG.md)

## License

GPL-3.0 ([LICENSE](LICENSE)), except `bridge/` (the BLE bridge's ESP32-C3 firmware), which keeps its
MIT licence ([bridge/LICENSE](bridge/LICENSE)), and the few files of `flasher/` taken from Fyfar's OpenOSC Panel, MIT
under its author's notice (marked in their first line; [flasher/LICENSE](flasher/LICENSE)). Third-party: ARM's CMSIS Core headers (Apache-2.0, fetched at build
time) and the X11 misc-fixed fonts (public domain) behind the loader's fonts. The UI text is Adobe's Helvetica and Symbol
bitmaps from X11 (Copyright Adobe Systems and Digital Equipment Corporation, permissive licence in
`src/ui/COPYING-AdobeHelvetica.txt`); the meter's unit is IBM Plex Sans (SIL Open Font License 1.1,
`src/ui/OFL-IBMPlexSans.txt`); both are turned into C bitmaps by `tools/ui_fonts.py`. No OpenOSC firmware code is copied.
