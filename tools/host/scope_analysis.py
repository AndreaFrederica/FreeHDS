"""FreeHDS analysis snapshots, stopped waveform archives and generator fixtures."""
import csv
import json

import numpy as np

if __package__:
    from . import mathlink
else:
    import mathlink


def analysis_table(data):
    if data[:4] in (b"MTH1", b"FFT2", b"MTR1"):
        return math_table(mathlink.decode(data))
    values = np.frombuffer(data[4:], dtype="<f4")
    if not np.isfinite(values).all():
        raise ValueError("non-finite analysis result")
    if data[:4] == b"FFT1" and values.size == 518 and values[0] > 0:
        step, peak, thd, thdn, sinad, enob = values[:6]
        stats = {"bin_hz": step, "peak_hz": peak}
        if thd >= 0:
            stats["thd_pct"] = thd
        if thdn >= 0:
            stats.update(thdn_pct=thdn, sinad_db=sinad, enob_bits=enob)
        return ("frequency_hz", "dbfs"), np.column_stack((np.arange(512) * step, values[6:])), stats
    if data[:4] != b"BODE" or not 0 < values.size <= 513 * 3:
        raise ValueError("unknown or empty analysis snapshot")
    table = values.reshape(-1, 3)
    hz, gain, phase = table.T
    if np.any(hz <= 0) or np.any(np.diff(hz) <= 0):
        raise ValueError("invalid sweep frequencies")
    stats = {"peak_gain_db": gain.max()}
    relative = gain - gain.max() + 3
    for i in np.flatnonzero(np.diff(relative >= 0)):
        fraction = relative[i] / (relative[i] - relative[i+1])
        stats[f"crossing_{i}_hz"] = hz[i] * (hz[i+1] / hz[i]) ** fraction
    return ("frequency_hz", "gain_db", "phase_deg"), table, stats


def math_table(record):
    """Keep every envelope bound and the raw time origin. The default
    spectrum graph uses dBFS, like the original FFT1 snapshot."""
    spectrum = record.kind.startswith("FFT")
    columns = {"dbfs": record.columns["dBFS"]} if spectrum else record.columns
    x = record.start + np.arange(len(next(iter(columns.values())))) * record.step
    units = "frequency_hz" if spectrum else "time_s"
    stats = {"sample_rate_hz": record.rate, "bin_hz" if spectrum else "interval_s": record.step}
    stats.update((k, v) for k, v in record.metrics.items() if np.isfinite(v))
    return (units, *columns), np.column_stack((x, *columns.values())), stats


def save_csv(path, names, rows):
    with path.open("x", encoding="utf-8", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(names)
        writer.writerows(rows)


def export(scope, args):
    if getattr(args, "raw", False):
        names, table, stats = math_table(scope.math_channel().record(raw=True))
    else:
        names, table, stats = analysis_table(scope.query_ieee("ANAL:DATA?"))
    save_csv(args.out, names, (tuple(x if np.isfinite(x) else "" for x in row) for row in table))
    print(json.dumps(stats, default=float))


def validate(pre, raw):
    if raw.dtype != np.uint8 or raw.ndim != 1 or raw.size != pre["points"] or not 2 <= raw.size <= 65536:
        raise ValueError("incomplete waveform")
    if pre["peak"] or pre["xinc"] <= 0 or pre["yinc"] <= 0 or not np.isfinite(list(pre.values())).all():
        raise ValueError("invalid waveform scaling")


def capture(scope, args):
    if scope.query("TRIG:STAT?") != "STOP":
        raise ValueError("stop acquisition first")
    channels = [ch for ch in (1, 2) if scope.query(f"CHAN{ch}:DISP?") == "1"]
    if not channels:
        raise ValueError("no visible channel")
    depth = int(scope.query("ACQ:MDEP?"))
    saved = {key: scope.query(f"WAV:{key}?") for key in ("SOUR", "POIN", "STAR", "STOP")}
    seq = int(scope.query("WAV:SEQ?"))
    records = {"sequence": seq}
    try:
        scope.write("WAV:STAR 1")
        scope.write(f"WAV:STOP {depth}")
        for ch in channels:
            pre, raw = scope.record(ch)
            validate(pre, raw)
            if raw.size != depth:
                raise ValueError("short record")
            records[f"ch{ch}"] = raw
            records[f"pre{ch}"] = json.dumps(pre)
        if int(scope.query("WAV:SEQ?")) != seq or scope.query("TRIG:STAT?") != "STOP":
            raise ValueError("record changed during capture")
    finally:
        for key, value in saved.items():
            scope.write(f"WAV:{key} {value}")
    with args.out.open("xb") as stream:
        np.savez_compressed(stream, **records)


def crossings(signal, level):
    indices = np.flatnonzero((signal[:-1] < level) & (signal[1:] >= level))
    return indices + (level - signal[indices]) / (signal[indices + 1] - signal[indices])


def edge_time(signal, low, high):
    start = crossings(signal, low)
    end = crossings(signal, high)
    # Pair only transitions reaching the high threshold before another low crossing.
    index = np.searchsorted(start, end) - 1
    valid = (index >= 0) & (np.diff(index, prepend=-1) > 0)
    if valid.any():
        return np.median(end[valid] - start[index[valid]])


def measure(v, dt):
    result = dict(min_v=v.min(), max_v=v.max(), mean_v=v.mean(), rms_v=np.sqrt(np.mean(v*v)), vpp=np.ptp(v))
    low, high = np.percentile(v, [5, 95])
    span = high - low
    if span <= 0:
        return result
    base, top = low + span * .1, high - span * .1
    result.update(overshoot_pct=100 * (v.max() - high) / span, undershoot_pct=100 * (low - v.min()) / span)
    for name, samples in (("rise_s", edge_time(v, base, top)), ("fall_s", edge_time(-v, -top, -base))):
        if samples is not None:
            result[name] = samples * dt
    mid = (low + high) / 2
    up, down = crossings(v, mid), crossings(-v, -mid)
    if len(up) >= 2:
        periods = np.diff(up)
        result["frequency_hz"] = 1 / (dt * np.median(periods))
        falling = np.searchsorted(down, up[:-1])
        valid = falling < len(down)
        widths = down[falling[valid]] - up[:-1][valid]
        duty = widths / periods[valid]
        if np.any(duty < 1):
            result["duty_pct"] = 100 * np.median(duty[duty < 1])
    return result


def load_archive(path):
    traces = {}
    with np.load(path, allow_pickle=False) as records:
        for ch in (1, 2):
            key = f"ch{ch}"
            if key not in records:
                continue
            pre, raw = json.loads(str(records[f"pre{ch}"])), records[key]
            validate(pre, raw)
            axis = pre["xorig"] + np.arange(raw.size) * pre["xinc"]
            if traces and not np.array_equal(axis, times):
                raise ValueError("channel time axes differ")
            times, dt = axis, pre["xinc"]
            traces[key] = (raw.astype(float) - pre["yorg"] - pre["yref"]) * pre["yinc"]
    if not traces:
        raise ValueError("empty archive")
    return times, dt, traces


def metrics(times, dt, traces):
    results = {key: measure(v, dt) for key, v in traces.items()}
    freq = results.get("ch1", {}).get("frequency_hz")
    if len(traces) == 2 and freq and freq * dt < .5:
        angle = 2 * np.pi * freq * (times - times[0])
        basis = np.column_stack((np.cos(angle), np.sin(angle), np.ones_like(angle)))
        coeff = np.linalg.lstsq(basis, np.column_stack(list(traces.values())), rcond=None)[0]
        a, b = coeff[0] - 1j * coeff[1]
        if abs(a) > 1e-12 and abs(b) > 1e-12:
            phase = np.angle(b / a)
            results["ch2_over_ch1"] = dict(gain_db=20*np.log10(abs(b/a)), phase_deg=np.degrees(phase),
                                           delay_s=-phase / (2*np.pi*freq))
    return results


def fft(times, dt, traces):
    window = np.hanning(len(times))
    if window.sum() == 0:
        raise ValueError("too few samples for FFT")
    spectra = {}
    for key, v in traces.items():
        spectrum = abs(np.fft.rfft((v - v.mean()) * window)) / window.sum()
        spectrum[1:(len(v)+1)//2] *= 2
        spectra[key + "_vpk"] = spectrum
    return np.fft.rfftfreq(len(times), dt), spectra


def replay(args):
    times, dt, traces = load_archive(args.archive)
    results = metrics(times, dt, traces)
    if args.csv:
        save_csv(args.csv, ["time_s", *(key + "_v" for key in traces)], zip(times, *traces.values()))
    if args.fft:
        hz, spectra = fft(times, dt, traces)
        save_csv(args.fft, ["frequency_hz", *spectra], zip(hz, *spectra.values()))
    print(json.dumps(results, default=float, indent=2))
    return results


def fixture(kind, slots, corrupt):
    uid = bytes.fromhex("7ff000000001")
    if kind == "dmx":
        frame = bytes([0]) + slots
    elif kind == "rdm":
        # GET DEVICE_INFO, transaction 1, port 1, root sub-device.
        header = bytes.fromhex("cc0118") + uid + bytes.fromhex("7ff000000002 0101000000 20006000")
        frame = header + (sum(header) ^ corrupt).to_bytes(2, "big")
    else:
        encoded = bytes(value | mask for value in uid for mask in (0xaa, 0x55))
        checksum = (sum(encoded) ^ corrupt).to_bytes(2, "big")
        frame = b"\xfe" * 7 + b"\xaa" + encoded + bytes(v | m for v in checksum for m in (0xaa, 0x55))
    bits = [1] * 4
    if kind != "discovery":
        bits += [0] * (44 if kind == "rdm" else 25) + [1] * 4
    for byte in frame:
        bits.extend([0, *((byte >> i) & 1 for i in range(8)), 1, 1])
    bits.extend([1] * max(4, 300 - len(bits)))
    if len(bits) > 1024:
        raise ValueError("frame exceeds 1024 ARB samples (88 DMX slots maximum)")
    repeat = next(n for n in (4, 2, 1) if len(bits)*n <= 1024)
    return 250000 * repeat, np.repeat(np.array(bits) * 4095, repeat).astype("<u2").tobytes()


def upload(scope, args):
    if args.ble or scope.query("OUTP?") != "0":
        raise ValueError("use USB and turn the output off first")
    if args.kind == "dmx" and args.bad_checksum:
        raise ValueError("DMX has no checksum")
    rate, data = fixture(args.kind, bytes.fromhex(args.slots), args.bad_checksum)
    size = str(len(data))
    scope.write(f"SOUR:ARB:SRAT {rate}")
    scope.link.write(f"SOUR:ARB:DATA #{len(size)}{size}".encode() + data + b"\n", 2000)
    if scope.query_ieee("SOUR:ARB:DATA?") != data or float(scope.query("SOUR:ARB:SRAT?")) != rate:
        raise ValueError("ARB readback mismatch")
    scope.write("SOUR:FUNC ARB")
    if scope.query("SOUR:FUNC?") != "ARB" or scope.query("SOUR:ARB:WAVE?") != "USER":
        raise ValueError("could not select uploaded waveform")
    print(f"{args.kind}: {len(data)//2} points, {rate} Sa/s, output disabled")
