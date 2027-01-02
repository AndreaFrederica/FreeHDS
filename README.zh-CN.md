# FreeHDS · full

[English](README.md) · [上游 FreeHDS](https://github.com/jlpoltrack/FreeHDS) · [仪器使用指南](docs/user-guide.md) · [SCPI](docs/scpi.md) · [开发与测试](docs/development.md)

FreeHDS 为 OWON 手持仪器提供双通道示波器、万用表和信号发生器（S 型号）功能。**full 分支重写了引导流程、Flash 分区分配、启动镜像选择和升级恢复逻辑**，同时扩展了数学通道和任意波形功能。新版引导主要面向配备 512 KiB MCU Flash 的 **HDS272S VE**。

**可以启动上游 FreeHDS 镜像吗？可以。** V4 SPI1 A/B BIOS 能导入适配 512 KiB 机型、带 V3 前导页的上游 `app.bin`，无需重新编译。上游 0.26.0 和 0.27.0 已在 ARM 仿真中启动。原生 V4 主程序已在一台 HDS272S 上实机启动。[查看上游镜像导入方法](#启动上游-freehds-镜像)。

> [!WARNING]
> 首次安装 V4 会替换现有引导程序和主程序。操作前请断开测量线和输出，双读并比对同一台仪器的 MCU、选项字节和两颗外部 Flash，保留 SWD 恢复条件。安装中断可能需要 SWD 救援。实验固件的测量精度仍需验证。

## 与上游的差异

[上游 V3 基线](https://github.com/jlpoltrack/FreeHDS/tree/c8c3ddcc17aa6e5be18fa67b688cba1339e2267f) 保留 OWON 引导程序，两个 Loader 槽都在 MCU 内部。full 的 V4 SPI1 A/B 方案从复位入口接管启动，把两份 BIOS 镜像移到外部 SPI1 Flash，给原生主程序多留出 **68 KiB**。

| HDS272S VE | 上游 V3 | full · V4 SPI1 A/B |
|---|---|---|
| 上电流程 | OWON → V3 Stage 0 → Loader → APP | UBL Stage 0 → Stage 1 BIOS → 校验通过的 APP |
| 引导程序存储 | 内部两个 32 KiB 槽 | 外部两个 40 KiB 槽，内部一个 40 KiB 执行区 |
| 主程序容量 | 382 KiB，含 V3 前导页 | 原生 V4 为 450 KiB，导入 V3 时仍受原布局限制 |
| 主程序向量表 | `0x0800D800` | 原生 V4 位于 `0x0800C800`，上游 V3 位于 `0x0800D800` |
| 升级工具 | `tools/oscupdate.py` | 与布局匹配的 `tools/ublupdate.py` |
| FPGA 兼容性 | 由 APP 驱动处理 | Stage 1 在交接前检查 APP 与 FPGA，按需加载原厂逻辑 |

**A/B 双槽用于 BIOS，主程序只有一个槽。** 安装上游 APP 会替换当前 APP。切回 full 时需要重新安装原生包。主程序写入期间断电，可能需要在 BIOS 中重新上传。

## 进入和使用 BIOS

**按住 F1 开机**，或在原生 SPI1 A/B 主程序的示波器、万用表、信号发生器模式下进入 **Settings → System → Reboot to BIOS**。按 F1 确认，F4 取消。确认后将结束测量并关闭信号源输出。

正常开机时，Stage 0 检查并启动 BIOS，BIOS 校验主程序、检查 FPGA，然后把控制权交给 APP。**日常测量无需进入 BIOS**。如果 APP 无法启动，仍可按住 F1 开机检查或重新安装 APP。

| 想做什么 | 在 BIOS 中操作 |
|---|---|
| 启动当前 APP | **F1 Boot** → 上下键选择入口 → PLAY。选择仅本次有效。导入 V3 后，两个入口指向同一份 APP。 |
| 确认安装了哪个版本 | **F2 Firmware** 查看格式、入口、长度、CRC 和 BIOS 更新状态。按 PLAY 重新校验 APP。 |
| 查看正在运行的 FPGA | **F3 Hardware** 查看运行标识。按右键扫描 Primary 和 Golden。槽位 CRC 反映存储内容，当前运行的逻辑可能来自另一个槽。 |
| 排查启动失败 | **F4 Recovery** → 上下键选择校验 APP 或内部 BIOS → PLAY。APP 校验失败时可重新上传匹配的包。 |

### 用 USB 更新 BIOS 或 APP

以下操作适用于已经安装 **VE SPI1 A/B V42+** 的仪器。首次从原厂或 V3 迁移请先看[安装与恢复](#安装更新与恢复)。更新前断开测量线和输出，保持供电。

| 要安装的内容 | 复制到 BIOS U 盘根目录的文件 | 安装后会改变什么 |
|---|---|---|
| 更高版本的 BIOS | 单个 `full.ubl` | BIOS 核心和配套 U 盘模块一起更新，保留 Stage 0 和当前 APP。 |
| 原生 V4 或上游 V3 APP | `APP.BIN` 和 `VERIFY.OK` | 替换唯一的 APP。上游镜像需要先用 `--upstream` 转换。 |
| 受支持的 OWON / OpenHDS 升级包 | `SCOPE.UPP` 和 `VERIFY.OK` | 只安装 MCU 主程序，保留 FPGA Flash 和现有引导。需要这台仪器的原厂备份。 |

1. 按[U 盘指南](docs/ubl/13-bios-disk.md)用 `tools/ubl_disk.py` 准备 APP 或 UPP。裸 BIN 和 UPP 会被拒绝。更新 BIOS 可直接使用 `full.ubl`。
2. 按 **F4 → 右键** 打开实验性 U 盘，一次只复制表中一组文件。在电脑上安全弹出。若电脑已移除磁盘但 BIOS 仍在等待，V44 起可再按右键确认。
3. 屏幕显示 **Ejected** 后按 **PLAY** 校验并安装。安装前可按 BACK 取消。
4. **仅更新 BIOS 时**，松开 PLAY，等待新版试运行页面，60 秒内再按一次 PLAY 保留新版。按 BACK 或超时将回退 BIOS 和 U 盘模块。APP 写入中断需要重新上传，无法通过 BIOS 回退恢复旧 APP。

U 盘临时借用 SPI0 空闲扇区，避开测量记录。空间不足时可用 [WinUSB 更新工具](tools/ublupdate.py)。如果 BIOS 本身无法进入，请检查是否已安装支持 [Stage 0 USB 救援](#stage-0-usb-救援实验性)的版本，否则需要 SWD。

## V4 存储布局

Stage 0 负责校验 BIOS 和处理升级恢复。Stage 1 在 MCU 内部运行，检查 APP 和 FPGA 的兼容性，再把控制权交给主程序。正常开机会自动启动有效的 APP，交接后 BIOS 不再运行。

| MCU 地址范围，右端不含 | 容量 | 用途 |
|---|---:|---|
| `0x08000000–0x08001800` | 6 KiB | Stage 0 代码 |
| `0x08001800–0x08002000` | 2 KiB | V47 SPI1 A/B 启动状态 |
| `0x08002000–0x0800C000` | 40 KiB | Stage 1 BIOS 执行区，含 CRC |
| `0x0800C000–0x0800C800` | 2 KiB | APP 提交记录页 |
| `0x0800C800–0x0807D000` | 450 KiB | 当前安装的 APP |
| `0x0807D000–0x08080000` | 12 KiB | 保留设备记录和校准数据 |

第一次更新 BIOS 时，先把当前可用版本保存到外部 A 槽，再把新版写入 B 槽。后续更新直接写入非活动槽。Stage 0 将有变化的页复制到内部执行区。试运行若未得到确认，下次启动会回退。Stage 0 可选启用 WinUSB 救援，U 盘升级由 Stage 1 提供。详见 [SPI1 分区与恢复测试](docs/ubl/12-spi1-ab.md)。

## 启动上游 FreeHDS 镜像

在 BIOS 中查询 `*IDN?`，确认返回值包含 `SPI1-AB`，再确认 `:LOAD:LAY?` 的第三个字段为 `4`。准备上游发布的 V3 主程序文件，先运行离线检查。请勿使用整机安装镜像，也不要用上游 V3 网页刷写器覆盖 V4 引导。

```sh
python3 tools/ublupdate.py ve path/to/upstream/app.bin --upstream
```

工具会检查 OSLP 前导页、OSAT 标记、长度和向量表，然后在原文件前加一页 2 KiB 的返回代码。

| 地址 | 导入上游 APP 后的作用 |
|---|---|
| `0x0800C800` | 新增返回页。上游执行 `:SYST:LOAD` 时经此页回到 Stage 0，再进入 BIOS。 |
| `0x0800D000` | 上游原文件起点。整个文件逐字节保留，可选择从前导页启动。 |
| `0x0800D800` | 上游主程序的原始向量表，也是 BIOS 默认启动入口。 |

两个入口都启动同一份 APP。确认设备布局匹配且已备份后，才在上面的命令末尾加 `--apply` 实际安装。V3 和 V4 的测量日志环长度不同，切换前请导出日志。外置字库需要单独核对。未来上游格式如有变化，需重新验证。

| V40 识别上游 V3 主程序 | 原生 V4 的 System 菜单 |
|---|---|
| ![上游主程序和前导页入口](docs/images/v40-upstream.png) | ![重启进入 BIOS](docs/images/v40-reboot.png) |

## 启动前自动切换 FPGA（OWON / OpenHDS）

从 V41 起，HDS272S VE 的 Stage 1 BIOS 会在启动 APP 前运行 FPGA 兼容补丁。可以把 FreeHDS 逻辑保留在 Primary，把原厂逻辑备份在 Golden。启动受支持的原厂或 OpenHDS 主程序时，BIOS 会按需临时加载原厂逻辑，无需手动进入 F3，也无需每次重刷 FPGA Flash。

| 准备启动的 APP | BIOS 如何处理当前 FPGA |
|---|---|
| 原生 FreeHDS V4、已测试的上游 V3 0.26.0 和 0.27.0 | 这些 APP 均声明支持 Map 1。若正在运行 FreeHDS Map 1，则继续使用。若原厂逻辑已就绪，则使用原厂驱动。 |
| OWON V8.6.4、V8.8.2 和 OpenHDS HDS272S V8 Build 30469525 | 核对同机记录和已知 SPI1 布局。若正在运行 FreeHDS Map 1，则从校验通过的原厂槽重载。自研 Primary 配原厂 Golden 时选择 Golden。 |

切换 FPGA 时保留 APP 原始字节，只改变 FPGA 当前运行的配置。校验失败、FreeHDS 映射未知或重载超时，BIOS 会停止交接。V3 和 V4 表示 MCU 存储布局，不能据此判断 FPGA 版本。

**V48 切回 FreeHDS Primary**　运行原厂逻辑时，按 F3 → 右键扫描。如果 BIOS 识别出已知的 FreeHDS Primary 和原厂 Golden 组合，再按右键进入确认页。BACK 取消，PLAY 复核布局并关机。手动开机时按住 F1 可在 BIOS 查看当前 FPGA。启动 OWON 或 OpenHDS 时可能再次自动加载原厂逻辑。目前尚未验证原厂逻辑可用的热重载命令，因此这里采用冷启动。

**大容量 MCU 双系统规划**　当前 512 KiB 机型只保留一套 APP。后续若支持能同时容纳两套 APP 的 MCU，计划让用户在 BIOS 中选择 FreeHDS 或 OWON / OpenHDS，并根据所选系统调整 FPGA 加载流程。届时会验证能否在启动 FreeHDS 前自动切回自研 Primary，省去手动断电。

自动切换已在 ARM 仿真中测试，实机重载时序仍待验证。详见[已验证的 FPGA 布局和切换条件](docs/ubl/08-fpga-recovery.md)与[原厂 APP 兼容范围](docs/ubl/02-stock-app-compatibility.md)。

## 构建与离线验包

分支和 CMake 预设都叫 `full`。预设负责选择 APP 功能和字体，**全新构建默认仍是 V3**。要构建 VE SPI1 A/B 版本，请显式指定以下参数。需要 CMake 3.25+、Arm GNU Toolchain 15.3.Rel2 和 Python 3。

```sh
cmake --preset full -B build-v47 -DUBL=ve -DUBL_SPI1_AB=ON -DLOADER_VERSION=47
cmake --build build-v47 --target ubl_images -j8
python3 tools/ublupdate.py ve build-v47/full.ubl
python3 tools/ublupdate.py ve build-v47/app.bin
```

以上命令仅构建和离线验包。请将 `app.commit` 与 `app.bin` 放在同一目录。更新 BIOS 使用包含 U 盘模块的 `full.ubl`，另行保留外置字库 `ui-font.bin`。BIOS U 盘默认内置 [UPP 流式解析器](src/loader/upp.c)。请按[U 盘升级指南](docs/ubl/13-bios-disk.md)为目标仪器准备 SCOPE.UPP 和 VERIFY.OK。

## Stage 0 USB 救援（实验性）

**仅适用于 VE SPI1 A/B，默认关闭，救援入口和 USB 传输尚未实机验证。** 在上面的 CMake 配置命令末尾加上 `-DSTAGE_USB_RESCUE=ON`，再构建 `ubl_images`。设备必须已通过 SWD 安装带救援功能的 `stage0.bin`。日常更新 `full.ubl` 不会替换 Stage 0。请保留 SWD 恢复条件。

1. 按住 **SAVE + SYSTEM** 开机，进入后松开。正常恢复流程返回 `STOP` 时也会自动进入救援。用 USB 数据线连接电脑，设备使用 WinUSB 控制端点 EP0（`1209:0003`），不会出现 U 盘。
2. 运行 `python3 tools/ubl_rescue.py build-v47/full.ubl` 离线验包。确认使用可信的本机兼容固件后，安装 PyUSB 和 libusb，在命令末尾加 `--apply` 才会写入。写入期间保持供电，成功后松开救援按键并重新开机。
3. [救援程序](boot/rescue.c) 先在 SRAM 中收齐 40 KiB Loader 核心，检查镜像头和 CRC32，再写入内部 Flash、读回比对并重置 A/B 记录。**即使传入完整包，也不会修复 `loader.disk`。** 磁盘模块不匹配时，U 盘功能仍可能不可用。若外部记录重置失败，旧镜像可能在下次启动时恢复。

V47 启用 USB 救援后，Stage 0 占用 5849 B，距 6 KiB 上限还有 295 B，静态 RAM 占用 40968 B（Arch WSL，Arm GCC 15.3.1）。通过 SWD 安装新版 Stage 0 后，已确认且 CRC 匹配的 BIOS 可跳过 Stage 0 的 SPI1 探测。Stage 1 仍会检查 FPGA。[离线测试](tests/ubl_rescue.c) 覆盖分包、异常输入、写入失败和镜像恢复。USB 枚举、按键和断电恢复仍需实机验证。

## 安装、更新与恢复

| 当前设备 | 下一步 |
|---|---|
| 原厂系统或上游 V3 | 先阅读[机型列表](docs/models.md)、[SWD 接线](docs/hardware/README.md#connecting-to-the-mcu-swd)和 [V3 安装指南](docs/install-recovery.md)。安装 V4 需要单独迁移。 |
| V4 SPI0，包括 V29 | SPI1 A/B 使用不同的 Stage 0，单刷 Loader 无法迁移。[ubl_swd.py](tools/ubl_swd.py) 仅适用于早期 V3 → SPI0 流程，会拒绝 SPI1 包。 |
| V4 SPI1 A/B V42+ | 使用匹配的 UBL 工具。BIOS 只接受更高版本，试运行可按 PLAY 确认或由 WinUSB 工具确认。请保持供电和 USB 连接。参阅[首板与恢复指南](docs/ubl/11-bringup-guide.md)。 |

[OWON 和 OpenHDS 兼容实验](docs/ubl/02-stock-app-compatibility.md) 仅覆盖已审计的部分 V8 镜像，需要同机记录和匹配的 FPGA 内容。导入 APP 不会恢复原厂引导程序。通过 U 盘导入时还需按[操作说明](docs/ubl/13-bios-disk.md)准备校验文件。

## 硬件验证范围

### V47 启动耗时

在同一台 HDS272S VE 上保持 BIOS 和 FPGA Flash 布局不变，只更换 APP 和对应的提交记录。从 SWD 内核复位开始计时，到 VTOR 指向 APP 入口 0x0800C800 为止。数据不含断电冷启动和 APP 自身的界面初始化。

| APP | 安装后首次复位 | 再次复位 |
|---|---:|---:|
| FreeHDS V4 | 157 ms | 138 ms |
| OpenHDS 30469525 | 3170 ms | 3165 ms |
| OWON V8.6.4 | 3169 ms | 3184 ms |

另一次 OWON 实机采样显示，Stage 1 **读取并校验 1600 KiB SPI1 Flash 用了约 3 秒**。OpenHDS 也走这段检查。只有满足切换条件才会重载 FPGA，重载耗时尚未单独测量。详见[采样方法和数据](docs/ubl/08-fpga-recovery.md#v47-spi1-trace)。

### 其他测试和限制

- **V43 实机验证**已通过 SWD 安装启用 USB 救援的 Stage 0、BIOS 和配套 U 盘模块。HDS272S VE 的 512 KiB MCU 回读一致，内核复位后原有 APP 正常运行，帧计数递增，FPGA 就绪。本次测试覆盖正常启动路径。
- **一台 HDS272S VE 实机**已通过 SWD 从 V29 SPI0 迁移到 V40 SPI1 A/B。512 KiB 整片读回一致，末尾 12 KiB 保持不变。内核复位后原生 APP 在 `0x0800C800` 运行，主循环计数持续增加，FPGA 报告就绪。
- **ARM 仿真**已验证上游 0.26.0 和 0.27.0 显示首帧、返回 V40 BIOS，再经前导页启动。原生 APP 的三个仪器模式均通过重启菜单测试。
- **仍需实机验证**的项目包括上游 APP 启动、断电冷启动、掉电回退、U 盘升级和测量精度。VG、AT 的适用范围见[硬件兼容性](docs/ubl/03-hardware-compatibility.md)。

## 仪器功能

| 双通道示波器与 UART 解码 | 万用表 |
|---|---|
| ![示波器](docs/images/scope-decode.png) | ![万用表](docs/images/meter.png) |
| ![信号发生器](docs/images/gen.png) | ![设置菜单](docs/images/menu-root.png) |

以上为 HDS242S 运行 FreeHDS 0.26.0 的界面示例。

- **示波器**支持触发、光标、自动测量、滚动显示和协议解码。在主波形页**长按 CH1/2** 打开数学通道，**长按 Measure** 可选 8 个常用公式。F4 工具里可加 M2。原厂 GD32 支持两路逐点计算、停止后对齐、功率分析、R1～R4 参考比较、CSV 导出和 512～4096 点 FFT。频谱上可选择 P1～P5，时域和 FFT 各可固定四项读数到主波形页。数学通道与协议解码共用工作内存，同一时间只能启用一项。查看[中文操作指南](docs/math.zh-CN.md)和 [MATH1 命令](docs/math-scpi.md)。
- **万用表**支持电压、电流、电阻、通断、二极管、电容和频率测量，以及读数保持、相对值、趋势记录和限值报警。
- **信号发生器**支持正弦、方波、脉冲、斜坡、三角波和 AWG2 任意波形。AWG2 最多 8192 点，AWG3 定时序列需要匹配的 FPGA 设计。开机时输出关闭。
- **连接与存储**支持 USB SCPI、截图盘、AWG 文件盘和串口。安装 ESP32-C3 桥接板后可通过 BLE 控制。日常操作可用 [主机工具](tools/host/) 或 [OpenOSC Panel](docs/panel.md)。界面与命令设计参考 [OpenOSC](https://github.com/bve/OpenOSC)。

## FPGA 与应用固件

FPGA 负责采集、触发和波形绘制。MCU 识别正在运行的 FPGA 设计并绘制其余界面。可选的 [FreeHDS FPGA 设计](gateware/) 提供深存储、分段采集、余辉和更多触发方式。下图展示原厂与自研设计的差异，具体板型实测见[台架记录](docs/gateware-bench.md)。

![原厂与 FreeHDS FPGA 设计对比](docs/images/gateware-vs-stock.svg)

MCU 迁移工具不会安装 FPGA 镜像。菜单中恢复原厂 FPGA 只影响 FPGA，不能恢复原厂 MCU 引导程序或应用。操作前阅读 [FPGA 安装与恢复](docs/gateware.md)。

## TODO

- [ ] 在大容量 MCU 上设计双 APP 分区和 BIOS 启动菜单，验证两个方向的 FPGA 切换，重点测试从原厂逻辑切回 FreeHDS Primary。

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
