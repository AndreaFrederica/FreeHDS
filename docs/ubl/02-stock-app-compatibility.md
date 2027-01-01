# 原厂 APP 兼容边界

|机型和 MCU|固件|处理|
|---|---|---|
|HDS272S，GD32F303VET6|V8.6.4 指定 APP 和同机记录|可选离线元数据，ARM 仿真通过交接，尚未实机验证|
|HDS272S，GD32F303VET6|V5.7.1、其他未列出的版本|拒绝，需独立核对地址、读保护和记录|
|GD32F303VGT6 或 AT32F403AVGT7 改板|任意原厂 APP|关闭。容量不能确定出厂固件系列|

## V39 的 UpgradePack 导入

V41 在上述机型上增加[双槽联合校验和自动选择](08-fpga-recovery.md)。下表联合 CRC 对应原始单槽布局。仍用出厂备份做主机审计，设备端独立校验当前布局。

仅支持 HDS272S、GD32F303VET6、SPI1 A/B BIOS V39 及以上。设备记录和同机原始备份须为 V8.6.4。不要在原厂 Bootloader、V3 或 V29 上直接刷这个 Loader。

|输入|BIOS 标识|APP 填充后 CRC32|APP 与 SPI1 联合 CRC32|
|---|---|---|---|
|[OWON 官网](https://en.owon.com.cn/download.html) HDS272_V8 的 V8.8.2 或对应的 HDS272S-on-V8 原厂包|OWON882|08BEBF02|436AEE41|
|[OpenHDS](https://github.com/FromAtotheZ/OpenHDS/blob/e2348afa/release/models.md) HDS272S-on-V8 build 30469525 生成的 Scope.upp|OPENHDS30469525|F8209C11|456CFE24|
|同机 V8.6.4 备份|OWON864|5B79D004|D0E2CC0A|

~~~sh
python3 tools/ublupdate.py ve Scope.upp
python3 tools/ublupdate.py ve Scope.upp --owon-backup BACKUP
python3 tools/ublupdate.py ve Scope.upp --owon-backup BACKUP --apply
~~~

第一行只识别包，第二行加入同机备份核验，第三行会替换单槽 APP。先保存用户文件和完整备份，按住 F1 开机进入 BIOS，连接一台设备。中途断电需进入救援重新上传。成功后手动按 PLAY 或重启。原厂程序接管后可以修改存储内容。返回 BIOS 需按住 F1 开机。

主机检查包头、文件和分段 CRC、分段边界、发布文件及 APP 的 SHA-256。只对表中精确匹配的官网下载文件允许 HDS272_1。两种原厂包中的 742437 字节 FPGA 数据须与同机备份相同。OpenHDS 包无 FPGA 段。主机将 458684 字节 APP 用 FF 补齐至 460800 字节，发送 `:UBL:UPP? <原备份末区CRC>,<补齐后APP CRC>`，再沿用 LOAD 传输。BIOS 独立核对平台、向量、APP CRC 和 SPI1 窗口。设备端 CRC 用于检测损坏，不能认证来源。BIOS 不写 SPI1、设备记录或校准区。V39 仅支持命令传输。V40 及以上的 SPI1 A/B 构建默认内置 UPP 解析器，可使用 [U 盘导入](13-bios-disk.md)。

在 ARM 模拟器里，V8.8.2 和 OpenHDS 首次启动时自行更新末区首字。BIOS 只接受表中三个已知联合 CRC，并以 V8.6.4 首字为基准核对剩余 12284 字节。保留数据盘与设备记录连续启动 V8.8.2、OpenHDS、V8.6.4，每种两次，每次达到 12 帧，三个联合 CRC 均符合表格，末区其余字节和 FPGA 存储未变。只替换设备记录、单独重置数据盘的模拟实验中，V8.6.4 曾保留上一次的 CRC。未在实机验证。

## V8.6.4 地址依赖

APP 是 [0800C800,0807D000) 的 460800 B，保留 FF 填充。SHA-256 为 d737ab8c314551b5bbef1ebc770581058607fff9e5871947428d7725aad87baf。向量 2000FFD8、0800C945。0800C944 进入复位代码，0801F168、0803F260、0803F14C 涉及时钟初始化，0800C930 进入运行库，0803A1BC 为 main。0803A1BE–C6 向 0803AFCC 传入 Flash 基址及 C800 偏移。0803C094 调用 0803C0C4 保持 PA1，08036404 喂狗。

fwdis 线性扫描未见指向 BL 的直接分支。08049FB4、0804E082、080607C8、08061020 的 LDR 候选处于重复数据中，不能单独证明访问，也不能排除间接调用。将低地址替换为 FF，SRAM 分别初始化为 00、A5，均通过系统初始化、main、VTOR、PA1，到达 08014FB2 读取 60920000，即 FPGA 0x49。该窗口未捕获 BL 取指或数据读。没有据此排除后续菜单、升级或异常路径的依赖。

## CRC 和设备记录

0802D534 以全 1 初始化，0802D54C–570 读取 45 × 0x2800 字节 APP。0802D576–59E 经 0803E3C0 从 SPI1 的偏移 0 继续读 150 × 0x2800 字节，08015E90 做查表更新，最后取反。APP CRC 为 5B79D004，SPI1 前 1536000 B 单独为 BE5BE167，串接为 D0E2CC0A，和 0807D000 首字一致。0803583E–5C 不匹配时可能调用 0803D3DC 写记录。Golden 自 0D0000 开始，部分包含在上述范围，保存 Golden 后原厂组合 CRC 会变。禁止自动清空 Golden 或替用户修改升级记录。

0803AFE0 存在选项字节写路径，0803B028 加载 1FFFF800。已见调用点 08014F9C、08014FA4，经 0801B9CC 的命令解析路径。未观察到 V8.6.4 在到达 FPGA 轮询前调用此函数。V5.7.1 有读保护风险。原厂程序接管后有直接操作硬件的能力，UBL 的地址策略不约束它。

## 准入与交接

boot/stock_audit.py BACKUP --metadata OUT 在检查备份后排他创建 16 B 元数据，不输出 APP 或校准。四个小端字依次是 384E574F、APP CRC、同机末 12 KiB CRC、前三字的 CRC。该记录用于匹配，不能认证来源。boot/stock.c 另查机型、版本、向量、组合记录、APP 和 SPI1 校验。任一不符留在救援，数据变化后需要重新审计。正常 FreeHDS 包没有这条记录。原厂 APP 需要专门的准入命令。

## V32 SPI1 A/B 导入

~~~sh
python3 tools/ublupdate.py ve BACKUP/gd32f303-flash-a.bin --owon-backup BACKUP
~~~

默认离线检查。文件也可以是与备份逐字节一致的 450 KiB APP。目录需包含同机 MCU 和 fpgaflash.bin。主机核对 SHA-256、设备记录和组合 CRC。仅显式指定 `--apply` 时连接设备，仅发送 APP。V39 新增的升级包入口见下文。

`:UBL:OWON? <8位十六进制末区CRC>` 检查实机记录和 SPI1 内容，拒绝时不擦页。成功后沿用 `:LOAD:DATA?`，首个 2 KiB 页向量匹配才清除旧提交。中断后可能需要重新上传。结束时核对整区 CRC 和设备条件，再写 16 B 记录。通过 `:UBL:BIOS?` 确认 OWON864。原厂应用运行后需按住 F1 开机返回救援。以上流程不写 FPGA、Golden 或设备记录。

src/handoff.c 停止 SysTick、清外设中断并设置 VTOR、MSP，交给原厂时恢复可屏蔽中断。保留 PA1 和看门狗。原厂 BL 最终跳转附近未见显式停 SysTick，未实测交接时的控制位。UBL 选择停止旧 tick，避免调用失效处理函数。
