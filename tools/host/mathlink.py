"""FreeHDS MATH1. Typed settings, calibrated binary records and CSV.
Shared by the standalone host tools and OpenHDS Desktop. No transport imports.
"""
from __future__ import annotations

import csv
import math
import struct
import time
from dataclasses import dataclass, field
from pathlib import Path

OPERATIONS = ("OFF FFT ADD SUB AVG ENV RSUB MUL DIV MIN MAX MEAN INV ABS SQUARE ROOT GAIN LOG "
              "DIFF SDIFF INT ACINT RMS BOX PP EMA MEDIAN SG LP HP BP NOTCH N50 N60 POWER MATCH "
              "REF COMPARE PASS REFDIV IMPEDANCE").split()
POST = ("OFF INV ABS SQUARE ROOT GAIN LOG DIFF SDIFF INT RMS BOX PP EMA MEDIAN SG "
        "LP HP BP NOTCH N50 N60").split()
FIXED = {"ADD", "SUB", "RSUB", "POWER", "MATCH", "IMPEDANCE"}
UNITS = ("dBFS", "dBV", "Vrms", "Vpk")
WINDOWS = ("Hann", "Rectangular", "Blackman", "Flat top", "Hamming")
MODES = ("Live", "Average 4", "Average 16", "Max hold", "Min hold")
MEASUREMENTS = ("vpp", "rms", "mean", "frequency", "min", "max", "division", "count", "invalid", "flags")
POWER = ("vrms", "irms", "watts", "va", "pf", "joules", "joules_per_cycle", "phase_deg", "delay_s")
FFT_METRICS = ("peak_hz", "peak_dbfs", "thd_pct", "thdn_pct", "snr_db", "sinad_db", "enob", "clip")
MAX_BLOCK = 20 + 65536 * 16
REF_ORIGINS = ("EMPTY", "CH1", "CH2", "M1", "M2")


class MathError(ValueError):
    """Invalid setup or reply, or an instrument state incompatible with the request."""


def _int(value, low, high):
    if type(value) is not int or not low <= value <= high:
        raise MathError(f"Expected integer in {low}..{high}")
    return value


def _float(value, low, high):
    if type(value) not in (int, float) or not low <= value <= high:
        raise MathError(f"Expected number in {low:g}..{high:g}")
    return float(value)


def _num(n):
    return f"{n:.9g}" if type(n) is float else str(n)


def _row(values):
    return ",".join(map(_num, values))


def _readings(line, names):
    fields = line.split(",")
    if len(fields) != len(names):
        raise MathError("Unexpected number of measurements")
    result = {}
    for name, raw in zip(names, fields):
        v = float(raw)
        result[name] = v if math.isfinite(v) and abs(v) < 9.9e37 else math.nan
    return result


def posts(op):
    if op not in OPERATIONS:
        raise MathError("Unknown operation")
    if op in ("OFF", "FFT", "AVG", "ENV"):
        return ["OFF"]
    if op in ("POWER", "MUL", "SQUARE", "DIV", "REFDIV"):
        banned = {"LOG", "GAIN", "SQUARE"}
        if op not in ("MUL", "SQUARE"):
            banned.add("ROOT")
    elif op in ("ROOT", "DIFF", "SDIFF", "INT", "ACINT", "LOG", "IMPEDANCE"):
        banned = {"LOG", "GAIN", "SQUARE", "ROOT", "DIFF", "SDIFF", "INT"}
    else:
        banned = set()
    return [name for name in POST if name not in banned]


@dataclass(frozen=True)
class Formula:
    op: str = "SUB"
    post: str = "OFF"
    source: int = 1

    def encode(self, lane):
        _int(lane, 1, 2)
        _int(self.source, 1, 2)
        if (self.post not in posts(self.op) or (self.op in FIXED and self.source != 1)
                or (self.op == "FFT" and lane == 2) or (self.op == "OFF" and lane == 1)):
            raise MathError("Invalid source or stage for this operation")
        return f"{self.op},{self.post},{self.source}"


@dataclass(frozen=True)
class Parameters:
    gain: float = 1.0
    bias: float = 0.0
    reference: float = 1.0
    cutoff: float = 1000.0
    q: float = 0.70710678
    ohms: float = 1.0
    skew: float = 0.0
    threshold: float = 0.0
    taps: int = 9
    event: int = 0
    ref: int = 1
    current_probe: int = 0

    def encode(self):
        limits = ((-1e5, 1e5), (-1e6, 1e6), (1e-9, 1e6), (0.01, 125e6), (0.1, 100),
                  (1e-6, 1e6), (-32, 32), (-1e18, 1e18))
        numbers = (self.gain, self.bias, self.reference, self.cutoff, self.q, self.ohms, self.skew, self.threshold)
        result = [_float(x, lo, hi) for x, (lo, hi) in zip(numbers, limits)]
        if not _int(self.taps, 3, 31) % 2:
            raise MathError("The moving window needs an odd number of samples")
        return _row(result + [self.taps, _int(self.event, 0, 3), _int(self.ref, 1, 4), _int(self.current_probe, 0, 1)])


@dataclass(frozen=True)
class FFT:
    points: int = 1024
    window: int = 0
    source: int = 1
    unit: int = 0
    run: int = 0
    layout: int = 0
    shift: int = 0
    scale: int = 0
    track: int = 1

    def encode(self):
        if _int(self.points, 512, 4096) not in (512, 1024, 2048, 4096):
            raise MathError("Expected 512, 1024, 2048 or 4096 points")
        return _row((self.points, _int(self.window, 0, 4), _int(self.source, 1, 3), _int(self.unit, 0, 3),
                     _int(self.run, 0, 4), _int(self.layout, 0, 2), _int(self.shift, -32768, 32767),
                     _int(self.scale, 0, 4), _int(self.track, 0, 1)))


@dataclass(frozen=True)
class Settings:
    m1: Formula = Formula()
    m2: Formula = Formula("OFF")
    parameters: Parameters = Parameters()
    fft: FFT = FFT()
    enabled: int = 1
    layout: int = 0
    view1: tuple = (0, 100)
    view2: tuple = (0, 100)

    def commands(self):
        def view(pos, div):
            if _int(div, -36, 101) > 54 and div not in (100, 101):
                raise MathError("Invalid division index")
            return _row((_int(pos, -100, 100), div))
        return {"MATH:EXPR": self.m1.encode(1), "MATH2:EXPR": self.m2.encode(2),
                "MATH:PAR": self.parameters.encode(), "MATH:FFT:SET": self.fft.encode(),
                "MATH:VIEW": view(*self.view1), "MATH2:VIEW": view(*self.view2),
                "MATH:DISP": _row((_int(self.enabled, 0, 1), _int(self.layout, 0, 3)))}


@dataclass(frozen=True)
class Record:
    kind: str
    start: float
    step: float
    rate: float
    columns: dict
    metrics: dict = field(default_factory=dict)

    def csv(self, path):
        """Save one coherent record. Blank fields mean invalid, including undefined ratios."""
        with Path(path).open("w", newline="", encoding="utf-8") as stream:
            writer = csv.writer(stream)
            writer.writerow(["frequency_Hz" if self.kind.startswith("FFT") else "time_s", *self.columns])
            for i, row in enumerate(zip(*self.columns.values())):
                writer.writerow([f"{self.start + i * self.step:.12g}",
                                 *(_num(x) if math.isfinite(x) else "" for x in row)])


def decode(data):
    if len(data) < 20 or len(data) > MAX_BLOCK:
        raise MathError("Invalid chart length")
    tag = data[:4]
    cols = {}
    if tag in (b"MTH1", b"MTR1"):
        a, start, b, lanes = struct.unpack_from("<4f", data, 4)
        if not all(math.isfinite(v) for v in (a, start, b)) or a <= 0 or b <= 0 or lanes not in (1, 2):
            raise MathError("Invalid time calibration")
        if tag == b"MTR1":
            if b > 65536 or int(b) != b or 20 + int(b) * 16 != len(data):
                raise MathError("Invalid raw sample count")
            values = struct.unpack_from(f"<{int(b) * 4}f", data, 20)
            if any(math.isinf(v) for v in values):
                raise MathError("Infinite raw sample")
            for i, name in enumerate(("CH1_V", "CH2_V", "M1", "M2")[:2 + int(lanes)]):
                cols[name] = values[i::4]
            return Record("MTR1", start, 1.0 / a, a, cols)
        if len(data) != 20 + int(lanes) * 2400:
            raise MathError("Invalid envelope length")
        for i in range(int(lanes)):
            v = struct.unpack_from("<600f", data, 20 + i * 2400)
            if any(lo > hi or math.isnan(lo) != math.isnan(hi) or math.isinf(lo) or math.isinf(hi)
                   for lo, hi in zip(v[::2], v[1::2])):
                raise MathError("Invalid envelope bounds")
            cols[f"M{i+1}_min"], cols[f"M{i+1}_max"] = v[::2], v[1::2]
        return Record("MTH1", start, a, b, cols)
    if tag == b"FFT1" and len(data) == 2076:
        df, peak, thd, thdn, sinad, enob = struct.unpack_from("<6f", data, 4)
        db = struct.unpack_from("<512f", data, 28)
        if not math.isfinite(df) or df <= 0 or not all(map(math.isfinite, db)):
            raise MathError("Invalid FFT1 data")
        cols["dBFS"] = db
        return Record("FFT1", 0, df, df * 1024, cols,
                      dict(peak_hz=peak, thd_pct=thd if thd >= 0 else math.nan,
                           thdn_pct=thdn if thdn >= 0 else math.nan,
                           sinad_db=sinad if thdn >= 0 else math.nan, enob=enob if thdn >= 0 else math.nan))
    if tag == b"FFT2" and len(data) >= 52:
        df, n, div, origin, *measure = struct.unpack_from("<12f", data, 4)
        if (n not in (512, 1024, 2048, 4096) or len(data) != 52 + n or not df > 0 or not div > 0
                or not all(math.isfinite(v) for v in (df, div, origin))):
            raise MathError("Invalid FFT2 calibration")
        levels = struct.unpack_from(f"<{int(n)//2}h", data, 52)
        db = tuple(v / 128 for v in levels)
        full = 4 * div / math.sqrt(2)
        cols["dBFS"] = db
        cols["dBV"] = tuple(v + 20 * math.log10(full) for v in db)
        cols["Vrms"] = tuple(full * 10 ** (v / 20) if v > -160 else 0 for v in db)
        cols["Vpk"] = tuple(v * math.sqrt(2) for v in cols["Vrms"])
        if measure[-1] not in (0, 1) or any(math.isinf(v) for v in measure):
            raise MathError("Invalid FFT measurements")
        info = dict(zip(FFT_METRICS, measure))
        info.update(first_s=origin, division=div)
        if not info["peak_hz"]:
            info["peak_hz"] = math.nan
        return Record("FFT2", 0, df, df * int(n), cols, info)
    raise MathError("Unknown or truncated chart")


class MathClient:
    """Three existing transport operations: query, checked setter, binary query.
    Settings are validated before the first write. Each individual line is atomic.
    """

    def __init__(self, ask, change, block):
        self._ask = ask
        self._change = change
        self._block = block
        self._features = None

    def _query(self, line):
        reply = self._ask(line)
        if reply.lower() in ("error", "nan", ""):
            raise MathError(f"{line} unavailable")
        return reply

    def state(self):
        return self._query("MATH:STAT?")

    def stopped(self):
        return self._query("TRIG:STAT?") == "STOP"

    def features(self):
        """Query optional extensions only on an instrument advertising MATH1."""
        if self._features is None:
            parts = self._query("MATH:CAP?").split(",")
            if parts[:4] != ["MATH1", "2", "300", "4096"]:
                raise MathError("Unsupported MATH capability reply")
            self._features = frozenset(parts[4:])
        return self._features

    def references(self):
        """R1..R4 origins, independent of whether math is enabled."""
        if "REF4" not in self.features():
            raise MathError("This firmware cannot save math references")
        origins = tuple(self._query("MATH:REF?").split(","))
        if len(origins) != 4 or any(name not in REF_ORIGINS for name in origins):
            raise MathError("Invalid reference list")
        return origins

    def save_reference(self, lane, slot, expected="EMPTY"):
        """Store a stopped voltage envelope. Name the current source to replace it."""
        _int(lane, 1, 2)
        _int(slot, 1, 4)
        if type(expected) is not str or expected not in REF_ORIGINS:
            raise MathError("Invalid previous reference source")
        if self.state() != "TIME" or not self.stopped():
            raise MathError("Stop the scope on a valid time trace first")
        if self.references()[slot - 1] != expected:
            raise MathError(f"R{slot} changed. Refresh before saving.")
        values = self.measures(lane)
        if values["unit"] != "V" or not values["count"] or values["flags"]:
            raise MathError("Save requires a valid, unclipped voltage trace")
        self._change(f"MATH{lane}:SAVE {slot}")
        origins = self.references()
        if origins[slot - 1] != f"M{lane}":
            raise MathError(f"Could not verify R{slot}. Refresh before retrying.")
        return origins

    def wait(self, timeout=3.0):
        end = time.monotonic() + timeout
        while True:
            state = self.state()
            if state in ("TIME", "FFT", "OFF"):
                return state
            if state != "WAIT" or time.monotonic() >= end:
                raise MathError(state.replace("ERROR,", ""))
            time.sleep(0.035)

    def settings(self):
        def parts(cmd, count):
            fields = self._query(cmd + "?").split(",")
            if len(fields) != count:
                raise MathError(f"Invalid {cmd} reply")
            return fields

        def formula(k):
            op, post, source = parts(f"MATH{k}:EXPR", 3)
            return Formula(op, post, int(source))

        p = parts("MATH:PAR", 12)
        values = list(map(float, p[:8]))
        # At the endpoints the firmware's single precision representation
        # may be a fraction of an ulp outside the decimal settings range.
        for j, minimum in ((2, 1e-9), (3, 0.01), (4, 0.1), (5, 1e-6)):
            if math.isclose(values[j], minimum, rel_tol=1e-7):
                values[j] = minimum
        params = Parameters(*values, *map(int, p[8:]))
        result = Settings(formula(1), formula(2), params, FFT(*map(int, parts("MATH:FFT:SET", 9))),
                          *map(int, parts("MATH:DISP", 2)), tuple(map(int, parts("MATH:VIEW", 2))),
                          tuple(map(int, parts("MATH2:VIEW", 2))))
        result.commands()
        return result

    def apply(self, settings):
        if (type(settings) is not Settings or type(settings.m1) is not Formula or type(settings.m2) is not Formula
                or type(settings.fft) is not FFT or type(settings.parameters) is not Parameters):
            raise MathError("Expected math settings")
        commands = settings.commands()
        old = self.settings().commands()
        changed_first = commands["MATH:EXPR"] != old["MATH:EXPR"]
        changed_second = commands["MATH2:EXPR"] != old["MATH2:EXPR"]
        for key, value in commands.items():
            # Formula changes re-arm M1, select the FFT input and reset the
            # display ranges on the handheld. Restore requested values last.
            force = ((changed_first and key in ("MATH:VIEW", "MATH:DISP", "MATH:FFT:SET"))
                     or (changed_second and key == "MATH2:VIEW"))
            if force or value != old[key]:
                self._change(key + " " + value)
        return self.settings()

    def measures(self, lane=1):
        unit, fields = self._query(f"MATH{_int(lane, 1, 2)}:MEAS?").split(",", 1)
        values = _readings(fields, MEASUREMENTS)
        if (unit not in ("", "V", "V^2", "sqrtV", "dB", "V/s", "Vs", "W", "W/s", "J", "V^2/s", "V^2s",
                         "Hz", "s", "ohm") or not values["division"] > 0
                or any(not (0 <= values[k] <= upper and values[k].is_integer())
                       for k, upper in (("count", 65536), ("invalid", 65536), ("flags", 31)))):
            raise MathError("Invalid time-domain measurements")
        return dict(unit=unit or "ratio", **values)

    def power(self):
        return _readings(self._query("MATH:POW?"), POWER)

    def events(self, lane=1):
        count, first, last, bits = self._query(f"MATH{_int(lane, 1, 2)}:EVEN?").split(",")
        if len(bits) != 300 or set(bits) - set("01"):
            raise MathError("Invalid event bitmap")
        return int(count), int(first), int(last), tuple(i for i, bit in enumerate(bits) if bit == "1")

    def alignment(self):
        return _readings(self._query("MATH:ALIG?"), ("samples", "lag_s", "correlation", "gain", "bias", "edge_s"))

    def align(self, match=False, lane=None):
        """Fit the stopped pair. With a lane, also select its matched difference."""
        if type(match) is not bool:
            raise MathError("Expected a match on/off value")
        if lane is None:
            self._change(f"MATH:ALIG {int(match)}")
            return
        _int(lane, 1, 2)
        if not match or "ALIGN2" not in self.features():
            raise MathError("Selecting a matched difference requires ALIGN2")
        self._change(f"MATH{lane}:ALIG 2")

    def auto(self, lane=1):
        self._change(f"MATH{_int(lane, 1, 2)}:AUTO")

    def page(self, lane, index):
        self._change(f"MATH:PAGE {_int(lane, 1, 2)},{_int(index, 0, 5)}")

    def markers(self, a=None, b=None):
        if a is not None or b is not None:
            self._change(f"MATH:MARK {_int(a, 0, 2047)},{_int(b, 0, 2047)}")
        a, b = map(int, self._query("MATH:MARK?").split(","))
        return _int(a, 0, 2047), _int(b, 0, 2047)

    def frequency_range(self, center=None, span=None):
        if center is not None or span is not None:
            self._change("MATH:FFT:RANG " + _row((_float(center, 0, 1e9), _float(span, 1e-9, 1e9))))
        band = _readings(self._query("MATH:FFT:RANG?"), ("center", "span", "bin"))
        if not (band["center"] >= 0 and band["span"] > 0 and band["bin"] > 0):
            raise MathError("Invalid FFT range")
        return band

    def reset(self):
        self._change("MATH:RES")

    def spectrum(self):
        return _readings(self._query("MATH:FFT:MEAS?"), (*FFT_METRICS, "first_s", "average"))

    def fft_reference(self, save=True):
        if type(save) is not bool:
            raise MathError("Expected a reference on/off value")
        self._change("MATH:FFT:REF " + ("1" if save else "0"))

    def harmonics(self):
        return _readings(self._query("MATH:FFT:HARM?"), [f"H{i}" for i in range(1, 11)])

    def peaks(self):
        return _readings(self._query("MATH:FFT:PEAK?"),
                         [f"P{i}_{unit}" for i in range(1, 6) for unit in ("Hz", "dBFS")])

    def record(self, raw=False):
        state = self.wait()
        if state == "OFF" or (raw and state != "TIME"):
            raise MathError("Enable time-domain math for a raw export" if raw else "Math is off")
        if raw and not self.stopped():
            raise MathError("Stop the scope before exporting the original samples")
        data = self._block("MATH:RAW?" if raw else "ANAL:DATA? PACK")
        if raw:
            status = self._query("SYST:ERR?")
            if not status.startswith("0,"):
                raise MathError("Raw capture interrupted or instrument error: " + status)
        result = decode(data)
        if result.kind != ("MTR1" if raw else "MTH1" if state == "TIME" else "FFT2"):
            raise MathError("The instrument changed analysis mode")
        return result
