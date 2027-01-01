# FPGA 更新与无屏恢复

SPI1 主控可直接操作独立 2 MiB NOR，见 src/spi1_hw.c、fpgaflash.c。Primary 为 [000000,0C0000)，Golden 为 [0D0000,190000)。每槽 786432 B。V8.6.4 样本 Primary CRC32 为 E9967213，与 src/gwinstall.h 的 GWI_STOCK_CRC 相同。Golden 全 FF，所以这台备份当前没有可用的 Golden 回退。

- FreeHDS APP 保留 gateware.c、gwstore.c、gwinstall.c、gwauto.c 和 tools/gateware.py 的现有流程。首次使用需校验原厂 Primary、留存 Golden、验证回写，再安装经主机检查的 gateware。保留原有分段写入顺序和失败重试约束。
- Loader 不初始化 LCD 或 FPGA 总线。:UBL:PROBE? 返回十进制 JEDEC，匹配 C84015 时异步计算 Golden CRC。:UBL:FPGA? 返回状态、任务、最近一次完成的 CRC 是否吻合。状态 0/1/2/3/4 分别表示空闲、执行、接收、完成、失败。CRC 任务为 1，恢复为 3。探测失败时不能使用先前的状态作为本次结果。
- :UBL:GOLD 是写操作。仅在无其他任务且非演练时接受。ff_restore 会重新核对 JEDEC、Golden 内容和镜像头，验证通过才擦写 Primary。ff_poll 分步处理，任务接受不代表完成。先擦首扇区、最后写首部，异常退出后可用完整 Golden 重试。Golden 空白或损坏时拒绝恢复。没有跳过 Golden 校验的救援写入口。
- Stage0 不访问 SPI1。SPI 字节轮询有上限，擦除有超时，原厂准入路径给 SPI1 CRC 约 6 秒。原生 APP 的 fpga_wait_ready 设有超时。原厂 APP 自己的等待在跳转后无法由 UBL 接管。

特别注意，Golden 与原厂 APP 启动校验覆盖区重叠。即使把 Primary 恢复成出厂内容，也不能认为原厂 APP 的组合 CRC 自动恢复。见第 02 篇。
