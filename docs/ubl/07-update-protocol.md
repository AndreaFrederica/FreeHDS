# 更新协议和主机工具

## 离线检查

在工程根目录运行以下命令。未加 --apply 时不加载 USB 库，不访问设备。

    python tools/ublupdate.py ve build-ve/loader.ubl
    python tools/ublupdate.py ve build-ve/app.bin    # requires adjacent app.commit

配置名 ve、vg、at 对应编号 1、2、3。包只供已部署 layout 4 的同一配置使用。生产版本需以 CMake 的 LOADER_VERSION 显式递增，默认 29 不可覆盖同版。boot/package.py 生成独立文件与分区报告。

## 格式

Loader 以 08002000 链接，MSP 为 2000FFF0，偏移 100 的两个小端字为 554C4400 加配置号和版本。将 loader.bin 尾部填充 FF 至 40956 B，追加小端 CRC32 得到 loader.ubl。原始 loader.bin 缺少校验尾，不能直接启动。APP 的偏移 100 为 55415000 加配置号和链接地址，最低长度 266 B。提交记录的四字为 4F53434C、实际长度、APP CRC32、前三字异或后按位取反。原厂格式单独定义，见第 02 篇。

## 在线时序

1. 显式 --apply 会调用 oscupdate.into_loader，经 :SYSTem:LOADer 进入救援。检查 *IDN?、:LOAD:LAY? 的基址、容量、布局号 4 及非演练标志。:UBL:INFO? 返回配置号、Loader 版本、USB 与 NOR 就绪、是否试运行。确认前后复核同一序列号。
2. 新 Loader 使用 :UBL:START 后查询 :SYST:ERR?，逐行发送 :UBL:PUT? offset,HEX。offset 为十进制 64 B 对齐，HEX 为 128 个大写十六进制字符。回复累计接收字节数，丢失回复可重发相同偏移。仅接受顺序新数据。30 秒无进度放弃接收。:UBL:END? 成功回复 OK，延时约 500 ms 后回到 Stage0。主机等待重枚举，复核试运行版本并发送 :UBL:CONFIRM?，确认后停留在救援。
3. APP 使用原有 :LOAD:BEG、:LOAD:DATA? offset,HEX,CRC、:LOAD:END?、:LOAD:RUN。支持现有窗口协议。工具使用 64 B 确认包。RUN 只发起跳转，主机没有据此判定 APP 已完成自检。
4. 限制为单台已知设备和可信更新包。串口与 USB 共用 SCPI 解析器，更新时只能有一个控制端。断线后无法断定提交结果，重新读取实际版本和状态。旧 oscupdate 的 V3 布局拒绝逻辑保持原样。

## V32 VE SPI1 A/B 扩展

在空闲的救援模式下用 `:UBL:BIOS?` 查验已提交的应用格式，使用 `:UBL:BOOT?` 查询可用地址。上游导入与指定入口见 [SPI1 A/B](12-spi1-ab.md)。[原厂备份导入](02-stock-app-compatibility.md) 使用独立的 `:UBL:OWON?` 准入，再使用现有 APP 传输和结束命令。涉及原厂校验的查询可能同步读完 1536000 B SPI1 数据，主机应为查询预留至少 10 秒。
