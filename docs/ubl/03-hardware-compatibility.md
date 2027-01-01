# HDS200-MAIN-V3.3.2 硬件兼容性

## 判定依据

以 HDS272S、EG4X20 和原板接线为基准。复查 [100 脚对照表](pins.csv) 的全部编号，保留原始引脚名和项目推断网络。去除 PC13–15、PA0 的功能后缀，统一电源编号和 OSC/HEXT 名称后，主引脚名称全部对应。空白网络表示缺少资料。该检查不能替代连通性、电压、驱动能力和复用验证。

|配置|识别值与 Flash KiB|SRAM KiB|板级映射|
|---|---|---|---|
|ve，GD32F303VET6|DBG 低 12 位 414，512|64|HDS272S|
|vg，GD32F303VGT6|DBG 低 12 位 430，1024|96|保留 HDS272S 面板|
|at，AT32F403AVGT7|PID 70050344，1024|默认 96，可选 224|同板假设待证|

boot/reset.c 读取 E0042000 和 1FFFF7E0，失配停机。GD 的 ID 来自 docs/hardware/README.md、docs/models.md 的板上记录，不能唯一识别封装或 PCB。AT PID 来自 RM 的产品 ID 表。src/boardmap.c 明确分开记录偏移和 FPGA_PANEL，换 MCU 不切换到 FPGA_PANEL_1M。更换芯片需要原机参数迁移，不能把另一台设备的记录写进去。

## 外设核对

- PA1 保持电源、PA0 电源键、PB9 运行灯。PC0–2、PC13–15、PE0–1 作矩阵键，见 src/board.c、keys.c。AT 的 BOOT0 内置下拉，PA11/12 不耐 5 V，需测上电波形和 USB 上拉。
- SPI0 经 PA4–7 接数据 NOR，GD25Q64E 预期 C84017，代码也接受 C22017。SPI1 经 PB12–15 接 FPGA 配置 NOR，GD25Q16 预期 C84015。引脚根据 src/spi_hw.c、spi1_hw.c、原机访问代码及项目硬件资料。备份长度分别为 8 MiB 和 2 MiB，不能用文件长度证明实物 ID。没有本次在线探测或逐网通断测量。
- PD/PE 上的 D0–15、A16–23、NE、NOE、NWE 对应 src/fpga.c。索引 i 的半字地址为 60000000 + (i << 17)。见第 09 篇对 XMC 的限制。
- USART0 PA9/10，USART1 PA2/3，USB PA11/12。USB 低优先级、两组串口的向量编号为 20、37、38。AT 命名对应 USBFS、USART1、USART2。DMA0 零起算通道 4 接收串口、3 发送、0 刷屏。代码使用已有映射，实际请求源、优先级和并发吞吐需示波验证。
- ADC 电池通道 PC3、定时器及蜂鸣器、DMM 串口和 AWG 在 APP 中初始化。固件构建通过不代表 ADC 采样时间、定时精度和报警输出已测。UBL 早期阶段不初始化这些负载。

## 资料

GigaDevice GD32F303xx Datasheet 的存储和封装表、GD32F30x User Manual Rev 3.5 第 2 章、AT32F403A Datasheet 的 LQFP100 引脚与 XMC 特性、[RM Rev 2.07](https://www.arterychip.com/file/download/1996)、[MG0007 Rev 2.0.1](https://www.arterychip.com/file/download/2246)、[ES0002 Rev 2.0.17](https://www.arterychip.com/file/download/2223)。MG0007 来源平台为 SXX32F103，需逐项与 GD 项目核对。
