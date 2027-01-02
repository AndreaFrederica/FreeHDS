# Math traces on the handheld

[简体中文](math.zh-CN.md) · [Instrument guide](user-guide.md#math-channel-on-the-scope) · [Commands and data formats](math-scpi.md)

This guide covers the **full** application with `MATH1` on the original GD32F303VE. It runs with the OWON FPGA image and with supported FreeHDS gateware. The 320 × 240 screenshots come from GD32 simulation. Images marked FreeHDS Map 1 use the open FPGA RTL. The other examples use the OWON register model.

## Get a difference trace

1. Enable both inputs and select normal acquisition. Check each channel's probe factor and vertical range. Leave the channel controls with **Back**.
2. **Hold CH1/2** on the grid. First use starts with the violet CH1 − CH2 trace. Later uses recall your last formula. If the screen asks for an input, use **F2** to enable it while running.
3. Use **Up/Down** to move the zero, **Left/Right** to step through 1–2–5 scales and **Auto** to fit this trace. Hold an arrow for repeated adjustments.
4. Press **F4**, select **Layout** with the arrows, then **F4** to apply the displayed choice. **Math only** hides the inputs while both ADCs keep sampling. The other choices are the normal overlay, CH1 with math or CH2 with math.
5. Press **Play** to stop. Try different operations on the same capture. **Back** leaves the editor and keeps the trace. Hold **CH1/2** again on the grid to hide math.

Holding CH1/2 while the physical channel controls are open still switches that input on or off. The channel menus also have a **MATH** shortcut. The older **F4 → Analyze → MATH** page retains the quick position and scale choices.

![Two math traces and measurements](images/math-dual.png) ![A cursor on a matching event](images/math-events.png)

## Front panel

| With a time trace selected | Action |
|---|---|
| CH1/2 | Cycle M1 → M2, if present → CH1 → CH2 → M1. The small arrow points to the selected math trace. |
| F1 | Browse operations. Left/Right jump between groups, Up/Down change the operation. F3 opens presets. F4 finishes. |
| F2 | Change a parameter. Up/Down or F1/F2 choose the row, Left/Right change it and F3 switches between fine and coarse adjustments where available. |
| F3 or Measure | Cycle Trace, Measure, Cursors and Events. Binary operations add Delay. Power adds its own page. |
| Hold Measure | Open presets. Arrows select the bank. F1–F4 apply one formula. Back cancels. |
| F4 | On Trace, browse tools. Select with arrows, apply with F4, cancel with Back. On Measure, Power or Delay, open **Pin readings**. |
| Back | Close the current editor or return from a measurement page. Another Back returns control to the scope. |

**Edits are live.** Back from a formula or parameter returns to the graph with the changes kept. Merely opening a preset bank or a reference confirmation leaves the trace or slot intact.

| Presets | F1 | F2 | F3 | F4 |
|---|---|---|---|---|
| 1 | CH1 − CH2 | Low-pass difference | Moving RMS of difference | Power |
| 2 | Absolute difference | Low-pass A | Smoothed derivative of A | DC-removed integral of A |

A preset resets the selected trace's position and scale. It keeps the other expression and all shared parameters. The single-input presets use the selected A input.

## Build an expression

Choose the first operation with F1, finish with F4 and open **F2 → Then**. The second list contains the compatible operations. For example, start with CH1 − CH2 and choose Abs. To differentiate a filtered signal, start with LPF, adjust Cutoff and choose d/dt under Then. In **Power → Then → Integral**, the displayed unit becomes joules.

M1 and M2 have independent expressions, input selections, vertical positions and scales. They **share** gain, bias, log reference, cutoff, Q, sample count, current conversion, CH2 time shift, reference slot and event settings. Each stage has independent filter history. Selecting FFT on M1 temporarily suspends M2. Switching back to a time operation resumes it.

| Task | Choices and interpretation |
|---|---|
| Combine inputs | Sum, difference, reverse difference, product, ratio, min, max and arithmetic mean. A selects a channel and B is the other one. Fixed-order operations show their channel order. |
| Transform | Input, invert, absolute value, square, square root, gain plus offset and 20 log₁₀ of the absolute ratio to a reference voltage. |
| Smooth or filter | Moving average, median, exponential average, five-point Savitzky–Golay, low/high/band pass, adjustable notch and 50/60 Hz notches. Cutoff must be below half the sample rate. |
| Inspect change | First difference, smoothed five-point derivative, trapezoidal integral, integral after subtracting the visible mean, moving RMS and peak-to-peak trend. |
| Compare acquisitions | Average and Envelope retain per-column history. Their numeric readings and raw replay describe the latest acquisition. Average blends by 1/16 after the first 16 frames. |

A moving window uses 3–31 samples in odd steps. The two five-point fits need four earlier samples and report the value centred two samples back. Filter state starts at the first visible sample. Panning a stopped record can change a filter transient or integral origin. A missing operand starts a new continuous interval. Undefined ratios and negative square roots create gaps. **CLIP** means an input reached the ADC limit.

## Keep live readings on the grid

To keep the second strongest peak in view, start on the FFT **Peak** page.

1. Press **F3** twice for **Peaks**, then **Right** for P2. The chosen peak turns pink. If it is outside a zoomed band, the display pans to it.
2. Press **F4**, then **F1** to pin its frequency. Press **Right** once and **F2** to pin its amplitude.
3. Press **Back** to see the spectrum, then **Back** to return the keys to the scope. The readings keep updating while math is visible. Press **Play** to freeze the acquisition.

![Selecting P2](images/math-peak-select.png) ![Pinning four readings](images/math-pin-editor.png)

**Left/Right** browse items and **Up/Down** jump between groups. **F1–F4** choose slots. Press the same slot again to remove a reading, or choose **Clear** and press its slot key. Moving a pinned reading to an occupied slot swaps the two. Empty slots take no space.

Use **F4** on Measure, Power, Delay, Peaks, Harmonic or THD+N. You can also reach **Pin readings** from the time trace's **F4** tools or **F2** in the spectrum. The time trace and spectrum each remember four items. A missing result shows `--` until fresh data is available.

![P2 and distortion on the scope](images/math-fft-pins.png) ![Power and phase on the scope](images/math-power-pins.png)

Labels follow the scope's readout language. Each reading uses the same small black patch as a channel measurement, with the waveform visible between readings. Pinned values replace the default rows on the Peak page. Hiding math restores the full channel selection.

### What changes with the FPGA

The same APP selects its drawing mode automatically at startup and after FPGA recovery. No menu setting or FPGA update is needed. On the scope, open **Settings → System → FPGA image** and check **Running**. **Stored image** shows the copy available for installation, which can differ from the one in use.

| Active FPGA | With math readings pinned on the scope |
|---|---|
| OWON | The display has an estimated limit of 8,192 runs of one colour per frame. The scope keeps up to two channel readings alongside the pins, one per channel when showing both. Cursors, messages and the meter can reduce that number. Dense traces may show extrema as dots. |
| FreeHDS Map 1 | The FPGA stores all 320 × 240 pixels. The scope keeps as many channel readings as fit, draws connected traces and FFT references, and can label all five peaks when there is room. Overlapping labels still give way to the selected peak. |

With the meter enabled, its reading gets a separate row, including HOLD or REL and the warning colour when applicable. FreeHDS adds statistics and the trend when they fit. With pins on OWON, temporary messages replace the footer. The keys and channel readings return when the message disappears. These layout changes leave your saved selections intact.

These examples show the FreeHDS display. Both include four pinned values and four CH1 measurements. The pictures come from the simulated RGB565 panel driven by the FreeHDS RTL.

![Math trace on FreeHDS gateware](images/math-freehds-time.png) ![Five peak labels on FreeHDS gateware](images/math-freehds-fft.png)

## Read, find and compare

- **Measure** reports peak-to-peak, RMS, mean and frequency. The firmware omits frequency when there are insufficient consistent crossings. With both traces enabled, choose a lane using CH1/2.
- **Cursors** uses Up/Down to select A or B and Left/Right to move it. Read Δt, 1/|Δt| and ΔY. The voltage estimate is the midpoint of each displayed column's bounds. Coincident cursors have no reciprocal time.
- **Events** searches the current view. Set Rising, Falling, Above or Below under F2 → Find. Above/Below count entries into a region. Up/Down changes the threshold and Left/Right steps through hit columns with wraparound. Several hits may occupy one column. Stop first for repeatable navigation. This search does not arm the FPGA trigger.
- **Delay** uses two similar signals on a stopped record. Return to Trace with **Back**, then use **F4 → Align time** to apply the shift. **Match gain + time** also estimates gain and DC offset and switches the selected trace to CH1 − (k × CH2 + b). The fit checks up to 2048 samples, searches ±32 samples and requires correlation ≥ 0.65 to apply. Positive delay means CH2 arrived later. Fine adjustment is 0.05 sample. Periodic signals can give several plausible lags.
- **Power** uses CH1 as voltage and CH2 as the shunt or current probe voltage. Set Ω or V/A under F2. Current equals CH2 volts divided by that value. Read instantaneous power, mean real power, apparent power, power factor, RMS voltage/current, phase, delay, energy over the visible interval and estimated energy per cycle. **V / I** is an instantaneous ratio. The power statistics precede any second stage. Deskew affects all binary operations, so match probes on the same signal before measuring a real phase difference. Clear the shift when it is no longer appropriate.

### Measuring power

1. Enable both channels, select DC coupling and check the probe factors, polarity and zero. Select a time-domain math trace, hold **Measure** and press **F4** on preset bank 1. This opens the **Power** page.
2. Press **F2**. Under **Current**, select **Shunt** or **Probe** with Left/Right. Press **Down** for **Sensitivity** and adjust the resistance or conversion factor with Left/Right. **F3** toggles fine steps. For a probe rated at 100 mV/A, enter 0.1 V/A.
3. Press **F4** to finish editing. On Power, press **F4** again to pin readings. From the trace, cycle through the pages with **Measure** or **F3** to return to Power.

For each valid sample pair, the scope calculates `i = CH2 / factor` and plots instantaneous power `p = CH1 × i`. Real power **P** is the mean of p over the visible interval, including DC. Apparent power **S = Vrms × Irms** and power factor **PF = P / S**. Select a whole number of stable cycles to reduce averaging error.

The example above uses two simulated 1 kHz sine waves. CH1 is 20 Vpp and CH2 is 8 Vpp, lagging by 22.5°. With a 4 Ω conversion factor the expected real power is about 4.62 W. The firmware reads about 4.63 W. Use the actual shunt or probe rating for your circuit.

**Both inputs share a ground.** For a low-side shunt on an isolated low-voltage supply, connect both ground clips to supply negative. Place the CH2 tip at the load side of the shunt and the CH1 tip at load positive. This includes the shunt loss. To measure the load alone, use a suitably rated differential voltage probe across the load or a current probe in place of the shunt. Never attach the ground clips to different potentials. Math subtraction provides no electrical isolation.

## References

**F4 → Save source** copies the selected input. **Save math** requires a stopped, complete voltage trace with no clipping or gaps. Pick R1–R4 with the arrows, check the source and slot, then confirm with F4. An occupied slot displays its origin and a red confirmation. Back cancels. Both types use the same four slots.

Use **Reference**, **Compare A** or **A / REF** and choose the saved slot. Match the original timebase and horizontal position. The reference stores one signed 8-bit high/low pair per displayed column. A comparison uses the midpoint of the pair, so short pulses may differ from the sample-level original. The saved trace survives power-off. A saved FFT comparison belongs to the current spectrum session.

## Spectrum

Choose **FFT** with F1 on M1. **F4** on the Peak page returns to the operation selector. The standalone [Signal analysis](user-guide.md#signal-analysis) page has its own controls.

On **FreeHDS Map 1**, choose **F2 → Layout → Split** or **Full**. The peak legend sits above the graph in frequency order. P1–P5 still indicate strength and the selected peak is pink. With five peaks, frequencies may be shortened to three significant digits. The selected value appears in detail below. The ↓ and ↑ readings on the frequency axis give the lower and upper amplitude limits. Choose **F2 → Peak labels → Off** on the Peak page to use the full graph height.

![FreeHDS Map 1 split FFT with P2 selected](images/math-freehds-fft-split.png) ![FreeHDS Map 1 full FFT without labels](images/math-freehds-fft-full.png)

**Signal analysis → FFT** uses a separate 1024-point blue bar graph. **Auto** switches between split and full views. On Map 1 the pink cursor ends just above the selected bar. The two MATH examples below use the OWON register model, which can show dense traces as dots.

![OWON model split FFT](images/math-fft.png) ![OWON model harmonic distortion](images/math-distortion.png)

| Key | Spectrum control |
|---|---|
| F1 or HOR | Toggle Center and Span. In Center, Left/Right pan and Up/Down zoom. In Span, those functions swap. The axis shows the actual limits. |
| F2 | Select 512, 1024, 2048 or 4096 samples, Hann/Rect/Blackman/Flat top/Hamming, source, units, averaging or hold, layout, time offset, Y range, tracking, reference and history. |
| CH1/2 | Cycle CH1, CH2 and the sample-by-sample difference. |
| F3 or Measure | Cycle Peak, Markers, five peaks, H1–H10, distortion and waterfall. In a list the arrows select an item. |
| Auto | Find the strongest peak, restore tracking and fit its frequency range. |
| Play / Back | Stop or resume. Back leaves the detail page first, then returns to the scope overlay. |

**F2 → Peak labels** offers Auto, All and Off. From the first setting, press Up twice. Auto favours pinned and stronger peaks. All also marks weaker peaks. On a busy display, the selected peak keeps its frequency and amplitude while others may show just a number or disappear. Scope cursors hide the floating labels. Pinned readings remain visible.

P1–P5 are ranked by amplitude on each acquisition. P2 follows whichever peak is currently second strongest. P1 uses the main tone estimate. P2–P5 use their measured bins. Use H1–H10 to follow multiples of the fundamental.

**Split** shades the actual FFT interval above the spectrum. Move it with Time offset. The displayed time is the first sample relative to the trigger. The fine step is one sample. Overlay keeps the physical traces and Full uses the grid for the spectrum. Zoom changes the visible band. Only sample rate and transform length determine bin spacing.

Choose dBFS, dBV, Vrms or Vpk. Full scale is four divisions peak. For the difference, CH1 defines that voltage. Averages combine linear power, with weights of 1/4 or 1/16 after warm-up. Max/min hold retain extrema. History clears accumulated state. In **Reference**, Right stores this band and Left clears it. A different band shows REF? until the saved band is visible again.

In **Markers**, Up/Down selects A or B and Left/Right moves it. Moving A turns peak tracking off. Read Δf and ΔdB. The waterfall keeps 16 rows of 80 levels. THD, THD+N, SNR, SINAD and ENOB are estimates. A clipped input, held spectrum, leakage or too few separated cycles can produce `--`. Try Hann, a longer record or more periods. A quiet bin at the display floor has no useful level difference.

## Keep and export

The settings journal keeps formulas, views, shared parameters, FFT setup, peak labels and both sets of pins after a quiet interval or normal shutdown. Cursors, event selection, waterfall and accumulated spectra are temporary. A previous settings record without math loads with math off. **F4 → Reset math** resets both lanes, shared parameters and pins. Decode and math use the same workspace. Choosing one on the panel turns off the other. Roll and peak acquisitions require a switch back to normal sampling.

With the scope connected in USB control mode, use a new file name for each command.

```sh
python tools/host/oscm.py analysis chart.csv
python tools/host/oscm.py analysis stopped-samples.csv --raw
```

The first exports the current chart. For time traces it includes all 300 min/max pairs per lane. For spectra it includes every positive-side bin from DC through the last bin below Nyquist. The second requires a stopped time trace and exports the **visible samples** of CH1, CH2, M1 and M2 if enabled. Disabled inputs and invalid results become empty fields. In compatible OpenHDS Desktop builds, open **Spectrum → Device math** for the same controls and CSV options.

The display policy leaves the sample calculations unchanged. Use a narrower time range to see individual transitions.
