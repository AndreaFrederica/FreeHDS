# FreeHDS · full

[简体中文](README.zh-CN.md) · [Upstream FreeHDS](https://github.com/jlpoltrack/FreeHDS) · [User guide](docs/user-guide.md) · [SCPI](docs/scpi.md)

FreeHDS runs a two-channel oscilloscope, multimeter and, on S models, a waveform generator on OWON handheld instruments. This fork adds a math trace, expanded arbitrary-waveform support and an optional universal bootloader (UBL). Its primary development board is the **HDS272S with a 512 KiB GD32F303**.

> [!WARNING]
> Installing UBL replaces the OWON bootloader and the current application. Back up the same instrument over SWD first. Keep the probe available for recovery. Interrupting an installation can leave the instrument unable to start. Check the layout before choosing a tool. Experimental firmware can give incorrect readings.

## Differences from upstream

The comparison uses [upstream revision c8c3ddc](https://github.com/jlpoltrack/FreeHDS/tree/c8c3ddcc17aa6e5be18fa67b688cba1339e2267f). The branch name and the CMake preset are both `full`. **A fresh build still selects layout V3 unless you specify UBL.** The preset controls application features and fonts.

| HDS272S VE | Upstream V3 | V4 with SPI0 recovery | Experimental V4 with SPI1 A/B |
|---|---|---|---|
| Reset path | OWON → V3 Stage 0 | UBL Stage 0 | UBL Stage 0 with SPI1 support |
| Loader storage | Two internal 32 KiB slots | One internal 40 KiB Loader, candidate and backup in data NOR | Two external 40 KiB slots in FPGA NOR, one 40 KiB internal execution area |
| Application capacity | 382 KiB including lead page | 450 KiB | 450 KiB native, original V3 limits for imported images |
| Application vectors | `0x0800D800` | `0x0800C800` | Native and OWON at `0x0800C800`, V3 at `0x0800D800` |
| Application updates | `tools/oscupdate.py` | `tools/ublupdate.py` | Same UBL client, plus `--upstream` and `--owon-backup` |
| Evidence | [Upstream models](docs/models.md) | SWD installation and core-reset startup on one HDS272S | ARM simulation and host fault injection only |

The V4 profiles keep the last 12 KiB of internal flash for the instrument's records and calibration. A/B refers to **Loader images**, not two applications. Only one application is installed at a time. Firmware and Loader version numbers alone cannot identify the layout. In Loader mode, check `:LOAD:LAY?` (third field) and `*IDN?` (look for `SPI1-AB` on the experimental build).

## Instrument features

| Scope and serial decode | Meter |
|---|---|
| ![Scope](docs/images/scope-decode.png) | ![Meter](docs/images/meter.png) |
| ![Generator](docs/images/gen.png) | ![Settings](docs/images/menu-root.png) |

Screenshots show FreeHDS 0.26.0 on an HDS242S.

- **Scope** offers triggering, cursors, automatic measurements and protocol decoding. **F4 → Analyze → MATH** adds FFT, channel sum or difference, average or envelope. Math and decode share working memory. See [Math channel](docs/user-guide.md#math-channel-on-the-scope).
- **Meter** supports voltage, current, resistance, continuity, diode, capacitance, frequency, hold, trends and limits.
- **Generator** supports sine, square, pulse, ramp, triangle and up to 8192 AWG2 points. AWG3 timed runs require matching FPGA gateware. Outputs start off.
- **Connectivity** includes USB SCPI, screenshots, waveform files and an optional [BLE bridge](docs/bridge-ota.md). See [host tools](tools/host/) and [panel](docs/panel.md). The UI and commands follow [OpenOSC](https://github.com/bve/OpenOSC).

## Custom FPGA gateware

The FPGA acquires samples, triggers and draws traces. The MCU draws the rest of the interface. [FreeHDS gateware](gateware/) adds deeper acquisition, segmented memory, persistence and trigger modes. See [gateware installation](docs/gateware.md), [registers](docs/gateware-registers.md) and [bench results](docs/gateware-bench.md). Restoring stock gateware changes the FPGA image only.

![Gateware comparison](docs/images/gateware-vs-stock.svg)

## Build and check packages

Use CMake 3.25+, Arm GNU Toolchain 15.3.Rel2 and Python 3. Use separate build directories for every target. See [development](docs/development.md) for prerequisites.

```sh
cmake --preset full -G "Unix Makefiles" -DUBL=ve -B build-ve
cmake --build build-ve -j8
python3 tools/ublupdate.py ve build-ve/loader.ubl
python3 tools/ublupdate.py ve build-ve/app.bin
```

The two Python commands check packages offline. Keep `app.commit` next to `app.bin`. Use `loader.ubl` for a Loader update. Raw `loader.bin` lacks the packaged CRC. Fonts use a separate `ui-font.bin`. The VG and AT profiles have build and simulation coverage only. See [target notes](docs/ubl/03-hardware-compatibility.md) and [AT32 limitations](docs/ubl/09-at32-porting.md).

## Install, update, restore

1. **Stock or upstream V3** — see [wiring](docs/hardware/README.md#connecting-to-the-mcu-swd) and [V3 installation and recovery](docs/install-recovery.md). The V3 web flasher and V3 updater cannot install V4.
2. **Migrating V3 to SPI0 V4** — [tools/ubl_swd.py](tools/ubl_swd.py) targets a specific HDS272S_1 V3 configuration and KiraLive probe. Disconnect measurement leads and outputs. Read the [bring-up guide](docs/ubl/11-bringup-guide.md) before using the tool. Preserve a full double-read backup including both NORs and option bytes. Inspect the 96 KiB log tail before allocating it to UBL.
3. **Already running the matching V4 layout** — `tools/ublupdate.py` opens USB only with `--apply`. Loader updates require an increasing version and host confirmation. Keep power and USB connected. Hold F1 at startup to request recovery. Stage 0 has no USB. If no valid Loader is available, recovery requires SWD.

```sh
python3 tools/re/backup.py --check BACKUP
python3 tools/ubl_swd.py BACKUP --build build-ve
python3 tools/ubl_swd.py BACKUP --restore-v3
python3 tests/ubl_swd_model.py BACKUP
```

These are offline checks. Replace `BACKUP` with your own double-read backup directory. Restoring V3 MCU code does not restore external files. The separate [OWON compatibility experiment](docs/ubl/02-stock-app-compatibility.md) depends on a matching stock image, unit records and FPGA content.

## Experimental SPI1 A/B and upstream applications

**Requires a different Stage 0.** The existing V29 SPI0 device cannot adopt this design through a Loader-only update. The SWD tool deliberately rejects this experimental package. Do not mix storage profiles.

```sh
cmake --preset full -G "Unix Makefiles" -B build-preboot -DUBL=ve -DUBL_SPI1_AB=ON -DLOADER_VERSION=37
cmake --build build-preboot -j8
python3 tools/ublupdate.py ve build-preboot/loader.ubl
python3 tools/ublupdate.py ve path/to/upstream/app.bin --upstream
```

Stage 0 occupies 3,704 bytes in this VE build. The linker caps it at 6 KiB within the existing 8 KiB reservation. The last 2 KiB stay unused to preserve the Stage 1 address and 4 KiB protection boundaries. Stage 1 provides recovery and BIOS commands over SCPI. Query `:UBL:BIOS?` for the validated format. Only one APP fits at a time.

**V37 FPGA patch check.** From Hardware (F3), press Right to scan the running FPGA, Primary, Golden and the OWON CRC range. On a running FreeHDS map-v1 design, Right followed by PLAY requests a one-time reload of a verified stock image and returns to recovery. BACK cancels. The module never programs the NOR. A power cycle normally selects Primary again. Every launch path checks FPGA compatibility before entering the APP. V3 and V4 describe application layouts. The tested versions both advertise FPGA-MAP:1 and can keep either the baseline or extended map 1 design. FreeHDS can also run its stock driver. With map 1 running, a verified OWON installation requires the intact stock flash range and reloads verified stock Primary. FreeHDS images without a map 1 declaration can request verified stock Primary or Golden. A running stock design has no confirmed command to load the extended design. A stock Golden in the usual custom layout changes the OWON CRC range and cannot authorize OWON boot. Only simulated reconfiguration events have been tested.

**Front panel.** Hold F1 at power-on, then release it. F1 opens Boot, F2 shows firmware and the SPI1 journal, F3 checks hardware and F4 opens Recovery. Select with Up/Down, use PLAY to run and BACK to return. The V3 lead and application entries start the same installed image. Recovery checks the APP or internal BIOS, or restarts through Stage 0 into recovery. The menu has no erase or restore command. A missing FPGA display leaves serial recovery available. Trial confirmation stays under host control.

| Boot selection | Recovery |
|---|---|
| ![V3 boot menu](docs/images/bios-upstream.png) | ![Recovery actions](docs/images/bios-recovery.png) |

For the audited HDS272S V8.6.4 backup, run this offline check with the MCU dump or its exact 450 KiB APP and a directory containing both `gd32f303-flash-a.bin` and `fpgaflash.bin` from the same unit.

~~~sh
python3 tools/ublupdate.py ve BACKUP/gd32f303-flash-a.bin --owon-backup BACKUP
~~~

With `--apply` the client sends only the APP. The Loader checks unit records and the first 1,536,000 FPGA flash bytes before accepting data and again before committing. Custom gateware or a populated Golden region can prevent startup. No FPGA or calibration data is restored. Vendor `.upp` packages are unsupported. Use F1 at power-on to return from OWON to recovery. Hardware behavior remains unverified.

The 0.26.0 binary and an unmodified build of upstream c8c3ddc (0.27.0) both passed host transfer tests and ARM simulation through the first frame, return to Loader and a second launch. These checks do not establish hardware or future release compatibility.

The client validates a tagged V3 lead page and adds a 2 KiB return page before the unchanged file. The application runs at its original address. Upstream's updater and browser flasher still expect V3. In the experimental Loader, `:UBL:BOOT?` lists verified vector addresses. Use `:UBL:BOOT 0800D800` for a one-time start of the imported application. The lead and application vectors are two routes into the same image. Invalid targets are rejected.

The first update seeds A from the working internal Loader and streams the new version into B. Later updates write the inactive slot directly. Stage 0 copies changed pages to internal flash for execution, then either confirms the trial with the host or restores the previous version on restart. See [storage map, commands and test limits](docs/ubl/12-spi1-ab.md).

## Verification and references

The original VE V4 build started after a core reset on one HDS272S. Full readback matched, the FPGA reported ready and loop and frame counters advanced. Cold power-up, USB recovery, hardware rollback and measurement accuracy still require bench tests. The experimental SPI1 build has **not** been flashed to the instrument.

[Verification report](docs/ubl/10-test-report.md) · [V4 partitions](docs/ubl/04-flash-layout.md) · [Update protocol](docs/ubl/07-update-protocol.md) · [Boot recovery](docs/ubl/06-power-loss-recovery.md) · [Research](docs/re/) · [Changelog](CHANGELOG.md)

## License

GPL-3.0 ([LICENSE](LICENSE)), except `bridge/` (the BLE bridge's ESP32-C3 firmware), which keeps its
MIT licence ([bridge/LICENSE](bridge/LICENSE)), and the few files of `flasher/` taken from Fyfar's OpenOSC Panel, MIT
under its author's notice (marked in their first line; [flasher/LICENSE](flasher/LICENSE)). Third-party: ARM's CMSIS Core headers (Apache-2.0, fetched at build
time) and the X11 misc-fixed fonts (public domain) behind the loader's fonts. The UI text is Adobe's Helvetica and Symbol
bitmaps from X11 (Copyright Adobe Systems and Digital Equipment Corporation, permissive licence in
`src/ui/COPYING-AdobeHelvetica.txt`); the meter's unit is IBM Plex Sans (SIL Open Font License 1.1,
`src/ui/OFL-IBMPlexSans.txt`); both are turned into C bitmaps by `tools/ui_fonts.py`. No OpenOSC firmware code is copied.
