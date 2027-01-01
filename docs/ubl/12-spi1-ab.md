# SPI1 A/B · 实验性 HDS272S VE 配置

[English overview](../../README.md#experimental-spi1-ab-and-upstream-applications) · [中文首页](../../README.zh-CN.md)

## 两个槽和一个运行区

只在启用 `-DUBL=ve -DUBL_SPI1_AB=ON` 时生效。主板的 GD32F303 不能把 SPI1 上的 GD25Q16 当作指令存储器。两个外部槽保存两个版本，MCU 里只有一个固定执行地址。例子中，第一次更新把内部 V30 保存到 A，V31 直接写入 B，校验完才由 Stage 0 把差异页写回内部。试运行得到确认后，下次直接更新 A。正常启动只检查事务与内部镜像，无需重写内部页。

| 位置 | 半开区间 | 容量 | 用途 |
|---|---|---:|---|
| MCU | `[0x08002000,0x0800C000)` | 40 KiB | Loader 运行区，复用 V4 既有分区 |
| SPI1 | `[0x000000,0x0C0000)` | 768 KiB | FPGA Primary，A/B 更新不得写入 |
| SPI1 | `[0x0D0000,0x190000)` | 768 KiB | FPGA Golden，A/B 更新不得写入 |
| SPI1 | `[0x190000,0x192000)` | 8 KiB | 两个交替提交的 4 KiB 事务扇区 |
| SPI1 | `[0x192000,0x19C000)` | 40 KiB | Loader A |
| SPI1 | `[0x19C000,0x1A6000)` | 40 KiB | Loader B |
| SPI1 | `[0x1A6000,0x200000)` | 360 KiB | 不使用 |

总共使用 SPI1 尾部 88 KiB。首次申请先检查 JEDEC 和空白区。没有有效事务时只允许空白区初始化。两个槽的版本和 CRC 由镜像与事务记录校验，CRC 不提供签名认证。未确认的试运行重启后回退，已确认槽可修复损坏的内部运行副本。首次成功保存之前没有外部备份，读不到有效记录或有效镜像时仍可能需要 SWD。

现有 V29 采用 SPI0 保存事务。SPI1 版的 Stage 0、Loader 标记和事务格式均有变化，不能单独替换 Loader。原生 V4 APP 仍按缩短后的日志区构建。上游 V3 APP 可使用完整的 1175 个日志扇区，因此从旧 SPI0 方案迁移之前必须先处理旧事务，切回旧架构也要重新检查日志尾部。当前不提供实机迁移。V3 和原生 V4 切换前请导出测量日志，两者日志环长度不同。

## 直接使用上游 APP 文件

```sh
cmake --preset full -G "Unix Makefiles" -B build-spi1 -DUBL=ve -DUBL_SPI1_AB=ON -DLOADER_VERSION=30
cmake --build build-spi1 -j8
python3 tools/ublupdate.py ve build-spi1/loader.ubl
python3 tools/ublupdate.py ve path/to/app.bin --upstream
```

最后一条只离线验证。仅支持可信来源、带 OSLP 前导页及 OSAT 标记的 512 KiB V3 主程序。主机在原文件之前加一个 2 KiB 返回页，整份原文件从 `0x0800D000` 起原样保存。Loader 校验提交记录、CRC、入口、标签和返回页后跳到 `0x0800D800`。上游发起 `:SYST:LOAD` 时，返回页转交 Stage 0。返回页没有 OSS0 标记，上游 v0.26.0 的槽管理器因此不维护旧双槽。不能据此保证未来所有上游版本都兼容。导入操作不安装上游字库，使用外置字体的构建需要另行核对字库。不要使用上游安装包或网页刷写器改写 UBL。

进入实验 Loader 后，通过 SCPI 查询 `:UBL:BOOT?`。原生包显示 `0800C800`，上游包显示 `0800D800,0800D000`。执行 `:UBL:BOOT 0800D800` 或 `:UBL:BOOT 0800D000` 可一次性选择该上游镜像的向量表或前导页。两者最终启动同一 APP。只允许当前有效提交对应的入口，不开放任意 PC，也不持久化启动顺序。Stage 0 始终先处理恢复，Loader 负责交互。

## 测试边界

`tests/test_ubl_ab.c` 在模拟 Flash 上检查 A/B 轮换、写入中断和回滚。`tests/ubl_spi1_lab.py` 需要独立的 HDS272S Unicorn 模型、上游 v0.26.0 原文件及可选的 V31 同配置 Loader。使用另一个构建目录并将 LOADER_VERSION 改为 31 可生成试运行镜像。

```sh
python3 tests/ubl_spi1_lab.py ../hds272s/simulator build-spi1 path/to/freehds-v0.26.0.bin build-spi1-trial/loader.bin
```

已对 v0.26.0 文件和从上游 c8c3ddc 未修改源码构建的 0.27.0 分别进行完整主机传输与 ARM 启动测试。传输通过 Python 客户端连接 C 语言 SCPI 模型，启动测试单独预装对应字节。两个版本均进入首帧、返回 Loader、拒绝校准区地址并通过前导页再次启动。v0.26.0 用例还在 ARM 模型中通过虚拟串口将 V30 更新至 V31，重写 3 个内部页。主机测试另覆盖 1962 个 A/B 写入中断点与撕裂组合。

仿真加速用于等待总线稳定的周期计数器。测试涵盖首帧、返回、非法地址拒绝、前导页启动、串口传输 V31、确认和邻区保护。尚未验证冷启动时 FPGA 释放引脚的时序、SPI1 总线竞争、真实掉电和 USB 枚举。固定等待时间不能证明总线空闲。未实机部署。
