# AT32F403AVGT7 移植与性能

## 依据和代码

- AT32F403A/407 RM Rev 2.07 §2.3、Flash 组织和产品 ID 表确认 70050344、1024 KiB、两个 512 KiB bank，各 256 个 2 KiB 扇区。第二组 UNLOCK、STS、CTRL、ADDR 偏移 44、4C、50、54。boot/reset.c、src/at32f403a.h、src/hw.c、src/flash.c 分开处理型号、时钟和写入。
- RM §4.1.5、§4.3.14 和 MG0007 的高频 PLL 说明要求超过 108 MHz 时分步切换。当前采用 12 MHz HEXT 除 2 乘 20 得 120 MHz。HEXT 就绪后选除 2，配置高范围 PLL，开启 CRM_MISC3 的 AUTO_STEP_EN，切换后 20 个 NOP，确认 SCLK 再关闭分步切换。USB 从 PLL 除 2.5，编码 010。尚未开启 240 MHz，需先重算 USB、总线和 ADC 分频及外部时序。
- ES0002 针对 B/C 修订。先读取 1FFFF7F1 的 [6:4] 确认修订。零等待区擦除时读取 UID/F_SIZE 可能返回错误，Stage0 在擦除前核对容量，避免在擦除中断中访问。外部 SPIM 写后读和 SPI 从机硬件 CS 的勘误与当前普通 SPI 主机软件 CS 的用法不同。还应复核睡眠唤醒和定时器场景。

## XMC 风险

MG0007 §3.2.8 表 2 仅列复用模式，数据手册列出复用存储和 LCD 接口。RM §22.4 表 22-4 给出 A16–23，控制寄存器 ADMUXEN 位又有非复用编码。原板仅以高 8 位地址选寄存器，PD/PE 走 16 位数据。src/fpga.c 沿用异步 SRAM 模式的 1091、10914 和 0FFFFFFF 配置。寄存器可写不能证明该组合满足时序。须测 NE、NOE、NWE、A16–23、数据建立保持以及 49 就绪值，确认无总线争用后才测试 LCD 和采样。救援不需要此总线。

## SRAM 与冷热分区

EOPB0 位 0 在 1FFFF810。1 为默认 96 KiB SRAM 和 256 KiB 零等待 Flash，0 为 224 KiB 和 128 KiB，切换还受安全库限制。没有修改 USD。链接始终仅使用前 64 KiB，扩展范围 [20010000,20038000) 只适用于确认 224 KiB 后。不要仅根据 PID 使用额外内存。

ld/app.ld.in 对 AT 以 08020000 为快区上限。启动、中断、板级、FPGA、LCD、scope_hw 及其常量、串口 DMA、USB 和 spectrum 等优先。链接断言与 tools/check_cold_rodata.py 检查范围和常量。当前未对每条热点调用链做实机测量。后续可将 FFT、数学通道、双通道深存储、解码和通信缓冲放入单独的扩展段，先做 SRAM 读写与 DMA 测试。
