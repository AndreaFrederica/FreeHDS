# FPGA 更新与无屏恢复

SPI1 主控可直接操作独立 2 MiB NOR，见 src/spi1_hw.c、fpgaflash.c。Primary 为 [000000,0C0000)，Golden 为 [0D0000,190000)。每槽 786432 B。V8.6.4 样本 Primary CRC32 为 E9967213，与 src/gwinstall.h 的 GWI_STOCK_CRC 相同。Golden 全 FF，所以这台备份当前没有可用的 Golden 回退。

- FreeHDS APP 保留 gateware.c、gwstore.c、gwinstall.c、gwauto.c 和 tools/gateware.py 的现有流程。首次使用需校验原厂 Primary、留存 Golden、验证回写，再安装经主机检查的 gateware。保留原有分段写入顺序和失败重试约束。
- SPI0 版 Loader 不初始化 LCD。SPI1 A/B 版从 V33 开始支持 LCD 菜单。:UBL:PROBE? 返回十进制 JEDEC，匹配 C84015 时异步计算 Golden CRC。:UBL:FPGA? 返回状态、任务、最近一次完成的 CRC 是否吻合。状态 0/1/2/3/4 分别表示空闲、执行、接收、完成、失败。CRC 任务为 1，恢复为 3。探测失败时不能使用先前的状态作为本次结果。
- :UBL:GOLD 是写操作。仅在无其他任务且非演练时接受。ff_restore 会重新核对 JEDEC、Golden 内容和镜像头，验证通过才擦写 Primary。ff_poll 分步处理，任务接受不代表完成。先擦首扇区、最后写首部，异常退出后可用完整 Golden 重试。Golden 空白或损坏时拒绝恢复。没有跳过 Golden 校验的救援写入口。
- SPI0 版 Stage 0 不访问 SPI1，SPI1 A/B 版 Stage 0 从 SPI1 尾部读取事务和备份。SPI 字节轮询有上限，擦除有超时，原厂准入路径给 SPI1 CRC 约 6 秒。原生 APP 的 fpga_wait_ready 设有超时。原厂 APP 自己的等待在跳转后无法由 UBL 接管。

特别注意，Golden 与原厂 APP 启动校验覆盖区重叠。即使把 Primary 恢复成出厂内容，也不能认为原厂 APP 的组合 CRC 自动恢复。见第 02 篇。

## V37 运行时 FPGA 检查与临时重载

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

- F1 开机后选择 F3，按右键开始只读扫描，PLAY 重扫。绿色槽 CRC 表示匹配已知原厂内容，不能证明它正在运行。Ready / other 只表示就绪且未识别为 FreeHDS。扫描超过 15 秒会退出。
- 正在运行 FreeHDS map v1 且找到原厂镜像时，右键进入二次确认，BACK 取消，PLAY 确认。优先选择原厂 Primary，其次 Golden。重新读取整槽、校验 CRC 和镜像头后释放 SPI1，再写入重载地址和命令，经过 Stage 0 返回 BIOS。命令本身不能证明重载成功。检查运行标识和原厂环境后再决定是否启动。
- 通过任一入口启动已安装的 OWON864 时，只有 APP、同机记录、完整 SPI1 窗口匹配，且当前临时运行 FreeHDS 映射时才自动请求重载原厂 Primary。等待 500 ms，再等待最多 1500 ms 就绪，连续 20 ms 检查 READY 和标识。失败留在 BIOS，不循环尝试。仅查询、进入 F1 救援及上传预检不触发重载。
- 未知原厂逻辑有无反向重载命令，也没有确认 MCU 到 PROGRAMN 的连接。自研镜像保存在 Primary 时，通常需要完整断电开机才会重新加载。FreeHDS 仍按实际运行映射选择驱动。APP 仍是单槽。现有硬件没有实现两个 APP 各自配套 FPGA 的双向自动切换。

| 模拟非原厂 Primary 与原厂 Golden | 手动确认 |
|---|---|
| ![测试槽布局](../images/patch-golden.png) | ![临时重载确认](../images/patch-confirm.png) |

### 验证范围

tests/ubl_patch_lab.py 依次接收模拟器目录、构建目录和同机备份目录。无第四参数时用合成的非原厂 Primary 测试取消、Golden 命令、返回救援和存储不变。第四参数可选 auto、failed、mismatch，分别测试自动重载、重载未响应、校验范围改变。另用 play、run、boot、retry 验证按键、两种 SCPI 请求和失败重试。map1、extended、wrong-map 和 legacy 分别模拟基础版、扩展版、未知映射和无标记的测试镜像。ARM 运行实际 BIOS，模拟器在寄存器层模拟重载响应，未验证 FPGA 配置波形、真实时序、模拟前端或冷启动。CRC 只用于匹配，不认证镜像来源。
