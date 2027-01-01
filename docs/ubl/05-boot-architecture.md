# 启动架构和构建隔离

基线为 feat/math-channel 的 bc9d5aa84d4418c2d193ff00285287b93c12eb1d。CMake 不设置 UBL 时保留 V3。原厂 BL 跳至 0800C800 或 0800D000，src/stage0/stage0.c 和 slots.c 选择两个内部槽中的有效版本。512 KiB 型号有 lead，真实链接基址为 0800D800。APP 的 loader_mgr.c、loader_update.c 使用 mkslots.py 生成的压缩副本维护槽。tools/oslayout.py、mkinstall.py、oscupdate.py 和 tools/re/mcuflash.py 仍只服务原布局。不能用 V3 安装包、探针脚本或网页刷写器部署 UBL。

## Layout 4

1. boot/reset.c 从 08000000 进入，关中断、保 PA1、设置异常向量和 FPU、清 BSS、核对芯片、启动看门狗和 120 MHz 时钟。Stage0 无堆，无初始化数据，链接区限制为 6 KiB，分区仍保留 8 KiB。boot/nor.c 读固定记录和镜像。Stage0 无 USB、LCD、FPGA 或 FAT 依赖。
2. boot/common/recovery.c 根据事务恢复内部 Loader。只有 Stage0 可以改写该 40 KiB。停机路径留住电源，拒绝跳进未知代码。外部存储缺失而内部完整时强制救援。
3. src/startup.c 清 NVIC、设置 VTOR 和运行库内存。src/loader/loader.c 等待 50 ms 扫键。F1、邮箱请求、试运行或 APP 无效时留在 USB/串口救援。SPI1 A/B 的 V33 在 FPGA 就绪且无需等待试运行确认时显示[图形菜单](12-spi1-ab.md)。其他情况先判断受限原厂记录，再核验 FreeHDS APP。APP 的 MSP 必须为 2000FFF0，复位入口必须为映像内 Thumb 地址。通过后经 src/handoff.c 跳转。
4. APP 独占前 64 KiB，重新初始化数据和 BSS，可复用启动期缓冲。20000004 的状态约定及 2000FFF0 的 16 B 邮箱保留。交接前停止接收 DMA，清 SysTick、NVIC，并断开 USB。使用软件跳转保持 PA1，硬复位时电源保持时间仍需实测。

UBL 构建移除 A/B 槽、lead 和内嵌 Loader。boot/app.c 只保留原界面需要的适配函数并核验常驻镜像。当前客户端从 FreeHDS APP 发送 :SYSTem:LOADer 后由 Loader 接收暂存包。APP 运行期间后台暂存未实现。这样无需让 APP 在记录日志时共享原始 NOR 写接口。
