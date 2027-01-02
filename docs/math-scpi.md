# MATH1 protocol

[Handheld guide](math.md) · [中文操作指南](math.zh-CN.md) · [SCPI index](scpi.md)

## Identify the running application

Read `SYST:CAP?` and look for the exact token `MATH1` in the semicolon-separated `DATA=` field. A full BIOS can boot an upstream application with a different command set. Check the running application before sending any math commands.

```text
MATH:CAP?
MATH1,2,300,4096,MTH1,FFT1,FFT2,MTR1,REF4,ALIGN2,PIN4
```

The first four fields are the protocol, number of lanes, visible columns and maximum FFT length. Test for each optional capability by name. `REF4` enables saved voltage references and `ALIGN2` enables fitting and selecting a matched difference in one command. `MATH:OPER?` returns the list of operation tokens in index order.

Use scope mode, normal sampling and the required physical inputs. Turn off protocol decode and close unrelated analysis pages. Time-domain operations run on the visible sample interval. FFT uses its own contiguous block. Wait for `MATH:STAT?` after changes. The reply starts with `OFF`, `INACTIVE`, `WAIT`, `TIME`, `FFT` or `ERROR`. Errors can include a comma and a reason. Use a timeout while waiting for a new record.

## Example session

Send one command per line. Wait for `TIME` before reading measurements and wait for the stopped state before requesting raw samples.

```text
MATH:EXPR SUB,ABS,1
MATH2:EXPR LP,OFF,1
MATH:PAR 1,0,1,2000,0.707,1,0,0,7,0,1,0
MATH:DISP 1,1
MATH:STAT?
MATH:MEAS?
MATH2:MEAS?
ANAL:DATA? PACK
STOP
TRIG:STAT?
MATH:STAT?
MATH:RAW?
SYST:ERR?
```

M1 displays |CH1 − CH2|. M2 low-passes CH1 at 2 kHz. Both inputs remain active. The two data queries return definite-length binary blocks. Finish each transfer before sending another command. A running instrument can start another frame between queries. For a consistent group of measurements, stop and leave the acquisition and view unchanged.

## Expressions and views

In the table, replace `n` with 1 or 2. Omitting it selects M1. The suffix is attached to `MATH`, for example `MATH2:EXPR?`. Add `?` to read each setting marked R/W. Send all fields of a setting together as unquoted comma-separated values. A successful full-setting command replaces that setting atomically. Several commands are separate transactions.

| Command | Access | Values |
|---|---|---|
| `MATHn:EXPR op,post,source` | R/W | First operation, second operation or OFF, source 1 or 2. Changing a formula centres it and selects automatic scale. Setting M1 to OFF hides math and retains its previous formula. Setting M2 to OFF removes M2. |
| `MATHn:VIEW pos,div` | R/W | Signed pixels −100…100, positive up. Division index −36…54, 100 for automatic fit on a new setup, 101 to follow the selected input and legacy multiplier. Index 0 is 1 unit/div. Each decade has indices for 1, 2 and 5. Index −1 is 0.5. |
| `MATH:DISP on,layout` | R/W | 0 or 1. Layout 0 overlay, 1 math only, 2 CH1 with math, 3 CH2 with math. Visibility does not switch off an ADC. |
| `MATH:PAGE lane,page` | Write | Lane 1 or 2. Time pages 0 trace, 1 readings, 2 cursors, 3 events, 4 power, 5 delay. Page 4 requires POWER. FFT uses lane 1 with pages 0 peak, 1 markers, 2 peaks, 3 harmonics, 4 distortion, 5 waterfall. |
| `MATH:MARK a,b` | R/W | Two time columns 0…299 or two FFT bin indices 0…N/2−1. Writing FFT markers disables peak tracking. |
| `MATH:PIN t1,t2,t3,t4,f1,f2,f3,f4,labels` | R/W | Requires `PIN4`. Set the four time and four FFT readouts and the peak label mode together. See [Pinned readings](#pinned-readings). |
| `MATHn:AUTO` | Action | Fit the selected lane to the current record, or centre and track the strongest FFT peak. |
| `MATH:RES` | Action | Reset both formulas, views, shared parameters and FFT setup. Clear both sets of pins and restore automatic labels. Leaves math off. Stored R1–R4 remain intact. |

The operation indices retain the six original `ACQ:CONT MATH` values. The number before each row indicates its first index.

```text
 0  OFF FFT ADD SUB AVG ENV
 6  RSUB MUL DIV MIN MAX MEAN
12  INV ABS SQUARE ROOT GAIN LOG
18  DIFF SDIFF INT ACINT RMS BOX PP EMA MEDIAN SG
28  LP HP BP NOTCH N50 N60
34  POWER MATCH REF COMPARE PASS REFDIV IMPEDANCE
```

- `ADD SUB RSUB POWER MATCH IMPEDANCE` require source 1. `RSUB` means CH2 − CH1. For `DIV`, input A is the numerator and input B is the other channel. `MEAN` is (A+B)/2. `AVG` and `ENV` accumulate across frames. `PASS` uses A directly.
- `GAIN` is kA + b, `LOG` is 20 log₁₀ |A / reference|, `MATCH` is CH1 − (k × CH2 + b). `POWER` is CH1 × (CH2 / sensitivity), `IMPEDANCE` is CH1 / (CH2 / sensitivity). The physical inputs share ground. These expressions provide no isolation.
- `DIFF` differentiates adjacent samples. `SDIFF` and `SG` use a five-point quadratic fit with two samples of delay. `INT` is a trapezoidal integral from the visible start. `ACINT` first removes the visible mean. `BOX PP RMS MEDIAN EMA` use the shared sample count. `N50 N60` use fixed centres with Q = 15.
- `REF COMPARE REFDIV` return the selected reference, A − reference and A / reference. Reference values are the midpoints of saved high/low columns. Set the same timebase and horizontal position as when saving.
- The second stage may be OFF or any operation from INV through N60 except ACINT. OFF, FFT, AVG and ENV require an OFF second stage. For stage two, GAIN, SQUARE and LOG require a voltage input. ROOT accepts V and V². DIFF, SDIFF and INT accept V, V², ratios and W. The other permitted second stages retain the input unit. Apply FFT only to M1. M2 stays configured while FFT is active.

### Pinned readings

`MATH:PIN?` and `MATH:PINS?` return nine integers in write order. Fields 1–4 select the time-domain readings, fields 5–8 the FFT readings. ID 0 leaves a position empty. Within each group of four, every nonzero ID must be unique. An invalid field rejects the entire write. Field 9 controls the labels beside FFT peaks (0 auto, 1 all, 2 off). These settings persist with the formulas. Hiding peak labels leaves the pinned values visible.

| View | IDs | Readings in order |
|---|---|---|
| Time | 1–7 | M1 peak-to-peak, RMS, mean, frequency, minimum, maximum, event count |
| Time | 8–14 | The same seven readings for M2 |
| Time | 15–23 | Active power, apparent power, power factor, phase, delay, energy, energy per cycle, RMS voltage, RMS current |
| Time | 24–26 | Alignment lag, correlation, edge delay |
| FFT | 1–10 | P1 through P5 in pairs, odd for frequency and even for amplitude in the selected unit |
| FFT | 11–15 | THD, THD+N, SNR, SINAD, ENOB |
| FFT | 16–24 | H2 through H10 in dBc |
| FFT | 25–26 | Bin spacing, visible span |

To keep active power, power factor, phase and delay on the time trace, and P2 frequency, P2 amplitude, THD and THD+N on the spectrum, send

```text
MATH:PIN 15,17,18,19,3,4,11,12,0
MATH:PIN?
```

The command selects readouts without changing the formula. Unavailable readings show `--`. P1 uses the fitted peak from `MATH:FFT:MEAS?`. P2–P5 follow the current amplitude ranking at bin centres from `MATH:FFT:PEAK?`. A change in relative amplitude can change the frequency shown for a rank.

### Shared parameters

`MATH:PAR?` returns the twelve fields in the order below. `MATH:PAR` takes the same twelve fields. Defaults correspond to `1,0,1,1000,0.70710678,1,0,0,9,0,1,0`.

| Field | Meaning and valid range |
|---|---|
| 1–3 | Gain k ±10⁵, bias b ±10⁶ V, log reference 10⁻⁹…10⁶ V |
| 4–5 | Cutoff 0.01…125,000,000 Hz, Q 0.1…100. A filter at or above half the current sample rate reports the Nyquist flag. |
| 6 | Shunt Ω or current sensitivity V/A, 10⁻⁶…10⁶ |
| 7 | CH2 skew in samples, −32…32. Positive compensates a later CH2 using linear interpolation. Single-input CH2 and raw CH2 stay unshifted. |
| 8 | Event threshold ±10¹⁸ in the result unit |
| 9–10 | Odd window length 3…31, event 0 rising, 1 falling, 2 entering above, 3 entering below |
| 11–12 | Reference slot 1…4, conversion 0 shunt or 1 current probe |

## Readings and stored references

Text replies use `9.91e+37` for an unavailable number. Treat the sentinel as missing. Binary results use IEEE NaN except for the legacy FFT1 conventions below.

| Command | Reply or action |
|---|---|
| `MATHn:MEAS?` | Unit, peak-to-peak, RMS, mean, frequency in Hz, minimum, maximum, units/div, valid count, invalid count, flags. The unit field can be empty for a ratio. |
| `MATHn:EVEN?` | Event count, first and last columns (−1 if absent), then a 300-character string of 0/1 in left-to-right order. Multiple hits can share a column. |
| `MATH:POW?` | Vrms, Arms, W, VA, PF, J over the view, estimated J/cycle, phase in degrees and delay in seconds. Positive phase indicates lagging current. Uses the voltage and current before the second stage. |
| `MATHn:ALIG?` | Lag samples, lag seconds, normalised correlation, fitted gain, fitted bias V, rising-edge delay seconds. The fit is shared. Unavailable fits return six missing readings. |
| `MATHn:ALIG mode` | Requires a stopped valid input pair and correlation ≥ 0.65. 0 applies skew, 1 also applies gain and bias, 2 additionally selects MATCH on the specified lane and opens Delay. Mode 2 requires ALIGN2. |
| `MATH:REF?` | Four slot origins in order, each EMPTY, CH1, CH2, M1 or M2. Requires REF4. |
| `MATHn:SAVE slot` | Requires REF4, STOP and a complete, unclipped voltage result. **Overwrites the requested slot immediately.** Read `MATH:REF?` first and confirm with the operator. Read back the origin and check `SYST:ERR?`. |

The flags mask uses 1 for clipping, 2 for a domain error, 4 for invalid filter cutoff, 8 for no valid samples and 16 for missing input samples. Initial derivative or smoothing warm-up samples can add to the invalid count without a domain error. Frequency requires consistent rising edges. Frame average and envelope measurements refer to the most recent input frame.

## Spectrum

Start with `MATH:EXPR FFT,OFF,1`. Set the FFT input after changing the formula, especially for a differential spectrum. An example for 4096 samples, Hann, CH1, dBV, Live, Split and peak tracking follows.

```text
MATH:FFT:SET 4096,0,1,1,0,1,0,0,1
MATH:STAT?
MATH:FFT:MEAS?
ANAL:DATA? PACK
```

`MATH:FFT:SET?` returns nine integers. Write the same fields to `MATH:FFT:SET`.

| Field | Values |
|---|---|
| 1 | N = 512, 1024, 2048 or 4096. Changing N resets the band. |
| 2 | Window 0 Hann, 1 rectangular, 2 Blackman, 3 flat top, 4 Hamming |
| 3 | Input 1 CH1, 2 CH2, 3 CH1 − CH2. The difference uses physical sample pairs without the time-domain gain or skew. |
| 4 | Unit 0 dBFS, 1 dBV, 2 Vrms, 3 Vpk |
| 5 | Mode 0 Live, 1 average 4, 2 average 16, 3 max hold, 4 min hold |
| 6 | Layout 0 overlay, 1 split, 2 full |
| 7 | Centre offset from the trigger in samples, −32768…32767. The complete window is clamped to the available record. |
| 8 | Y range 0…4 chooses 100, 80, 60, 40 or 20 dB, or ×1, ×2, ×4, ×8 or ×16 for linear amplitude. |
| 9 | Track strongest peak 0 off or 1 on |

| Command | Reply or action |
|---|---|
| `MATH:FFT:RANG center,span` | Requested centre in 0…Fs/2 Hz and span in (0, Fs/2] Hz. The firmware selects a power-of-two zoom and keeps the band in range. Read back the actual band. |
| `MATH:FFT:RANG?` | Centre, span and bin spacing in Hz. Zooming never changes the spacing. |
| `MATH:FFT:REF 1` / `0` | Store the current visible spectrum in RAM or clear it. `MATH:FFT:REF?` reports whether a comparison is stored. Comparison requires the saved band. |
| `MATH:FFT:PEAK?` | Five pairs of bin-centre Hz and dBFS. The interpolated global peak is available from MEAS. |
| `MATH:FFT:HARM?` | H1 to H10 in dBc, with H1 at 0 when available. |
| `MATH:FFT:MEAS?` | Peak Hz, peak dBFS, THD %, THD+N %, SNR dB, SINAD dB, ENOB, clipped flag, first sample time in seconds and running average count. |

The FFT subtracts the block mean. Full scale equals a sine with a four-division peak. The power average builds up to its selected count, then blends with the reciprocal of that count. Hold modes mix acquisitions, so distortion estimates are suppressed. Insufficient cycles, leakage and clipping also invalidate estimates.

## Binary blocks

The SCPI envelope is `#<digit count><payload length><payload>` followed by the transport terminator. Use the advertised length. Payloads begin with four ASCII bytes. The following numbers are little-endian IEEE float32 except where specified. Sizes below include the four-byte tag and exclude SCPI framing.

| Tag | Query and size | Payload after the tag |
|---|---|---|
| `MTH1` | `ANAL:DATA?` or `ANAL:DATA? PACK` in time mode. 20 + 2400 × lanes bytes. | Seconds/column, time of column zero relative to trigger, sample rate Hz, lane count. Then 300 (min,max) float pairs for M1 followed by M2 when present. Two NaNs mark an empty column. |
| `MTR1` | `MATH:RAW?` with a stopped time record. 20 + 16 × samples bytes. | Sample rate Hz, first time relative to trigger, visible sample count, lane count. Every row always has four floats in order CH1 V, CH2 V, M1, M2. Unavailable inputs and results are NaN. |
| `FFT1` | `ANAL:DATA?` at 1024 points. 2076 bytes. | Bin spacing Hz, peak Hz, THD %, THD+N %, SINAD dB, ENOB, then 512 float dBFS bins. Negative THD or THD+N indicates unavailable. Ignore SINAD and ENOB if THD+N is unavailable. |
| `FFT2` | `ANAL:DATA? PACK` at any math FFT length, or `ANAL:DATA?` with N other than 1024. 52 + N bytes. | Twelve floats in order bin Hz, N, volts/div, first sample seconds, peak Hz, peak dBFS, THD %, THD+N %, SNR dB, SINAD dB, ENOB and clipped. Then N/2 signed int16 bin levels in 1/128 dBFS. |

Both FFT formats start at bin zero and omit the Nyquist bin. Bin i is i × bin Hz. For FFT2, divide the stored level by 128 to obtain dBFS. Vpk = 4 × volts/div × 10^(dBFS/20), Vrms = Vpk / √2, dBV = 20 log₁₀(Vrms / 1 V). The host maps the −160 dBFS floor to zero linear amplitude. A differential FFT uses CH1 volts/div.

MTR1 replays the current visible sample range, with a maximum of 65,536 samples. The host must check `SYST:ERR?` after the transfer. When acquisition or calibration changes during a streamed reply the device can complete the declared length with NaNs and report an error. Discard that entire capture. Errors include −221 for conflicting mode or busy resources, −222 for out-of-range values, −230 for unavailable data and −200 for a rejected reference save.

The [Python client](../tools/host/mathlink.py) validates settings, decodes replies and writes CSV. Use `scope.math_channel()` on a connected [host instrument](../tools/host/hds25s.py). The [oscm command](../tools/host/oscm.py) also accepts `analysis out.csv` and `analysis out.csv --raw`.
