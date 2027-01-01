# UBL 验证报告

## 构建和空间

基线提交 bc9d5aa84d4418c2d193ff00285287b93c12eb1d，Arch WSL，Arm GNU Toolchain 15.3.Rel2，arm-none-eabi-gcc 15.3.1，CMake full，Unix Makefiles。下表使用 BIN 字节数。Loader 分区占用还包括 FF 补齐和 CRC，部署文件固定 40960 B。可用 RAM 是在前 64 KiB 内扣除 4096 B 栈和 16 B 邮箱后的链接余量。

|配置|Stage0|Loader|APP|APP 余量|快区结束|快区余量|RAM 余量|
|---|---:|---:|---:|---:|---|---:|---:|
|V3 512 KiB|2040|2 × 24056|388460|2708|0803EA24|5596|676|
|ve|3596|23324|360156|100644|0803D88C|10100|744|
|vg|3648|23096|360156|618788|0803E08C|8052|744|
|at|3644|23016|359276|619668|080149C4|46652|744|

V3 Stage0 的 TEXT 为 1292 B，BIN 包含布局填充。V3 APP 的 DATA/BSS 为 1012/59732 B，三个 UBL APP 均为 1008/59672 B，_edata 为 2000ED08。VE APP 体积减少 28304 B，分区余量增加 97936 B，包含移除嵌入镜像、管理逻辑和布局调整的合计效果。没有把额外物理 SRAM 算入余量。

基线可在不传 UBL 的独立目录使用 full 预设复编。三个配置使用独立构建目录，分别将下例的 ve 换成 vg 和 at。

    cmake --preset full -G "Unix Makefiles" -DUBL=ve -B build-ve
    cmake --build build-ve -j8
    python tools/ublupdate.py ve build-ve/loader.ubl
    python tools/ublupdate.py ve build-ve/app.bin

build-ve、build-vg、build-at 中的 partitions.txt 包括 size 和地址检查，各自保存 stage0、loader、app 的 ELF/BIN/MAP/dis、loader.ubl、app.commit 和 ui-font.bin。原厂备份不参与构建。tools/check_layout.py、冷热常量检查、三份 Loader 和 APP 的离线验包均通过。

## 主机回归

WSL 主机编译器，C 测试启用 ASan/UBSan。选定的 17 项通过，未运行全部项目用例。实际记录见构建目录 build-ubl-full/tests.log。回归子集包括 mlog、fpgaflash_full、handoff、update、dataflash、ubl_transaction、ubl_recovery、ubl_host_1/2/3、fpgaflash、slots、loader_update、flash_policy、mkinstall、layout 和 cold_rodata。

    cmake -S tests -B build-ubl-host-linux -G "Unix Makefiles"
    cmake --build build-ubl-host-linux -j8 --target test_ubl_transaction test_ubl_recovery test_ubl_transport_1 test_ubl_transport_2 test_ubl_transport_3
    ctest --test-dir build-ubl-host-linux -V -R '^ubl_'

- tests/test_ubl_transaction.c 在擦除、写正文和提交三个操作逐一切断，分别遍历 0–4096 的前缀长度，共 12291 次，短写按请求长度封顶。另测单份与双份损坏、读失败、冲突、序号回绕、错误向量、MSP、Thumb 位、长度和 CRC。
- tests/test_ubl_recovery.c 用真实 prepare/recover/confirm 和模拟存储执行 2463 个断电用例。在暂存、备份、事务和内部页替换的各次操作前、中、后模拟断电，包含确认和试运行失败两条路径，另有多次回滚中断、损坏和降级拒绝。内部页写以一次页操作模拟，未穷举所有半字和任意位翻转。旧 V3 loader_update 的 22256 个断电用例单列，不算作 UBL 覆盖。
- tests/test_ubl_host.py 通过管道连接真实 C SCPI 和 Python 客户端，覆盖丢回复重传、未确认回滚、确认、APP 更新中断和错误标签。tests/ubl_transport.c 校验禁止写内部 Loader、校准和日志尾部。外部写入范围由 fake_ubl.h 断言，读可覆盖保留区。使用内存模拟，未验证 USB 物理时序。

## ARM 指令仿真

    python tests/ubl_arm.py build-ve build-vg build-at
    python tests/ubl_arm.py --stock build-ve BACKUP
    python tests/ubl_stock_boot.py SIMULATOR_DIR BACKUP

前两项需 Unicorn，第三项还需本地 HDS272S 模型和同机备份。tests/ubl_arm.py 执行各自实际 Stage0、Loader 字节，模拟时钟就绪、芯片 ID、SPI0 和毫秒计数。每目标 8 个用例，合计 24 个。正常到达 0800C924 或 0800D124，坏 APP、坏提交、邮箱请求、SPI0 缺失或 JEDEC 错误均到达 usb_init。错误 MCU 和坏 Loader 在观察窗口内不进入 Loader。未模拟实际 USB 握手或内部 Flash 高压写入。

原厂三例使用真实 APP 和校准，替代 SPI1 读数据、读状态、读 JEDEC 函数，实际执行准入、CRC 及交接代码。匹配时到达 0800C944，并验证 MSP、PRIMASK 和 VTOR。模拟改动设备记录及加入 Golden 时均进入救援。另在原厂模拟器用两种 SRAM 初值执行到 FPGA 轮询，见第 02 篇。未验证完整原厂 UI、DMM、采样、读保护所有路径或改板。原厂 APP 仅在仿真中验证。

## 补充验证 · HDS272S 全功能实验台

使用相邻 hds272s 工程的 simulator/lab.py、lab_board.py 和 ubl_lab.py，加载各自的 stage0.bin、loader.ubl、app.commit、app.bin、app.elf、ui-font.bin 和已有 WAVE0.AWG 测试波形。启动时从 Stage0 的 MSP/PC 开始运行，分别记录三个实际入口。使用本机校准系数与虚拟身份。ELF 回转 BIN 一致才加速 LCD 行传输和数据 NOR 读。三个目标的 APP SHA-256 均与日志一致。

|配置|Stage0 → Loader → APP|Loader 返回的 APP 布局|通过|
|---|---|---|---|
|ve|08000984 → 080034AC → 0800C924|0800C800,460800,4,0|9/9|
|vg|080009B8 → 080034AC → 0800D124|0800D000,978944,4,0|9/9|
|at|0800099C → 080034AC → 0800D124|0800D000,978944,4,0|9/9|

三套各跑 9 项。冷启动、前面板切换、万用表及设置重启持久化、AWG 回接、电流钳和断线重连、暂停步进、打断 U15 启动、APP 请求救援后返回、F1 和损坏输入救援。最后一项分四种情况测试 F1、APP 单字节损坏、提交损坏和无数据 NOR，全部留在可响应的无屏 Loader。无 NOR 时 INFO 的可用标志归零。SCPI 经仿真 USART/DMA 传输。

实测模拟值为 3.3 V、220 V AC、悬空 35 mV、短接 0、100 Ω、100 nF、12 mA、0.65 V 及电流钳 5 A。1024 点文件加载至 8192 点发生器，1 kHz、1 Vpp 回接 DMM 为 0.3535 V AC。首次短按未打开菜单，固件 meter_ui_hold 需长按，且绘制 outline_glyph 时本模型的低指令预算会推迟主循环处理。最终使用 2100 ms 长按检查两个不同菜单。AT 在切换 mA 后 2650 ms 曾返回 NAN，LCD 为横线，延至 4500 ms 后读回 12 mA。不能用该结果证明实机切档延时。首轮和复测日志保留，没有修改固件或预置测量结果。

另在 ve 上编译真实 V30 Loader，以虚拟 UART 发送 640 个 64 B 数据包，逐字节验证 40 KiB 新旧镜像。ARM Stage0 在模拟控制器中仅擦写 08002000、08007000、0800B800 三页。以同一试运行现场分别测试复位，未确认恢复 V29，确认后保留 V30。两者均重新进入 APP、得到 LCD 帧和 IDN。该试验为模拟复位和页写，未模拟真实电压下降。

在 hds272s 根目录执行 .venv/Scripts/python.exe simulator/test_ubl_lab.py ../FreeHDS-UBL/build-ve/app.bin，vg 和 at 更换目录。VE 更新验证另用 simulator/test_ubl_upgrade.py，参数分别为原 APP 路径与 -DLOADER_VERSION=30 构建的 loader.bin。结果在各 build-*/lab-final.log、lab/ 和 build-ve/lab-upgrade.log。HDS272S-UBL-Lab.cmd 启动本机 8274 端口的 VE 实验台。

VG 与 AT 仍使用 GD32 外设行为模型和前 64 KiB RAM，增补芯片 ID、容量与高地址设备记录，测试仅覆盖当前实际镜像。没有独立验证 AT 的 XMC、真实 Flash 控制器、扩展 RAM、USB 枚举、模拟前端、电气特性或原厂 APP 全功能运行。

## HDS272S VE 首次 SWD 安装实测

在一台 GD32F303 512 KiB 的 HDS272S 上，旧版 FreeHDS V3 的槽 A、B 分别为 V28、V29。MCU、选项字节、两颗外部 Flash 分别双读一致。数据 Flash 的 24 个目标扇区均空闲。使用 KiraLive CMSIS-DAP 和 OpenOCD 在 500 kHz 下安装 VE 的 V4 镜像。OpenOCD 的 STM32 驱动未自动识别容量，独立读取芯片 ID 0x414 和容量寄存器确认 512 KiB。整片回读与预期逐字节一致，包括保留的末尾 12 KiB。未刷写外部 Flash 或选项字节。

核心复位后读回 Stage 0 向量入口 0x08000985、Loader V29（CRC32 0B81596C）、APP 0.26.0（CRC32 4518F2A6），VTOR 为 0x0800C800。src/main.c 的 status 位于 0x20000004，显示主频 120 MHz、FPGA 就绪、主循环及 LCD 帧计数递增。上述结果仅覆盖这一台设备的热复位启动，尚未验证完整断电冷启动、USB 救援、实际测量精度或实机回滚。备份与原始日志留在本地。

## V32 SPI1 A/B 实验版

Arm GNU 15.3.1 构建 VE。Stage 0 改用 4 KiB 和 6 KiB 链接区分别重链，两个裸文件均为 3704 B 且逐字节相同。Stage 1 为 24484 B，封装后 40960 B。原生 APP 为 360156 B，剩余 100644 B。另构建 SPI0 V29 通过。

UBL 主机测试 7 项全部通过。tests/ubl_bios_transfer.py 使用 C 更新器和模拟设备记录，完整传输原生、原厂及两个上游版本。tests/ubl_spi1_lab.py 在 ARM 模型验证上游返回、重启和 V32 到 V33 的试运行确认。tests/ubl_bios_lab.py 使用独立模拟器和本地备份，原生进入首帧并返回 BIOS。原厂 V8.6.4 进入主循环，模拟输入负 1234 mV，屏显负 1.234 V。信号发生器从 OFF 切至 ON。示波器显示 1.000 MHz 正弦波，暂停及恢复通过。改变 Golden 首字节后拒绝进入原厂 APP。未触发模型监测的选项及记录写入入口。该测试独立预装镜像，未通过实际 USB 传输，未验证真实电气输出或测量精度。详见 [SPI1 A/B 实验](12-spi1-ab.md)。

## V33 VE 图形 BIOS

Stage 0 和原生 APP 的 SHA-256 分别与 V32 相同。Loader 裸文件 34652 B，距 40956 B 上限还剩 6304 B。静态 RAM 的 data 为 100 B，BSS 为 58668 B，扣除顶部 16 B 邮箱后剩 6752 B，未实测最深栈占用。V33 封装 CRC32 为 840265CC。

[复现命令与截图](12-spi1-ab.md)使用独立的 HDS272S Unicorn 模型。tests/ubl_menu_lab.py 以 F1 开机，遍历四页，重读硬件、校验 APP 与内部 BIOS，经 Stage 0 返回救援，核对 MCU 和 SPI1 内容没有变化。传输中按 PLAY 未启动，注入乱序数据后可按 BACK 返回并启动原 APP。无提交记录时拒绝启动。FPGA 未就绪时串口仍可查询，松开并再按 F1 可启动。

tests/ubl_spi1_lab.py 验证上游 0.27.0 的按键选择及 0.26.0 的 SCPI 选择，实际 handoff_jump 首参数均为 0800D000。V33 到 V34 的虚拟 UART 试运行确认改写 4 个内部页，邻区不变。tests/ubl_bios_lab.py 验证匹配的原厂 V8.6.4 从菜单进入主循环、示波器暂停和恢复。主机 7 项测试与四份 APP 传输通过。以上均未接入实机，未验证面板电气时序、USB 枚举或实际掉电。

## V35 FPGA 运行时检查

VE Stage 1 为 36812 B，封装 CRC32 为 B17E180F。Stage 0 与 APP 的哈希分别与 V33 相同。7 项主机测试、四份 APP 传输、原生菜单、无屏串口、上游两版、匹配原厂备份及 V35 到 V36 试运行确认均通过。更新涉及 4 个内部页，邻区保持不变。另构建 SPI0 VE Loader 通过。

[FPGA 专项实验](08-fpga-recovery.md)在 ARM 模型核对重载寄存器、取消、重载失败和范围不符时的行为。自研 ID 和重载后的状态变化均由测试模型提供，未在 FPGA 实物上验证。未迁移实机。

## V37 启动前 FPGA 选择

VE Stage 1 为 37160 B，封装 CRC32 为 27DD989F。Stage 0 和原生 APP 与 V35 逐字节一致。7 项主机测试、四份 APP 文件传输、菜单与无屏启动、上游两个版本和原厂 V8.6.4 的模拟运行均通过。V37 到 V38 虚拟串口试运行确认重写 4 个内部页，邻区不变。

[启动前选择测试](08-fpga-recovery.md)覆盖自动启动、按键、指定启动地址、RUN、失败重试、存储不匹配、两种 Map 1 能力组合、未知版本和合成无标记镜像。模拟器提供 FPGA 标识和重载事件。未验证真实 FPGA 配置时序，也没有实现原厂 FPGA 向 FreeHDS 的反向热重载。
