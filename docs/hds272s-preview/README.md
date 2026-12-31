# [Discussion] HDS272S firmware contributions and the flash budget for 512 KiB boards

Thanks for maintaining FreeHDS! When debugging power supplies on my HDS272S, I often want to see ripple, its spectrum and slow DC drift together. I started with Simplified Chinese support and ended up adding several tools for that workflow.

**Which part would you like to review first, and how much application flash should a default build leave free?** The full local build fits by 136 bytes. Section 9 shows how I recovered 3,624 bytes and what that costs in SRAM and SPI traffic.

I work on `feat/math-channel` in my [FreeHDS fork](https://github.com/AndreaFrederica/FreeHDS). The [firmware snapshot for this discussion](https://github.com/AndreaFrederica/FreeHDS/tree/791078354e4f473387893e45b170f03dcd93b9ad) is available for review. The host renderer uses synthetic inputs and simulates the FPGA layer on the main screen. The screenshots illustrate the UI. Measurement accuracy still needs bench testing.

## 1. FFT on the scope screen or in a dedicated view

The purple M channel shares the grid with the yellow CH1 trace. Its footer shows dB per division and the frequency span. On the dedicated FFT page, AUTO switches between split and full screen, and HOR adjusts the vertical scale.

| M channel over CH1 | Split FFT view |
| --- | --- |
| ![M channel over CH1](images/overlay.png) | ![Split FFT view](images/fft.png) |

| Full-screen spectrum | Peaks, THD+N, SINAD and ENOB |
| --- | --- |
| ![Full-screen spectrum](images/fullfft.png) | ![Peaks, THD+N, SINAD and ENOB](images/metrics.png) |

## 2. Background meter trend

The green trace below covers one minute while the scope stays at 1 ms/div. The meter can also show just the reading. Selecting a current range prompts the user to check the input jacks.

![One-minute DC trend over two scope channels](images/scope-dmm.png)

## 3. Meter digits and probe controls

Both digit styles share the range bar and MIN, AVG and MAX readings. A build can include either style or both.

| Antialiased Plex digits | Seven-segment digits |
| --- | --- |
| ![Antialiased Plex digits](images/probe-clamp.png) | ![Seven-segment digits](images/probe-segments.png) |

Tap CH1/2 on the meter screen to switch the function keys to probes. F1 and F2 select V or mV for a voltage-output current clamp. F3 selects PT100 or PT1000. F4 cycles through K, J, T, E and N thermocouples. HOR toggles the trend graph. The meter remembers that choice across restarts.

| PT100 and raw resistance | Type K temperature trend |
| --- | --- |
| ![PT100 and raw resistance](images/probe-rtd.png) | ![Type K temperature trend](images/probe-tc.png) |

Hold CH1/2 for temperature settings or HOR for the clamp ratio and input mode.

| Temperature probe settings | Current clamp settings |
| --- | --- |
| ![Temperature probe settings](images/temperature.png) | ![Current clamp settings](images/clamp-settings.png) |

## 4. Waveform math and analysis

The main screen supports addition, subtraction, averaging and envelope traces. The dedicated pages also cover XY, transfer measurements, sweeps, record statistics, mask testing and pulse events.

| CH1 + CH2 | CH1 − CH2 |
| --- | --- |
| ![CH1 + CH2](images/add.png) | ![CH1 − CH2](images/sub.png) |

| Average | Envelope |
| --- | --- |
| ![Average](images/avg.png) | ![Envelope](images/env.png) |

| XY plot | Gain and phase |
| --- | --- |
| ![XY plot](images/xy.png) | ![Gain and phase](images/gain.png) |

| Simulated low-pass response | Record statistics |
| --- | --- |
| ![Simulated low-pass response](images/bode.png) | ![Record statistics](images/record.png) |

| Mask test | Runt pulse location |
| --- | --- |
| ![Mask test](images/mask.png) | ![Runt pulse location](images/pulse-events.png) |

## 5. Protocol statistics and SCPI

The decoder can jump from statistics to individual errors. The two examples below use different UART captures. For sweep automation, `BODE:STAT?` reports progress and `BODE:DATA?` returns frequency, gain and phase.

| UART events | Error and sampling statistics |
| --- | --- |
| ![UART events](images/scope-decode-table.png) | ![Error and sampling statistics](images/stats.png) |

## 6. Scope shortcuts

CH1/2, HOR and TRIG bring up contextual actions on F1–F4. I would like to discuss these bindings separately so users can weigh in on familiar key sequences.

| Channel, coupling and probe | Acquisition, record length and timebase |
| --- | --- |
| ![Channel, coupling and probe](images/quick-ch.png) | ![Acquisition, record length and timebase](images/quick-hor.png) |

![Trigger source, edge and sweep](images/quick-trig.png)

## 7. Language and voltage warnings

Menu language and measurement labels have separate settings. For example, a user can keep English measurement abbreviations in a Simplified Chinese UI. The second screenshot shows the on-screen voltage warning enabled with key flashing disabled.

| System language | Independent warning LED control |
| --- | --- |
| ![System language](images/menu-system.png) | ![Independent warning LED control](images/warning-led.png) |

## 8. Generator and waveform files

F1 cycles through the waveform library, including DMX, inverted DMX and RDM. The existing export volume stays read-only. A second, writable FAT12 volume holds `WAVE0.AWG` through `WAVE9.AWG`. With the output off, load a file from the menu or send `SOUR:ARB:FILE 0`. The firmware checks the CRC and interpolates 2–1,024 samples into the 8,192-entry DDS table.

| File selection | Eight-point user waveform |
| --- | --- |
| ![File selection](images/awg-files.png) | ![Eight-point user waveform](images/gen-user.png) |

## 9. Fitting the full build into 391,168 bytes

I compared three layouts with the same local features and Arm GCC 13.3.0. The first two sizes come from linker overflow reports. The last is the actual `app.bin` size. The baseline already includes the features above.

![Application flash usage relative to the linker limit](images/flash.png)

| Translation layout | Application bytes required | Margin |
| --- | ---: | ---: |
| UTF-8 pool, internal index | 394,656 B | 3,488 B over |
| 9-bit stream, internal index | 391,856 B | 688 B over |
| 9-bit stream, SPI0 index | 391,032 B | 136 B free |

### Where the 3,624 bytes came from

- **Packing the text saved 2,800 bytes.** Contributors edit ordinary strings in `zh_cn.inc`. The generator shares substrings and encodes ASCII characters and Chinese glyph IDs in 9 bits. The stream for 445 translations occupies 1,589 bytes in MCU flash. Each index entry uses 11 bits for the symbol offset and 5 for the length. The build rejects entries that exceed those limits.
- **Moving the index saved another 824 bytes net.** The 890-byte index follows the Chinese glyphs and Plex digits in an 11,831-byte SPI0 pack. A successful English key lookup reads two index bytes. The simulated bus transferred six bytes including the command and address. Menu latency and redraw cost still need hardware measurements.
- **The pack must match the firmware.** The installer and boot code check length and CRC32. A missing or damaged pack falls back to English and built-in digits. Profiles with room can set `FREEHDS_EXTERNAL_INDEX=OFF` to keep the index on the MCU.
- **Decoding uses 416 bytes of SRAM.** Eight rotating 52-byte UTF-8 buffers hold a full row of measurement labels. Callers must copy any text they need beyond the next seven successful lookups. The full build leaves 6,364 bytes after static allocation, including 4,096 reserved for the stack.

### Other changes I would split into separate reviews

These changes were already present in the comparison above. I only counted the two translation changes in the 3,624-byte saving.

- **Shared settings code.** Read-only descriptors handle availability and saved preferences for persistence, interpolation and thin traces. Several settings exports now walk a table of field offsets and share formatting code.
- **Flash placement.** `CODE_PATH(HOT)` and `CODE_PATH(COLD)` let a function declare its placement. Moving infrequent menu actions, diagnostics and file operations out of zero-wait flash leaves space there for time-critical code. The linker checks the boundary.
- **Scratch RAM.** Decoder bits and mutually exclusive FFT, XY, Bode and other analysis buffers share an 8 KiB union with a compile-time size check. Decoded events live separately so a host can still read them while a plot is open.

### Changes to existing FreeHDS code worth reviewing separately

The following changes affect the build, updates or diagnostics even when the UI is in English. The **3,624 B** above measures only the translation changes. The sizes below describe individual resources or buffers. [Compare upstream with the fork](https://github.com/AndreaFrederica/FreeHDS/compare/1b0f85d375b50e0bbad68727f338a3c22a30d537...791078354e4f473387893e45b170f03dcd93b9ad).

**Build and update path**

- **Selective LTO.** I enabled link-time optimization for the application decoder and UI group and a larger set of objects in SPI0 builds. Files with placement or entry-point constraints need individual review. The loader targets use their own flags. I extended the existing hot/cold rules to cover analysis, spectrum, the waveform disk and command tables. Measurement and record reads on both FPGA backends, frame output and SCPI streaming have explicit hot paths. [Build rules](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/CMakeLists.txt) · [Linker layout](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/ld/app.ld.in)
- **Embedded loader copy.** Upstream already stores a slot B patch. I added independent 2 KiB compression blocks for the slot A copy embedded in the app. The v28 payload went from 25,140 to 22,211 B. That 2,929 B gross reduction excludes the 44 B metadata and decoder code. The B patch occupies 679 B. Reconstruction now uses a 2 KiB page buffer in place of a 256 B chunk. The updater checks the reconstructed CRC before erase and verifies flash after programming. I would review stack usage and interrupted updates separately. [tools/mkslots.py](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/tools/mkslots.py) · [src/loader_update.c](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/src/loader_update.c)
- **Diagnostic compatibility.** SPI0 builds replace eligible application log format strings with short IDs and retain the arguments. The build generates a collision-checked `log_ids.json` with 151 formats for this snapshot. Reading those messages in full requires the matching dictionary. The gateware marker stays literal. Would you want this opt-in so existing log readers can keep the human-readable format? [tools/log_ids.py](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/tools/log_ids.py) · [src/log.h](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/src/log.h)

**Shared code and stored data**

- **Formatting and menus.** Auto Setup, scope keys and display text share `ui_scope_join`. Flash reports, flash self-test and screenshot status use the same bounded text writer. The scope controls reuse menu choice lists. The meter and scope overlay share trend rendering. [src/textwin.c](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/src/textwin.c) · [src/ui/widgets.c](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/src/ui/widgets.c)
- **Settings.** Language, readout, sensor, meter style, trend and warning LED preferences use reserved record bytes. Existing field offsets and zero defaults matter for older settings. The display option table also keeps a saved preference when the current FPGA lacks that feature. [src/settings_record.h](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/src/settings_record.h) · [src/settings.c](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/src/settings.c)
- **Glyph storage.** The SPI0 pack contains 412 tightly packed 11×11 glyphs (6,232 B), Plex outlines (4,709 B) and the 890 B index. The renderer expands each glyph in its 22 B output buffer. Plex uses repeated rows and edge deltas with a 48 B streaming window. Seven-segment digits use shared stroke coordinates and per-character masks. [tools/ui_fonts.py](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/tools/ui_fonts.py) · [src/ui/gfx.c](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/src/ui/gfx.c) · [src/ui/meter_screen.c](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/src/ui/meter_screen.c)

**RAM and computation**

- **FFT and sweep.** The packed real FFT reuses the generator's sine, exponential and logarithm routines. Handheld analysis and SCPI spectrum queries partition the existing deep-read buffer for samples and FFT scratch. The Bode zoom saves only the 51 points it overwrites. These lifetimes are separate from the 8 KiB workspace described above. [src/spectrum.c](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/src/spectrum.c) · [src/scope_workspace.h](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/src/scope_workspace.h)
- **Decoder and meter.** Each decoded event occupies 10 B with two-byte alignment, so 514 DMX events fit in 5,140 B. The 32-bit value may be halfword-aligned. Meter mode borrows the record buffer for its trend. Concurrent scope monitoring requires a dedicated 1,944 B trend buffer. [src/decode/decode.h](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/src/decode/decode.h) · [src/modes.c](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/src/modes.c)
- **AWG playback.** The two 1,024-sample banks occupy 4,096 B. The file reader uses a 512 B scratch sector. The generator interpolates entries as it fills the DDS table, avoiding a separate 8,192-sample expansion buffer in MCU RAM. [src/genuser.c](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/src/genuser.c) · [src/wave_disk.c](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/src/wave_disk.c)

I would keep the loader, log format and LTO changes out of the first UI PR so each can be reviewed and measured independently.

### How much room does each cut leave?

I rebuilt 14 configurations from 7910783 with Arm GCC 13.3.0, Release and SPI0 fonts. Each row below keeps all previous cuts. The gain depends on which features still share code.

![Free application flash after each cumulative cut](images/profiles.png)

| Cumulative change | App size | Step saving | Free flash |
| --- | ---: | ---: | ---: |
| Full | 391,032 B | — | **136 B** |
| Remove keypad | 389,832 B | 1,200 B | **1,336 B** |
| Remove Record | 387,440 B | 2,392 B | **3,728 B** |
| Remove SCPI spectrum (compact) | 386,936 B | 504 B | **4,232 B** |
| Remove Chinese | 380,220 B | 6,716 B | **10,948 B** |
| Remove Plex digits | 378,884 B | 1,336 B | **12,284 B** |
| Remove handheld analysis | 362,808 B | 16,076 B | **28,360 B** |
| Remove probe shortcuts (minimal) | 362,432 B | 376 B | **28,736 B** |

**Alternative builds.** Each row starts from full. Compact keeps Chinese and both digit styles.

| Configuration | App size | Free flash |
| --- | ---: | ---: |
| Plex digits only | 390,336 B | 832 B |
| Seven-segment only (classic) | 389,784 B | 1,384 B |
| Compact, internal index | 387,832 B | 3,336 B |
| English only, both digit styles | 384,380 B | 6,788 B |
| English only, seven-segment only | 382,980 B | 8,188 B |
| Plex only, handheld analysis off | 373,868 B | 17,300 B |

**Earlier development builds.** These local logs predate the 9-bit conversion and AWG integration. The feature set changed during development, so the figures give historical context.

| Earlier configuration | Free flash |
| --- | ---: |
| Full after FFT layout fixes | 160 B |
| Plex only | 896 B |
| Seven-segment only | 1,448 B |
| Compact | 4,224 B |
| English only | 10,496 B |
| English and seven-segment only | 11,896 B |
| Plex only, handheld analysis off | 17,400 B |
| Full with separate warning LED control | 24 B |

Switching to `-Oz` produced no further reduction locally. I plan to repeat the size checks with the project's Arm GNU 15.3.Rel2 toolchain before submitting a PR. Stage 0 and both loader binaries matched byte for byte across the profiles. All 20 targeted host tests passed on Windows with sanitizers disabled, including checks for all 445 translations, corrupt-index fallback, UI rendering and waveform file I/O.

**Would you prefer a smaller default profile with a minimum free-space check in CI?** Would a separate full profile that requires a matching SPI0 pack be acceptable? Which features should the default include?

## 10. Separate hardware question: has anyone tried an AT32F403AVGT7 on an HDS272S?

I am looking into more SRAM for analysis and display buffers on the original LQFP100 footprint. The firmware changes above target the existing MCU.

The **AT32F403AVGT7** offers 1 MiB of flash and up to 240 MHz. Table 2, note 2 describes the 96 and 224 KiB SRAM options. Selecting 224 KiB reduces zero-wait flash from 256 to 128 KiB. That would require checking code placement and timing again. [AT32F403A datasheet](https://www.arterychip.com/file/download/1959)

The **GD32F403VKT6** offers 128 KiB of SRAM and 3 MiB of flash, split into 256 KiB of code flash and 2,816 KiB of data flash. Its USBFS register interface differs from the GD32F303 USBD peripheral and would require a driver port. [GD32F303 datasheet](https://www.gd32mcu.com/data/documents/datasheet/GD32F303xx_Datasheet_Rev2.2.pdf) · [GD32F403 datasheet](https://www.gd32mcu.com/data/documents/datasheet/GD32F403xx_Datasheet_Rev1.5.pdf)

![Preliminary LQFP100 and FPGA bus pin review](images/pinmap.png)

I compared the 100 pin positions for the original MCU and these two candidates. Supply, ground, reference, crystal, reset, boot, SWD and USB data pins line up. The 16 data, eight address and three control signals have corresponding alternate functions. Some board connections are inferred. I have yet to test either replacement on this board.

One concern is the AT32 ROM bootloader. The application can use PA2/PA3 for the meter, but table 3 maps bootloader USART2 to PD5/PD6 on the VGT7. PD5 drives the FPGA write enable and PD6 is involved in meter control. I would first check PA1 power hold, reset bus levels and 16-bit XMC timing over SWD, followed by keys, SPI, USB, meter operation and calibration recovery.

Has anyone tested a swap or XMC timing on this board? Board revisions, part numbers and startup observations would help. The upstream 1 MiB HDS242S is a useful reference. [Upstream model notes](https://github.com/jlpoltrack/FreeHDS/blob/1b0f85d375b50e0bbad68727f338a3c22a30d537/docs/models.md#the-1-mb-boards)

### A. Could an AT32 feed the original LCD through a short FPGA FIFO?

The current MCU renders five 48-row bands through a 7.5 KiB buffer. The EG4X20 holds one 320 × 240 × 4-bit UI frame (37.5 KiB) and combines it with the traces. That frame takes 38 of the 64 ERAM9K blocks. The current design budgets all 64, plus all 16 ERAM32K blocks for acquisition. [MCU renderer](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/src/frame.c) · [FPGA memory budget](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/docs/gateware-plan.md#L42)

![Current and proposed HDS272S display paths](images/at32-display.png)

I would keep the mainboard, EG4X20 and LCD. With the AT32 in 224 KiB mode, the MCU could render into a back buffer while DMA feeds the front buffer to a new FPGA FIFO over XMC. The FPGA would keep panel timing and trace composition. This requires continuous scanout even for a static menu, frame-boundary swaps, and a replacement for the existing screenshot reader's random access to the stored UI frame. [Screen readback](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/gateware/rtl/shot.v)

| Illustrative AT32 SRAM allocation | KiB |
| --- | ---: |
| Current static allocation less the band buffer, before porting | 50.3 |
| Two 4-bit UI frames | 75 |
| Additional FFT scratch | 32 |
| Additional history and sample storage | 48 |
| Stack allowance | 8 |
| **Unallocated before port-specific costs** | **10.7** |

At 38,400 bytes per frame, 30, 60, 66.5 and 100 frames/s require 1.15, 2.30, 2.55 and 3.84 MB/s of UI payload respectively. FreeHDS targets about 66.5 Hz. During active pixels, 6.58 MHz at 4 bits/pixel consumes 3.29 MB/s. A full 2 KiB FIFO covers about **0.62 ms** at that rate. The current GD32 code cites 0.17 µs per 16-bit write (~11.8 MB/s). The deciding measurement is the longest gap between AT32 DMA bursts under simultaneous acquisition, USB and other bus traffic. [Panel timing](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/gateware/rtl/panel.v#L4) · [GD32 write timing](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/src/lcd.c#L82)

If two ERAM9K blocks suffice for the FIFO, replacing the 38-block store could free **36 blocks**. In 512 × 16 mode that is 36 KiB. Dedicating all of it to one 8-bit channel gives a theoretical ceiling of **102,400 samples** including the current 65,536. This needs a new capture controller, address mapping and timing validation. FFT or filter buffers would compete for the same space.

I would first bring up SWD, power hold, clocks and XMC on the existing gateware, then verify SPI, USB, the meter, calibration and recovery. Next I would verify the SRAM setting by readback, test double buffering, and instrument FIFO underruns before changing capture depth. Has anyone measured DMA service gaps or tried flow control on this XMC bus?

### B. Could an LCD interposer add external memory without replacing the MCU?

A second experiment could keep the GD32 and put a small board **between the mainboard LCD connector and the original panel**. A companion FPGA with SDRAM or PSRAM could own display refresh and store captured records. This would avoid routing new wires under the EG4X20 BGA. Both options are proposals awaiting bench tests.

![LCD interposer with external RAM and a proposed return path](images/lcd-interposer.png)

1. **Start with RGB pass-through.** Verify the connector pinout, pitch, voltages, clock edge, reset, initialization, backlight and clearance. A replacement printed bracket could provide space. Mirror RGB565, pixel clock, DE and sync into RAM while keeping the original display working. One RGB565 frame takes 150 KiB. This gives screen history only. [Current LCD outputs](https://github.com/AndreaFrederica/FreeHDS/blob/791078354e4f473387893e45b170f03dcd93b9ad/gateware/rtl/fh_top.v#L26)
2. **Move refresh to the adapter.** With custom gateware at both ends, reuse the connector for a framed link carrying UI updates, trace columns, control messages and tagged sample blocks. The companion drives the LCD locally. It could recreate low-speed panel controls from serialized commands. Moving UI storage off the EG4X20 would also require moving or redesigning composition and screenshot readback.
3. **Prove readback.** The present RTL drives the LCD pins as outputs. Check the PCB for buffers and the FPGA bank for bidirectional support before trying a turnaround protocol or a separate return wire. Test arbitration, sequence numbers, CRC, overflow reporting and record retrieval under load.
4. **Measure capture bandwidth.** For scale, 16 MiB of usable sample RAM holds 16,777,216 one-byte samples, about 67 ms at 250 MS/s. Sustaining that rate requires 250 MB/s before overhead. A 16-bit link at the existing 6.58 MHz pixel clock carries at most 13.16 MB/s at one transfer per clock. I would start with stopped records, segmented transfers or decimated data and measure the link and RAM bandwidth while the LCD is scanning.

Does anyone have a verified LCD connector drawing, signal-integrity measurements at higher clocks, or experience with a compact FPGA and external RAM that fits this enclosure? I would particularly like to know which pins can safely carry a return channel and whether the extra switching affects analog noise.

## Proposed PR order

1. Start with the meter digit selector and range bar, with English previews and focused tests.
2. Agree on the size budget and build switches, then review the font pack, translation encoder and external index individually.
3. Submit background metering, FFT/MATH, decoder statistics, generator storage and key bindings independently. Document the stock and FreeHDS FPGA paths for any change that depends on gateware.

Would you start with the meter UI or the flash budget and build profiles?
