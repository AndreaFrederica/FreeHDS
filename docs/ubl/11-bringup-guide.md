# 首板验证与恢复指南

已在一台 HDS272S VE 上完成 V3 到 V4 的 SWD 安装和核心复位启动验证，详见第 10 篇。未修改读保护、写保护、选项字节或 USD。完整断电冷启动、USB 救援和其他板型仍需验证。

## 开始前

1. 在隔离测试板上核对芯片丝印、容量、修订号、晶振、PA1、供电和 SWD 连接。断开所有测量输入和输出，避免测试时引入电气危险。先验证探针在冷启动和复位期间的可用性。
2. 保存两次独立读回并核对哈希。范围包括 MCU 整片、选项区、设备记录、校准、8 MiB 数据 Flash 和 2 MiB FPGA Flash。任何读回受保护或不一致均停止，不能解锁代替备份。禁止在不同设备间复制身份或校准。
3. 对照第 04 篇确认日志、FAT、AWG、字库和 FPGA 暂存。V8.6.4 备份可用 python boot/stock_audit.py BACKUP 只读审计。该工具有固定样本和 BPB 限制。改板若没有经确认的参数迁移方案，应停在 Loader 层验证。
4. 分开检查对应型号的 partitions.txt、三个 ELF 和四个部署部件。启动链使用 stage0.bin、loader.ubl、app.bin、app.commit。只在原厂专项测试中用指定 APP 原始区间和同机 stock.commit 替代后两项。两者互斥。ui-font.bin 走原有独立字库流程。没有跨保留区整片合成镜像，专用 VE 迁移工具见下文。

## 分阶段验收

- 先在可恢复的测试板观察 PA1 保持时间、12 MHz 晶振、120 MHz 核心时钟、48 MHz USB、看门狗和复位标志。AT 还需确认分步切换和实际 SRAM 配置。低区两组硬件写保护只在启动和调试恢复均完成验证后另行决定。
- 长按 F1 启动应见运行灯闪烁和 USB 设备。只读查询 *IDN?、:LOAD:LAY?、:UBL:INFO?。验证无 FPGA、无数据 NOR、错误 ID、损坏 APP 均不会让有效 Loader 因 LCD 初始化阻塞。若 Loader 本身损坏且无备份，Stage0 没有 USB，需要独立恢复手段。
- 校验 FreeHDS APP 启动、重复回到 Loader、APP 更新中断重传。准备更高版本的独立 Loader 包，在备份、INSTALL、TRYING、确认及回滚时分别进行台架掉电测试。检查各区哈希，保留现场记录。无主机确认应恢复旧 Loader。
- 验证 SPI1 读 ID 和 Golden 后，才评估 FPGA 恢复。不要为通过原厂 CRC 清空 Golden。改板测 XMC 数据和地址线，再验 LCD、DMA 并发、ADC、DMM、AWG、采样及温升。确认 224 KiB 前不要访问 20018000 及以上 SRAM。
- 原厂兼容实验必须限定在第 02 篇的型号和镜像。记录电源、SysTick、看门狗、选项区、设备记录和两个 NOR 的前后差异。读保护、时钟、板型、校准或升级标志有任何疑点就停止。

## 故障边界

先区分供电与时钟故障、Stage0 停机、Loader 救援、APP 检查失败和 FPGA 不就绪。Loader 可用时优先只读查询和收集日志。只剩 Stage0 且内外镜像均不可信时，保留原始现场并核对同机备份。禁止盲目全片擦除、解锁或套用 V3 安装脚本。

## HDS272S VE 从 FreeHDS V3 迁移的离线检查

仅针对设备记录为 HDS272S_1 的 512 KiB 板型及已核对的 V3 启动向量。使用同一台仪器当前的双读备份。目录中保留 gd32f303-flash-a.bin、gd32f303-flash-b.bin、gd32f303-optbytes.bin、opt-b.bin、dataflash.bin、fpgaflash.bin 和 SHA256SUMS。旧版原厂备份不能替代当前 V3 备份。以下命令均不打开探针。

    python tools/re/backup.py --check BACKUP
    python tools/ubl_swd.py BACKUP --build build-ve
    python tools/ubl_swd.py BACKUP --restore-v3
    python tests/ubl_swd_model.py BACKUP

需要 arm-none-eabi-objcopy 核对 Stage 0。模型测试另需 tclsh。工具从同机备份核对两槽、APP 提交记录和数据 NOR 尾部，后者仅在安装方向检查。若备份后又有日志、格式化或外部存储写入，先重新备份。恢复只覆盖 MCU 代码，无法撤回外部存储变化。

工具默认只生成计划。显式指定 --apply 并匹配该方向的计划摘要才会进入破坏性 SWD 流程。摘要用于防止选错包，不提供固件签名认证。工具限定 KiraLive CMSIS-DAP 1A86:7021 和 500 kHz，会替换原厂引导区和旧应用，写入范围为 [0x08000000,0x0807D000)。安装前检查整片 MCU，恢复前检查同机末尾 12 KiB，两个方向均检查芯片、选项字节和写保护。各段按页擦除、写入和 CRC 校验，复位向量所在页最后处理，完整读回文件与预期逐字节比较。任何擦写阶段掉电都可能需要 SWD 恢复，不能依赖 USB 救援。保持 PA1 供电并保留独立探针。出现设备断连或校验失败应先检查现场，不自动重试写入。

模型覆盖 Tcl 擦写顺序、地址范围、恢复、异常拒绝及写入损坏检测。模型未验证真实闪存控制器、掉电再上电、实机 USB 枚举和运行稳定性。
