# FPGA 更新与无屏恢复

SPI1 主控可直接操作独立 2 MiB NOR，见 src/spi1_hw.c、fpgaflash.c。Primary 为 [000000,0C0000)，Golden 为 [0D0000,190000)。每槽 786432 B。V8.6.4 样本 Primary CRC32 为 E9967213，与 src/gwinstall.h 的 GWI_STOCK_CRC 相同。Golden 全 FF，所以这台备份当前没有可用的 Golden 回退。

- FreeHDS APP 保留 gateware.c、gwstore.c、gwinstall.c、gwauto.c 和 tools/gateware.py 的现有流程。首次使用需校验原厂 Primary、留存 Golden、验证回写，再安装经主机检查的 gateware。保留原有分段写入顺序和失败重试约束。
- SPI0 版 Loader 不初始化 LCD。SPI1 A/B 版从 V33 开始支持 LCD 菜单。:UBL:PROBE? 返回十进制 JEDEC，匹配 C84015 时异步计算 Golden CRC。:UBL:FPGA? 返回状态、任务、最近一次完成的 CRC 是否吻合。状态 0/1/2/3/4 分别表示空闲、执行、接收、完成、失败。CRC 任务为 1，恢复为 3。探测失败时不能使用先前的状态作为本次结果。
- :UBL:GOLD 是写操作。仅在无其他任务且非演练时接受。ff_restore 会重新核对 JEDEC、Golden 内容和镜像头，验证通过才擦写 Primary。ff_poll 分步处理，任务接受不代表完成。先擦首扇区、最后写首部，异常退出后可用完整 Golden 重试。Golden 空白或损坏时拒绝恢复。没有跳过 Golden 校验的救援写入口。
- SPI0 版 Stage 0 不访问 SPI1，SPI1 A/B 版 Stage 0 在恢复时从 SPI1 尾部读取事务和备份。SPI 字节轮询有上限，擦除有超时，原厂准入路径给 SPI1 CRC 约 6 秒。原生 APP 的 fpga_wait_ready 设有超时。原厂 APP 自己的等待在跳转后无法由 UBL 接管。

特别注意，Golden 与原厂 APP 启动校验覆盖区重叠。即使把 Primary 恢复成出厂内容，也不能认为原厂 APP 的组合 CRC 自动恢复。见第 02 篇。

## V41 双槽自动选择

适用 HDS272S VE SPI1 A/B。主机仍需出厂 V8.6.4 备份。BIOS 在上传前、提交时、启动前核对 APP 对应条件。自动启动、按键和 SCPI 共用启动路径。F3 → 右键显示当前逻辑、Primary、Golden、原厂窗口 CRC 和可用原厂槽。读取信息及预检不发出重载指令。

| Primary | Primary CRC | 原厂窗口 CRC | 启动 OWON / OpenHDS 使用 |
|---|---|---|---|
| 原厂，未备份 | E9967213 | BE5BE167 | Primary |
| 原厂，已备份 | E9967213 | B2918367 | Primary |
| BC9D5AAF | 8401B3F3 | C128A57D | Golden |
| BC9D5AA5 | AA7FAF90 | DFC03FC6 | Golden |
| 8B14DC21 | 962C698A | 873BECE5 | Golden |

双槽布局还须完整校验 Golden 的 768 KiB，CRC 为 E9967213。新构建需要独立核对后加入 boot/stock.c。仅有版本字符串或 Map 1 标识不足以证明镜像正确。启动请求只在识别到 FreeHDS Map 1 时触发。BIOS 再次读取所选槽，验证整槽和镜像头，释放 SPI1，发出一次重载请求。等待就绪且 FreeHDS 标识消失。超时或校验失败留在 BIOS。Ready / other 不能独立证明正在运行的 FPGA 身份。已就绪且没有 FreeHDS 标识时不会向它发送 FreeHDS 重载命令。

APP 保持逐字节原样，保留对完整 0x177000 字节窗口的 CRC。无需 FPB 表，OpenHDS A05 已使用原厂栈顶以上全部 536 字节。BIOS 识别已知布局切换时的联合 CRC，继续校验同机末区其余 12284 字节。BC9D5AAF 配原厂 Golden 时，V8.6.4、V8.8.2、OpenHDS 30469525 分别为 AF918810、3C19AA5B、3A1FBA3E。CRC 用于检测损坏。BIOS 不改写 FPGA 槽和设备记录，APP 自身可以更新记录。切回自研 Primary 通常要完全断电再开机。当前 512 KiB MCU 只有一个 APP 槽。

**后续双系统设计（尚未实现）**　若后续支持容量足够的 MCU，计划让 FreeHDS 与 OWON 或 OpenHDS 同时驻留，由 BIOS 按用户选择的 APP 决定启动前加载哪套 FPGA 逻辑。届时会调整现有补丁，重点验证从原厂逻辑切回自研 Primary 的路径。增加 MCU Flash 可以容纳两套 APP，能否免断电切回仍取决于硬件提供的 FPGA 重配置方式。

复现双槽 ARM 仿真时，运行 python tests/ubl_upp_lab.py SIM BUILD BACKUP IMAGE.fpga dual OWON.upp OPENHDS.upp。可将 dual 换为 warm、failed、bad-primary 或 bad-golden。也可将 IMAGE.fpga 和模式替换为同机的双槽备份目录。模拟器加速 SPI 读取，模拟 FPGA 标识及重载响应。未验证实机配置时序。V41 的 U 盘模块需单独部署。V42 起使用 [full.ubl 整包更新 BIOS 和 U 盘模块](13-bios-disk.md)。

## V37 运行时 FPGA 检查与临时重载（历史行为）

仅针对 HDS272S VE 的 SPI1 A/B 版。Stage 1 的 src/loader/fpga_patch.c 通过现有 FPGA 配置接口请求重新加载，既不修改原厂 APP，也不擦写 SPI1 或设备记录。Stage 0 和主程序与 V33 的二进制一致。

### 为何加载 Golden 仍不足以启动原厂 APP

1. 运行中的寄存器映射取决于 FPGA SRAM。自研设计用 0x00、0x04 返回 FH、DS，0x05 为映射版本。原厂增益在 0x58、耦合在 0x29，自研设计用 0x61。自研输出还要求 0x0C、0x0D 分组使能。见 [寄存器表](../gateware-registers.md)。FreeHDS 在 src/scope_hw.c 选择对应驱动，不能假设原厂 APP 具备自研驱动。
2. BIOS 根据 SPI1 存储内容独立检查原厂环境。HDS272S V8.6.4 的校验窗口是 [0,0x177000)，与 Golden 的前 0xA7000（668 KiB）重叠。原厂 APP 内存在校验与记录更新相关代码，见[兼容边界](02-stock-app-compatibility.md)。未证明原厂每次开机都会拒绝不同 CRC。已证实的是 BIOS 会在交接前拒绝不匹配的窗口。

同机备份在内存中的对照实验，APP 与 Primary 完全相同。

| SPI1 布局 | Primary CRC | Golden CRC | 窗口 CRC | APP 与窗口组合 CRC |
|---|---|---|---|---|
| 出厂备份，Golden 全 FF | E9967213 | 4CAA8647 | BE5BE167 | D0E2CC0A |
| 只将 Primary 复制到 Golden | E9967213 | E9967213 | B2918367 | DC28AE0A |

### 跳入 APP 前的选择

自动开机、PLAY、无屏 F1、:LOAD:RUN 和 :UBL:BOOT 在校验后都经 src/loader/loader.c 的 launch_app 调用 patch_prepare_app。查询格式和地址不会发出重载命令。重载失败后会清除一次性启动请求，留在 BIOS 供重试。

| 已验证的 APP | 当前为 FreeHDS Map 1 | 当前为原厂 FPGA |
|---|---|---|
| 带 FPGA-MAP:1 的 FreeHDS | 复用当前基础版或扩展版 | 沿用原厂驱动，不能热切到自研版 |
| 未声明 Map 1 的 FreeHDS | 优先尝试已验证的原厂 Primary，其次 Golden | 沿用原厂驱动 |
| OWON V8.6.4 | 仅当原厂环境通过完整准入时重载原厂 Primary | 原厂环境校验通过后交接 |

V3、V4 描述 MCU 布局。已测上游 0.26.0、0.27.0 及原生 V4 都带有 FPGA-MAP:1。检测限于已提交长度，标记仅用于兼容性选择。基础和扩展逻辑的 VERSION 均为 1。扩展功能依据 src/gen.c 检查 0x0F 的位 15（排除全 1），依据 src/scope_hw_fh.c 检查 0x98 是否为 0x534D。F3 显示检测结果。两项均存在也不能证明某个特定构建。未知 FreeHDS 映射版本留在 BIOS。无 READY 时保留 FreeHDS 的无屏救援能力，禁止原厂启动。

### 操作和限制

V48 在 F3 扫描结果为 Ready / other 且 Primary、Golden 和原厂窗口 CRC 符合已知双镜像组合时提供切回 FreeHDS 的选项。再次按右键，BACK 取消，PLAY 重新扫描。确认方向和布局仍有效后，BIOS 释放 PA1 电源保持信号。手动开机时按住 F1 可检查 Primary，直接启动 OWON 或 OpenHDS 可能再次加载 Golden。[ARM 测试](../../tests/ubl_switch_lab.py) 依次接收模拟器目录、构建目录和含 BC9D5AAF 与原厂 Golden 的 SPI1 备份文件。测试覆盖取消、方向变化、两槽损坏、PA1 写入和 Golden 重载命令。实际掉电和上电配置仍需实机验证。

- F1 开机后选择 F3，按右键开始只读扫描，PLAY 重扫。绿色槽 CRC 表示匹配已知原厂内容，不能证明它正在运行。Ready / other 只表示就绪且未识别为 FreeHDS。扫描超过 15 秒会退出。
- 正在运行 FreeHDS map v1 且找到原厂镜像时，右键进入二次确认，BACK 取消，PLAY 确认。优先选择原厂 Primary，其次 Golden。重新读取整槽、校验 CRC 和镜像头后释放 SPI1，再写入重载地址和命令，经过 Stage 0 返回 BIOS。命令本身不能证明重载成功。检查运行标识和原厂环境后再决定是否启动。
- 通过任一入口启动已安装的 OWON864 时，只有 APP、同机记录、完整 SPI1 窗口匹配，且当前临时运行 FreeHDS 映射时才自动请求重载原厂 Primary。V47 从请求发出起最多等待 2 秒，只有 READY 连续为 1 且 FreeHDS 标识持续消失 20 ms 才继续。失败留在 BIOS，不循环尝试。仅查询、进入 F1 救援及上传预检不触发重载。
- 未知原厂逻辑有无反向重载命令，也没有确认 MCU 到 PROGRAMN 的连接。自研镜像保存在 Primary 时，通常需要完整断电开机才会重新加载。FreeHDS 仍按实际运行映射选择驱动。APP 仍是单槽。现有硬件没有实现两个 APP 各自配套 FPGA 的双向自动切换。

| 模拟非原厂 Primary 与原厂 Golden | 手动确认 |
|---|---|
| ![测试槽布局](../images/patch-golden.png) | ![临时重载确认](../images/patch-confirm.png) |

### V47 SPI1 trace

在 HDS272S VE 上使用 V47 的 loader.elf 定位 src/fpgaflash.c 的 F.st.done 和 F.st.total。通过 SWD 在内核运行时读取这两个字段和 VTOR。以下是 OWON V8.6.4 的一次独立复位，时间来自主机，采样间隔约 15 ms。不同构建的 RAM 地址可能不同。

| 复位后 | 实测状态 |
|---:|---|
| 105 ms | VTOR 指向 Stage 1 |
| 136 ms | 尚未开始扫描 |
| 151 ms | 已处理 1280 / 1638400 字节 |
| 3143 ms | 已处理 1633280 / 1638400 字节 |
| 3158 ms | VTOR 指向 APP |

194 个扫描样本的进度单调递增。OWON 和 OpenHDS 从 update_image_ok 进入 stock_ready，通过 ff_layout_crc 一次读取 0x000000 至 0x18FFFF，同时计算 Primary、原厂窗口和 Golden 的 CRC。SPI1 时钟为 7.5 MHz，仅传输数据的理论下限约为 1.75 秒。实测约 3 秒包含 SPI 访问、轮询与 CRC 运算，未分别测量各项耗时。此后仅在需要从 FreeHDS Map 1 切换时，patch_prepare_app 才会重新校验目标槽并请求重载。该次采样没有出现第二次整槽扫描。OpenHDS 只测了交接时间。

### V47 按就绪状态等待 FPGA

正常启动时 Stage 0 不访问 FPGA 或 SPI1。需要恢复时，Stage 0 等 READY 稳定约 5 ms 后检查 SPI1 忙位和 JEDEC ID。失败后释放总线并重新等待稳定，最多探测 40 次，整个探测的时间预算为 2 秒。Stage 1 的就绪检查也要求连续稳定约 5 ms。READY 是寄存器读数，无法单独证明配置总线空闲或镜像正确，仍需检查 SPI1 和镜像 CRC。

### V45 启动时等待 FPGA 和 SPI1

进入 BIOS 时最多等待 1500 ms，FPGA 报告 READY 后才探测 SPI1。首次探测失败时，BIOS 在链路空闲且没有存储任务时每 500 ms 重新探测。识别 OWON 或 OpenHDS 时，如果 SPI1 校验任务暂时无法启动，最多重试 1000 ms。已读出的 CRC 不匹配仍会拒绝启动。

在 F2 Firmware 页面，`SPI1 flash not ready` 表示读取尚未成功。SPI1 恢复后 BIOS 会重新校验，也可以按 PLAY 手动复查。电脑通过 `:UBL:BIOS?` 发起的检查也会同步到页面。`No active record` 表示可读取日志但没有活动记录，与 `Unavailable` 不同。

[ARM 模拟测试](../../tests/ubl_ready_lab.py) 使用模拟器目录、构建目录、双槽 FPGA 备份目录和装有 OpenHDS 30469525 的快照目录。测试覆盖延迟就绪、SPI1 不可用后恢复、Golden 损坏和面板同步。实机冷启动和复位时序仍需验证。

### 验证范围

tests/ubl_patch_lab.py 依次接收模拟器目录、构建目录和同机备份目录。无第四参数时用合成的非原厂 Primary 测试取消、Golden 命令、返回救援和存储不变。第四参数可选 auto、failed、mismatch，分别测试自动重载、重载未响应、校验范围改变。另用 play、run、boot、retry 验证按键、两种 SCPI 请求和失败重试。map1、extended、wrong-map 和 legacy 分别模拟基础版、扩展版、未知映射和无标记的测试镜像。ARM 运行实际 BIOS，模拟器在寄存器层模拟重载响应，未验证 FPGA 配置波形、真实时序、模拟前端或冷启动。CRC 只用于匹配，不认证镜像来源。
