# FreeHDS · full

[简体中文](README.zh-CN.md) · [Upstream FreeHDS](https://github.com/jlpoltrack/FreeHDS) · [Instrument guide](docs/user-guide.md) · [SCPI](docs/scpi.md) · [Development](docs/development.md)

FreeHDS turns an OWON handheld into a two-channel oscilloscope, a multimeter and, on S models, a waveform generator. The **full** branch adds two math traces, extended arbitrary waveforms and a redesigned boot system for the **HDS272S VE with 512 KiB of MCU flash**.

**Can it boot an upstream FreeHDS image? Yes.** The V4 SPI1 A/B BIOS imports a compatible 512 KiB V3 `app.bin` without recompiling it. We booted upstream 0.26.0 and 0.27.0 in ARM simulation. The native V4 APP has also booted on one physical HDS272S. [Check an upstream image](#experimental-spi1-ab-and-upstream-applications).

> [!WARNING]
> Installing V4 replaces the existing boot chain and APP. Back up the same instrument's MCU, option bytes and both external flash chips twice, compare the reads and keep SWD available. Disconnect measurement leads and outputs before servicing. A power loss can require SWD recovery. Experimental firmware can give incorrect readings.

## Differences from upstream

The [upstream baseline](https://github.com/jlpoltrack/FreeHDS/tree/c8c3ddcc17aa6e5be18fa67b688cba1339e2267f) keeps OWON's bootloader and stores two Loader copies inside the MCU. For V4, this branch rewrites the reset path, flash allocation, image selection and update recovery. Moving the two BIOS slots to external SPI1 flash gives the native APP **68 KiB more space**.

| HDS272S VE | Upstream V3 | full · V4 SPI1 A/B |
|---|---|---|
| Power-on | OWON → V3 Stage 0 → Loader → APP | UBL Stage 0 → Stage 1 BIOS → validated APP |
| Loader storage | Two internal 32 KiB slots | Two external 40 KiB slots and one internal 40 KiB execution area |
| APP capacity | 382 KiB including the V3 lead page | 450 KiB native. Imported V3 images retain their original limits. |
| APP vectors | `0x0800D800` | Native V4 at `0x0800C800`, imported V3 at `0x0800D800` |
| Update client | `tools/oscupdate.py` | `tools/ublupdate.py` with the matching storage profile |
| FPGA compatibility | Handled by APP drivers | Stage 1 checks the APP and FPGA before handoff and loads stock logic when needed |

**A/B protects the BIOS. There is one APP slot.** Installing an upstream APP replaces the native APP. To switch back, install your saved native package. An interrupted APP write may require uploading the APP again.

## Using the BIOS

Hold **F1 at power-on** or choose **Settings → System → Reboot to BIOS** in the native SPI1 A/B APP. F1 confirms and F4 cancels the reboot. Confirming stops measurements and turns off generator output.

On a normal boot, Stage 0 checks and starts the BIOS. The BIOS validates the APP, checks FPGA compatibility and hands control to the APP. **Routine measurements need no BIOS interaction.** If the APP fails to start, hold F1 at power-on to inspect or reinstall it.

| Goal | BIOS controls |
|---|---|
| Start the installed APP | **F1 Boot** → UP/DOWN to choose an entry → PLAY. The choice applies once. Both entries for an imported V3 image start the same APP. |
| Check the installed image | **F2 Firmware** shows the format, entry address, length, CRC and BIOS update state. Press PLAY to verify the APP again. |
| Identify the running FPGA | **F3 Hardware** shows the running design. RIGHT scans Primary and Golden. Slot CRCs identify stored contents. The active design may have loaded from either slot. |
| Diagnose a failed boot | **F4 Recovery** → UP/DOWN to select APP or internal BIOS verification → PLAY. If APP verification fails, upload a compatible package again. |

### Update the BIOS or APP over USB

These steps apply to instruments already running **VE SPI1 A/B V42+**. For a first migration from OWON or V3, read [installation and recovery](#install-update-restore). Disconnect measurement leads and outputs and keep power connected.

| Target | Files to copy to the BIOS disk root | Effect |
|---|---|---|
| Newer BIOS | A single `full.ubl` | Updates the BIOS core and matching disk module together. Preserves Stage 0 and the APP. |
| Native V4 or upstream V3 APP | `APP.BIN` and `VERIFY.OK` | Replaces the only APP. Prepare upstream images with `--upstream` first. |
| Supported OWON or OpenHDS package | `SCOPE.UPP` and `VERIFY.OK` | Installs only the MCU application. Preserves FPGA flash and the boot chain. Requires the original backup from this instrument. |

1. Follow the [USB disk guide](docs/ubl/13-bios-disk.md) to prepare APP or UPP files with `tools/ubl_disk.py`. The BIOS rejects standalone BIN and UPP files. For BIOS updates, use `full.ubl` directly.
2. Press **F4 → RIGHT** to open the experimental USB disk. Copy one row of files and safely eject on the computer. If the host has removed the disk and the BIOS still waits, press RIGHT again on V44+.
3. When **Ejected** appears, press **PLAY** to verify and install. BACK cancels before installation.
4. **For BIOS updates only**, release PLAY and wait for the trial screen. Press PLAY again within 60 seconds to keep the update. BACK or timeout restores the previous BIOS and disk module. If an APP write is interrupted, upload it again. BIOS rollback cannot restore the previous APP.

The disk temporarily borrows free SPI0 sectors and excludes measurement logs. If space runs out, use the [WinUSB updater](tools/ublupdate.py). If the BIOS itself fails to start, check whether your installed Stage 0 supports [USB rescue](#stage-0-usb-rescue-experimental). Otherwise use SWD.

## Boot and flash layout

Stage 0 checks the BIOS and handles recovery. Stage 1 runs from internal flash, validates the APP and checks FPGA compatibility before handing over control. Normal boots go straight to the valid APP. The BIOS stops running after handoff.

| MCU address range, end excluded | Size | V4 purpose |
|---|---:|---|
| `0x08000000–0x08001800` | 6 KiB | Stage 0 code |
| `0x08001800–0x08002000` | 2 KiB | V47 SPI1 A/B boot state |
| `0x08002000–0x0800C000` | 40 KiB | Stage 1 BIOS execution area including CRC |
| `0x0800C000–0x0800C800` | 2 KiB | APP commit page |
| `0x0800C800–0x0807D000` | 450 KiB | One installed APP |
| `0x0807D000–0x08080000` | 12 KiB | Preserved device records and calibration |

On the first BIOS update, the updater saves the working BIOS in A and streams the candidate into B. Subsequent updates target the inactive slot. Stage 0 copies changed pages into the execution area. An unconfirmed trial rolls back on restart. Stage 0 optionally supports USB rescue over WinUSB. The update disk runs in Stage 1. [SPI1 layout and recovery tests](docs/ubl/12-spi1-ab.md).

## Experimental SPI1 A/B and upstream applications

In BIOS mode, check that `*IDN?` contains `SPI1-AB` and the third field of `:LOAD:LAY?` is `4`. Check the upstream file offline first. Use the original APP file with its V3 lead page. Do not send a full installation image or use the V3 web flasher on a V4 device.

```sh
python3 tools/ublupdate.py ve path/to/upstream/app.bin --upstream
```

The client checks the OSLP lead page, OSAT tag, length and vectors, then prepends a 2 KiB return page at `0x0800C800`. The original file starts at `0x0800D000` byte for byte. The BIOS normally enters at `0x0800D800`. The alternate lead-page entry launches the same APP. Upstream `:SYST:LOAD` returns through the added page to Stage 0.

To install on an **already matching** device, append `--apply` to the command above. Back up meter logs first because V3 and V4 use different ring lengths. Check external fonts separately. Future upstream formats may need a new adapter.

| V40 BIOS with an imported V3 APP | Native V4 System menu |
|---|---|
| ![V3 direct and lead-page entries](docs/images/v40-upstream.png) | ![Reboot to BIOS](docs/images/v40-reboot.png) |

## Automatic FPGA switching for OWON and OpenHDS

Since V41, the HDS272S VE Stage 1 BIOS runs an FPGA compatibility patch before launching the APP. You can keep FreeHDS gateware in Primary and a stock backup in Golden. The BIOS temporarily loads stock logic when a supported APP needs it. This happens automatically, without opening F3 or rewriting FPGA flash.

| APP to launch | What the BIOS does |
|---|---|
| Native FreeHDS V4 and tested upstream V3 releases 0.26.0 and 0.27.0 | All three declare Map 1 support. Keep FreeHDS Map 1 running if active. If stock logic is already ready, the APP uses its stock driver. |
| OWON V8.6.4, OWON V8.8.2 and OpenHDS HDS272S V8 build 30469525 | Check this unit’s records and the known SPI1 layout. If FreeHDS Map 1 is running, reload the validated stock slot. With custom Primary and stock Golden, the BIOS selects Golden. |

FPGA switching leaves the APP bytes intact and changes only the running FPGA configuration. Failed checks, an unknown FreeHDS map or a reload timeout stop the handoff. V3 and V4 identify MCU layouts and do not determine the FPGA version.

**Return to FreeHDS Primary (V48)** — With stock logic running, press F3 → RIGHT to scan. If the BIOS recognizes a FreeHDS Primary and stock Golden pair, press RIGHT again. BACK cancels. PLAY rechecks the layout and powers off. Turn the instrument on manually and hold F1 to inspect the FPGA in BIOS. OWON or OpenHDS may select stock again at launch. This uses a cold start because no stock hot reload command has been verified.

**Dual boot on larger MCUs.** The current 512 KiB model holds one APP. If we add support for an MCU with enough flash for two APPs, we plan to let users select FreeHDS or an OWON/OpenHDS installation in the BIOS. We will adapt FPGA loading to that choice and test whether the BIOS can restore FreeHDS Primary without a full power cycle.

ARM simulation covers automatic switching. Physical reload timing remains unverified. See [supported FPGA layouts and switching conditions](docs/ubl/08-fpga-recovery.md) and [stock APP compatibility](docs/ubl/02-stock-app-compatibility.md).

## Build and check packages

The branch and the CMake preset share the name `full`. The preset selects APP features and fonts. **A fresh build defaults to V3.** Select the VE SPI1 A/B boot layout explicitly with CMake 3.25+, Arm GNU Toolchain 15.3.Rel2 and Python 3.

```sh
cmake --preset full -B build-v47 -DUBL=ve -DUBL_SPI1_AB=ON -DLOADER_VERSION=47
cmake --build build-v47 --target ubl_images -j8
python3 tools/ublupdate.py ve build-v47/full.ubl
python3 tools/ublupdate.py ve build-v47/app.bin
```

These commands build and check files offline. Keep `app.commit` beside `app.bin`. Use `full.ubl` for paired BIOS updates. Keep any external `ui-font.bin` with the build. The BIOS disk includes the [streaming UPP reader](src/loader/upp.c) by default. Use the [disk guide](docs/ubl/13-bios-disk.md) to prepare SCOPE.UPP and VERIFY.OK for the target unit.

## Stage 0 USB rescue (experimental)

**VE SPI1 A/B only. Disabled by default. The rescue entry and USB transfer still need hardware testing.** Append `-DSTAGE_USB_RESCUE=ON` to the CMake configure command above, then build `ubl_images`. The device must already have the rescue-enabled `stage0.bin` installed via SWD. Routine `full.ubl` updates leave Stage 0 untouched. Keep SWD available.

1. Hold **SAVE + SYSTEM** at power-on and release them after entering rescue. Rescue also starts if normal recovery returns `STOP`. Connect a USB data cable. The device uses WinUSB control transfers on EP0 (`1209:0003`) and exposes no disk.
2. Run `python3 tools/ubl_rescue.py build-v47/full.ubl` to check the package offline. For a trusted image compatible with this unit, install PyUSB and libusb and append `--apply` to write it. Keep power connected during the write. After success, release the rescue keys and power cycle.
3. [Rescue](boot/rescue.c) buffers the 40 KiB Loader core in SRAM, checks the header and CRC32, writes internal flash, verifies readback and resets the A/B journal. **Even with a full package, rescue leaves `loader.disk` untouched.** A mismatched module can leave USB disk mode unavailable. If the external journal reset fails, the old mirror may return on the next boot.

V47 with USB rescue uses 5849 B of the 6144 B Stage 0 budget and 40968 B of static RAM (Arch WSL, Arm GCC 15.3.1). Install Stage 0 over SWD to enable fast boot. A confirmed Loader with a matching CRC skips the Stage 0 SPI1 probe. Stage 1 still checks the FPGA. [Offline tests](tests/ubl_rescue.c) cover packet handling, invalid input, write failures and mirror recovery. USB enumeration, keys and power loss still need hardware testing.

## Install, update, restore

| Current installation | Next step |
|---|---|
| OWON or upstream V3 | Start with [model support](docs/models.md), [SWD wiring](docs/hardware/README.md#connecting-to-the-mcu-swd) and the [V3 guide](docs/install-recovery.md). V4 requires a separate migration. |
| V4 SPI0, including V29 | SPI1 A/B requires a different Stage 0. A Loader-only update cannot migrate it. [ubl_swd.py](tools/ubl_swd.py) supports the earlier V3 → SPI0 procedure and rejects SPI1 packages. |
| V4 SPI1 A/B V42+ | Use the matching UBL client. BIOS updates require a newer version and confirmation via PLAY or the WinUSB client. Keep power and USB connected. See the [bring-up guide](docs/ubl/11-bringup-guide.md). |

[OWON and OpenHDS compatibility](docs/ubl/02-stock-app-compatibility.md) is a separate experiment limited to audited V8 images, same-unit records and compatible FPGA content. The APP import does not restore the factory bootloader. The disk workflow requires the verification file described in the [disk guide](docs/ubl/13-bios-disk.md).

## Verification and limits

### V47 boot time on one HDS272S VE

We kept the BIOS and FPGA flash layout fixed and changed only the installed APP and its commit record. Times run from an SWD core reset until VTOR points to the APP at 0x0800C800. They exclude cold power-up and the APP’s own display initialization.

| APP | First reset after installation | Next reset |
|---|---:|---:|
| FreeHDS V4 | 157 ms | 138 ms |
| OpenHDS 30469525 | 3170 ms | 3165 ms |
| OWON V8.6.4 | 3169 ms | 3184 ms |

A separate OWON trace showed about **3 seconds reading and checking 1600 KiB of SPI1 flash** in Stage 1. OpenHDS uses the same check. An FPGA reload is conditional and its duration was not measured. [Trace and method](docs/ubl/08-fpga-recovery.md#v47-spi1-trace)

### Other tests and limits

- **V43 on HDS272S VE** booted the existing native APP after an SWD installation of the rescue-enabled Stage 0, BIOS and disk module. The full 512 KiB MCU readback matched, the frame counter advanced and the FPGA reported ready. This test covered normal startup after a core reset.
- **One HDS272S VE** migrated from V29 SPI0 to V40 SPI1 A/B over SWD. The full 512 KiB readback matched, including the preserved 12 KiB. After a core reset the native APP ran at `0x0800C800`, its loop counter advanced and the FPGA reported ready.
- **ARM simulation** booted upstream 0.26.0 and 0.27.0 to their first frame, returned to V40 and relaunched through the lead page. The native reboot menu passed in all three instrument modes.
- **Still to verify on hardware** are upstream APP boot, cold power-up, rollback under power loss, USB disk updates and measurement accuracy. VG and AT profiles have separate [hardware limits](docs/ubl/03-hardware-compatibility.md).

## Instrument features

| Scope and serial decode | Meter |
|---|---|
| ![Scope](docs/images/scope-decode.png) | ![Meter](docs/images/meter.png) |
| ![Generator](docs/images/gen.png) | ![Settings](docs/images/menu-root.png) |

Screenshots show FreeHDS 0.26.0 on an HDS242S.

- **Scope** offers triggering, cursors, measurements and protocol decoding. From the grid, **hold CH1/2** for M1 and **hold Measure** for eight shortcuts. Use F4 → Second trace to add M2. Both traces run on the original GD32. Save a stopped voltage result to R1–R4, export its samples or switch M1 to a 512–4096 point FFT. Select P1–P5 on the spectrum and pin up to four readings each for time and FFT on the main grid. Math and decode share working memory. See [Handheld controls](docs/math.md) and [MATH1 commands](docs/math-scpi.md).
- **Meter** supports voltage, current, resistance, continuity, diode, capacitance, frequency, hold, trends and limits.
- **Generator** supports sine, square, pulse, ramp, triangle and up to 8192 AWG2 points. AWG3 timed runs require matching FPGA gateware. Outputs start off.
- **Connectivity** includes USB SCPI, screenshots, waveform files and an optional [BLE bridge](docs/bridge-ota.md). See [host tools](tools/host/) and [panel](docs/panel.md). The UI and commands follow [OpenOSC](https://github.com/bve/OpenOSC).

## Custom FPGA gateware

The FPGA acquires samples, triggers and draws traces. The MCU draws the rest of the interface. [FreeHDS gateware](gateware/) adds deeper acquisition, segmented memory, persistence and trigger modes. See [gateware installation](docs/gateware.md), [registers](docs/gateware-registers.md) and [bench results](docs/gateware-bench.md). Restoring stock gateware changes the FPGA image only.

![Gateware comparison](docs/images/gateware-vs-stock.svg)

## TODO

- [ ] Design a two-APP layout and BIOS boot menu for larger MCUs. Test FPGA switching in both directions, especially the return from stock logic to FreeHDS Primary.

## Further reading

[Boot architecture](docs/ubl/05-boot-architecture.md) · [Update protocol](docs/ubl/07-update-protocol.md) · [Recovery](docs/ubl/06-power-loss-recovery.md) · [Verification report](docs/ubl/10-test-report.md) · [Research](docs/re/) · [Changelog](CHANGELOG.md)

## License

GPL-3.0 ([LICENSE](LICENSE)), except `bridge/` (the BLE bridge's ESP32-C3 firmware), which keeps its
MIT licence ([bridge/LICENSE](bridge/LICENSE)), and the few files of `flasher/` taken from Fyfar's OpenOSC Panel, MIT
under its author's notice (marked in their first line; [flasher/LICENSE](flasher/LICENSE)). Third-party: ARM's CMSIS Core headers (Apache-2.0, fetched at build
time) and the X11 misc-fixed fonts (public domain) behind the loader's fonts. The UI text is Adobe's Helvetica and Symbol
bitmaps from X11 (Copyright Adobe Systems and Digital Equipment Corporation, permissive licence in
`src/ui/COPYING-AdobeHelvetica.txt`); the meter's unit is IBM Plex Sans (SIL Open Font License 1.1,
`src/ui/OFL-IBMPlexSans.txt`); both are turned into C bitmaps by `tools/ui_fonts.py`. No OpenOSC firmware code is copied.
