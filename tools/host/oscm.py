#!/usr/bin/env python3
"""FreeHDS's debug commands over USB (no probe needed; open firmware only), or with --ble over the C3 bridge.

    python tools/host/oscm.py status              # main.c's status block, decoded
    python tools/host/oscm.py key 5 [6 ...]       # press keys (keys.h numbers; 5 = Mode), 0.3 s apart
    python tools/host/oscm.py log [-f]            # the log lines waiting (as LOG? over BLE); -f keeps polling
    python tools/host/oscm.py shot [-o x.png]     # the composed screen as the firmware's own PNG, to out/screens/<time>.png
    python tools/host/oscm.py shots               # the screenshots the Save key stored in the scope's flash (MMEM:CAT?): number, name, size
    python tools/host/oscm.py shots get [N|NAME|all] [-o dir]   # fetch them as PNG files (default all, to out/shots/shotnnnn.png)
    python tools/host/oscm.py shots clear         # erase them all (about 5 s in the background)
    python tools/host/oscm.py shots status        # :SAVe:SHOT:STATus?: state, count, the last save's time and size
    python tools/host/oscm.py fpga 3E [VALUE]     # read (or write, guarded by the firmware) an FPGA register
    python tools/host/oscm.py slots               # loader slots: booting slot, versions A/B, this image's loader, state
    python tools/host/oscm.py loader-update       # ask for the loader-slot update check now (quiet moment, cell or USB)
    python tools/host/oscm.py loader-cut N        # the next slot write stops after N flash operations (a test power cut)
    python tools/host/oscm.py dflash              # the data flash and where the settings are (:DEBug:DFLASH?), one pair a line
    python tools/host/oscm.py dflash-etest        # the data flash's erase soak on its spare sector: times, read-back, loop kept running

Every subcommand takes --ble [--ble-name NAME] before it (python tools/host/oscm.py --ble shot): the same commands
through the BLE bridge, with USB unplugged. Binary replies arrive there as over USB (a bridge before 2026-12-11 passes
them as base64 lines, decoded by hds25s_ble); a shot is a PNG of 2-9 KB (about 0.9 s over BLE at 1.5 Mbaud); the bridge must be the only BLE client
(stop blelog.py first).
"""
import argparse
import base64
import zlib
import csv
import struct
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import blelog  # noqa: E402
import hds25s  # noqa: E402
import scope_analysis  # noqa: E402
import screenpng  # noqa: E402

# src/main.c struct status, in order: (name, struct format)
STATUS = [
    ("magic", "I"), ("loops", "I"), ("millis", "I"), ("sysclk", "I"), ("fpga_ready", "I"), ("key_code", "I"),
    ("key_count", "I"), ("meter_frames", "I"), ("meter_bad", "I"), ("meter_acks", "I"), ("meter_target", "I"),
    ("meter_link", "I"), ("meter_frame", "12s"), ("inject_key", "I"), ("image", "I"), ("scope_state", "I"),
    ("scope_regs", "I"), ("scope_polls", "I"), ("scope_trig_polls", "I"), ("scope_minmax", "I"),
    ("scope_setting", "I"), ("scope_fallbacks", "I"), ("frames", "I"), ("trace_addr", "I"), ("trace_count", "I"),
    ("readouts", "I"), ("readout_timeouts", "I"), ("readout_wait_ms", "I"), ("trigger", "I"), ("trigger_mv", "i"),
    ("channels", "I"), ("run_led", "I"), ("flush_us", "I"), ("ui_state", "I"), ("battery_raw", "i"),
    ("battery_mv", "i"), ("mode", "I"), ("mode_switches", "I"),
]
FMT = "<" + "".join(f for _, f in STATUS)
HEX = {"magic", "key_code", "scope_regs", "scope_minmax", "scope_setting", "trace_addr", "trigger", "channels",
       "ui_state"}


def status(s: hds25s.HDS25S) -> dict:
    data = s.query_ieee(":DEBug:STATus?")
    if len(data) < struct.calcsize(FMT):
        raise SystemExit(f"status block is {len(data)} bytes, expected {struct.calcsize(FMT)}: firmware mismatch")
    return dict(zip((n for n, _ in STATUS), struct.unpack_from(FMT, data)))


def cmd_status(s, args):
    for k, v in status(s).items():
        print(f"{k:>18}  {v.hex(' ') if isinstance(v, bytes) else f'0x{v:08X}' if k in HEX else v}")


def cmd_key(s, args):
    for i, k in enumerate(args.keys):
        if i:
            time.sleep(0.3)
        s.write(f":KEY {k}")
        err = s.query(":SYSTem:ERRor?")
        if not err.startswith("0"):
            raise SystemExit(f"key {k}: {err}")


def read_log(s: hds25s.HDS25S) -> tuple[str, int]:
    """The waiting log lines and the count of lines the scope dropped: USB `:DEBug:LOG?`, BLE the UART's `LOG?`
    (the same ring, as text lines that an old bridge passes too)."""
    if s.link.binary:
        text = s.query_raw(":DEBug:LOG?").decode("ascii", "replace")
        body, _, end = text.rstrip("\n").rpartition("LOG END ")
        return body, int(end.split()[1]) if len(end.split()) > 1 else 0
    lines, dropped, _ = blelog.poll(s)
    return "".join(line + "\n" for line in lines), dropped


def cmd_log(s, args):
    while True:
        body, lost = read_log(s)
        sys.stdout.write(body)
        sys.stdout.flush()
        if lost:
            print(f"[{lost} lines dropped]")
        if not args.follow:
            return
        time.sleep(0.5)


def read_png_reply(s, cmd: str, timeout_ms: int = 15000) -> bytes:
    """A PNG reply (raw, no length: it ends at its IEND chunk). USB gives it in one read, BLE whole (hds25s_ble); a short
    one is read on until it is complete. SystemExit with the scope's word for it (`error`) if it is not a PNG."""
    if not s.binary_ok():
        raise SystemExit(f"{cmd}: a binary reply needs USB, or BLE to the open firmware")
    data = s.query_raw(cmd, timeout_ms)
    try:
        while screenpng.png_length(data) is None:
            data += s.link.more(timeout_ms)
    except ValueError:
        raise SystemExit(f"{cmd}: the scope answered {data[:40]!r} (a save or another read-back running, nothing stored there, or a damaged shot)") from None
    except TimeoutError:
        raise SystemExit(f"{cmd}: the PNG stopped after {len(data)} bytes") from None
    return data[:screenpng.png_length(data)]


def read_screen_png(s) -> bytes:
    return read_png_reply(s, "DISP:DATA? PNG")


def cmd_shot(s, args):
    t0 = time.time()
    data = read_screen_png(s)
    out = args.out or HERE.parents[1] / "out" / "screens" / f"{time.strftime('%Y%m%d-%H%M%S')}.png"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(data)
    print(f"{out}  {len(data)} bytes in {time.time() - t0:.1f} s")


def shot_list(s) -> list[dict]:
    """MMEM:CAT? "SCREENSHOTS" page by page -> [{n, name, bytes}] oldest first (names as on the USB drive, SHOTnnnn.PNG)."""
    shots, start = [], 0
    while True:
        f = s.query(f'MMEM:CAT? "SCREENSHOTS",{start}').strip().split(",")
        try:
            total, count = int(f[0]), int(f[1])
        except ValueError:
            raise SystemExit(f"shots: the scope answered {','.join(f)!r} to MMEM:CAT? (OpenHDS before 0.13?)") from None
        if len(f) != 2 + 2 * count:
            raise SystemExit(f"shots: a page says {count} files but holds {(len(f) - 2) // 2}")
        for name, size in zip(f[2::2], f[3::2]):
            shots.append({"n": len(shots) + 1, "name": name.strip('"'), "bytes": int(size)})
        start += count
        if count == 0 or start >= total:
            return shots


def read_block(s, cmd: str, timeout_ms: int = 15000) -> bytes:
    """An IEEE 488.2 block reply's data, read on until complete. SystemExit with the scope's word for it if it is none."""
    if not s.binary_ok():
        raise SystemExit(f"{cmd}: a binary reply needs USB, or BLE to the open firmware")
    data = s.query_raw(cmd, timeout_ms)
    if data[:1] != b"#" or not data[1:2].isdigit():
        raise SystemExit(f"{cmd}: the scope answered {data[:40]!r} (a save or another read-back running, no such file, or a damaged shot)")
    d = int(data[1:2])
    n, at = int(data[2:2 + d]), 2 + d
    while len(data) < at + n:
        try:
            data += s.link.more(timeout_ms)
        except TimeoutError:
            raise SystemExit(f"{cmd}: the block stopped at {len(data) - at} of {n} bytes") from None
    return data[at:at + n]


def cmd_font_install(s, args):
    data = args.pack.read_bytes()
    if not hds25s.is_open_idn(s.query("*IDN?")):
        raise SystemExit("FreeHDS with EXTERNAL_FONTS required")
    identity = f"{len(data)},{zlib.crc32(data):08X}"
    status = s.query("SYST:FONT?")
    if status == identity + ",READY":
        print("Matching font pack already installed")
        return
    if status != identity + ",MISSING":
        raise SystemExit(f"Font pack mismatch: image {identity}, device {status}")

    def transfer(body, expected):
        for _ in range(50):
            reply = s.query("SYST:FONT? " + body)
            if reply == expected:
                return
            if reply != "BUSY":
                break
            time.sleep(0.1)
        raise SystemExit(f"Font transfer stopped: {reply}. Retry with the matching pack.")

    transfer("BEGIN," + identity, "OK")
    for offset in range(0, len(data), 144):
        chunk = data[offset:offset + 144]
        text = base64.b64encode(chunk).decode("ascii").rstrip("=")
        transfer(f"{offset},{text},{zlib.crc32(chunk):08X}", str(offset + len(chunk)))
    transfer("END", "OK")
    if s.query("SYST:FONT?") != identity + ",READY":
        raise SystemExit("Font readback failed")
    print(f"Verified {len(data)} bytes, CRC32 {zlib.crc32(data):08X}")


def packet_snapshot(s, previous=None):
    stamp = s.query("DEC:STAM?")
    if stamp == previous:
        return None
    sequence, trigger = stamp.split(",")
    fields = s.query("DEC:RES?").split(",")
    if len(fields) < 10 or fields[0] != "OK":
        return None
    count, rate = int(fields[2]), float(fields[3])
    if not 0 <= count <= 514 or not rate > 0:
        raise ValueError("invalid decoder status")
    rows = []
    for offset in range(0, count, 200):
        page = s.decode_items(offset if count > 200 else None)
        if len(page) != min(200, count - offset):
            return None
        rows.extend(page)
    if s.query("DEC:STAM?") != stamp:
        return None
    packet = 0
    previous_break = None
    output = []
    for start, end, value, flags, text in rows:
        timing = ["", "", "", ""]
        if fields[1] == "DMX" and (flags & 4 or flags & 96 == 96):
            packet += 1
            if flags & 4:
                if 0 < value <= end - start + 1:
                    timing[0] = value * 1e6 / rate
                    timing[1] = (end - start + 1 - value) * 1e6 / rate
                if previous_break is not None and start > previous_break:
                    timing[2] = (start - previous_break) * 1e6 / rate
                    timing[3] = rate / (start - previous_break)
                previous_break = start
        seconds = "" if trigger == "NAN" else (start - int(trigger)) / rate
        output.append([fields[1], packet, fields[3], start, end, f"{value:02X}", flags, text, sequence, seconds, fields[9], *timing])
    return stamp, output


PACKET_HEADER = ["protocol", "packet", "sample_rate_hz", "start", "end", "hex", "flags", "text",
                 "decode_sequence", "trigger_relative_s", "overflow", "break_us", "mab_us", "break_to_break_us", "refresh_hz"]


def cmd_packets(s, args):
    header = PACKET_HEADER
    if not args.follow:
        if s.query("TRIG:STAT?") != "STOP":
            raise ValueError("stop acquisition or wait for a search hit first")
        snapshot = packet_snapshot(s)
        if snapshot is None or s.query("TRIG:STAT?") != "STOP":
            raise ValueError("no stable decoded capture, retry after the next decode")
        scope_analysis.save_csv(args.out, header, snapshot[1])
        return
    with args.out.open("x", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream)
        writer.writerow(header)
        previous = None
        while s.query("TRIG:STAT?") != "STOP":
            snapshot = packet_snapshot(s, previous)
            if snapshot:
                previous, rows = snapshot
                writer.writerows(rows)
                stream.flush()
            time.sleep(.1)
        snapshot = packet_snapshot(s, previous)
        if snapshot:
            writer.writerows(snapshot[1])


def cmd_theme(s, args):
    if args.file:
        values = [int(token) for token in args.file.read_text(encoding="utf8").strip().split(",")]
        if len(values) != 10 or any(not 0 <= v <= 65535 for v in values):
            raise ValueError("expected ten RGB565 colours")
        s.write("DISP:THEM " + ",".join(map(str, values)))
    current = s.query("DISP:THEM?")
    if args.file and list(map(int, current.split(","))) != values:
        raise ValueError("palette readback mismatch")
    if args.slot:
        if not s.query("SYST:FONT?").endswith(",READY"):
            raise ValueError("saving a palette requires a verified SPI0 font pack")
        reply = s.query(f"DISP:THEM:SAVE? {args.slot}")
        if reply != "OK" or s.query("DISP:THEM?") != current:
            raise ValueError(f"could not save palette: {reply}")
    print(current)


def cmd_shots(s, args):
    if args.action == "status":
        for k, v in kv(s.query(":SAVe:SHOT:STATus?")).items():
            print(f"{k:>12}  {v}")
    elif args.action == "clear":
        s.write(":SAVe:SHOT:CLEar")
        err = s.query(":SYSTem:ERRor?")
        if not err.startswith("0"):
            raise SystemExit(f"shots clear: {err} (a save or a read is going)")
        print("clearing (about 5 s in the background; `shots` shows 0 meanwhile)")
    elif args.action == "list":
        shots = shot_list(s)
        print(f"{len(shots)} of 20 screenshots in the scope's flash")
        for x in shots:
            print(f"{x['n']:>3}  {x['name']}  {x['bytes']:>6} bytes")
    else:  # get
        shots = shot_list(s)
        want = shots if args.which == "all" else [x for x in shots if str(x["n"]) == args.which or x["name"] == args.which.upper()]
        if not want:
            raise SystemExit(f"shots get {args.which}: no such shot ({len(shots)} stored)")
        out = args.out or HERE.parents[1] / "out" / "shots"
        out.mkdir(parents=True, exist_ok=True)
        for x in want:
            t0 = time.time()
            data = read_block(s, f'MMEM:DATA? "SCREENSHOTS/{x["name"]}"')
            if data[:8] != b"\x89PNG\r\n\x1a\n":
                raise SystemExit(f"shots get: {x['name']} is not a PNG ({data[:16]!r})")
            path = out / x["name"].lower()
            path.write_bytes(data)
            print(f"{path}  {len(data)} bytes in {time.time() - t0:.1f} s")


def cmd_fpga(s, args):
    reg = int(args.reg, 16)
    if args.value is not None:
        s.write(f":DEBug:FPGA {reg},{int(args.value, 0)}")
        err = s.query(":SYSTem:ERRor?")
        if not err.startswith("0"):
            raise SystemExit(f"write refused: {err}")
    v = int(s.query(f":DEBug:FPGA? {reg}"))
    print(f"{reg:02X} = 0x{v:04X} ({v})")


def cmd_slots(s, args):
    active, va, vb, mine, plan, last, *started = s.query(":SYSTem:LOADer:SLOTs?").split(",")
    print(f"booting slot {active}; slot A version {va}, slot B version {vb} (0 = not valid); this image's loader "
          f"{mine}; plan {plan}; last write {last}; started by slot {started[0] if started else '?'} (? = loader before V11)")


def cmd_loader_update(s, args):
    s.write(":SYSTem:LOADer:UPDate")
    err = s.query(":SYSTem:ERRor?")
    if not err.startswith("0"):
        raise SystemExit(f"loader-update: {err}")


def cmd_loader_cut(s, args):
    s.write(f":DEBug:LOADer:CUT {args.n}")
    err = s.query(":SYSTem:ERRor?")
    if not err.startswith("0"):
        raise SystemExit(f"loader-cut: {err}")


def kv(text: str) -> dict:
    """The key=value pairs of a reply (:DEBug:DFLASH?, :DEBug:DFLASH:ETEST?), in order."""
    out = {}
    for item in text.strip().split(","):
        key, _, value = item.partition("=")
        out[key.strip()] = value.strip()
    return out


def cmd_dflash(s, args):
    for k, v in kv(s.query(":DEBug:DFLASH?")).items():
        print(f"{k:>10}  {v}")


def cmd_dflash_etest(s, args):
    s.write(":DEBug:DFLASH:ETEST")
    err = s.query(":SYSTem:ERRor?")
    if not err.startswith("0"):
        raise SystemExit(f"dflash-etest: {err} (the chip is not ready, or a test or an erase is running)")
    t0 = time.time()
    while time.time() - t0 < 10:
        time.sleep(0.1)
        r = kv(s.query(":DEBug:DFLASH:ETEST?"))
        if r.get("state") in ("done", "failed"):
            break
    for k, v in r.items():
        print(f"{k:>14}  {v}")
    ok = r.get("state") == "done" and r.get("verify") == "ok" and r.get("loop") == "ok"
    print("PASS: erase, program, read back, erase; the main loop kept running" if ok else "FAIL")
    if not ok:
        raise SystemExit(1)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ble", action="store_true", help="through the internal BLE bridge instead of USB")
    ap.add_argument("--ble-name", default="HDS25S", help="the bridge's BLE name (default HDS25S)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("status").set_defaults(fn=cmd_status)
    p = sub.add_parser("key")
    p.add_argument("keys", nargs="+", type=int)
    p.set_defaults(fn=cmd_key)
    p = sub.add_parser("log")
    p.add_argument("-f", "--follow", action="store_true")
    p.set_defaults(fn=cmd_log)
    p = sub.add_parser("shot")
    p.add_argument("-o", "--out", type=Path)
    p.set_defaults(fn=cmd_shot)
    p = sub.add_parser("font-install", help="install the matched SPI0 font pack")
    p.add_argument("pack", type=Path)
    p.set_defaults(fn=cmd_font_install)
    p = sub.add_parser("packets", help="export a stopped decode as CSV")
    p.add_argument("out", type=Path)
    p.add_argument("--follow", action="store_true", help="log new decodes until Stop or Ctrl+C")
    p.set_defaults(fn=cmd_packets)
    p = sub.add_parser("theme", help="read or apply a volatile palette from theme.html")
    p.add_argument("file", nargs="?", type=Path)
    p.add_argument("--slot", type=int, choices=range(1, 9), help="save in an SPI0 user slot")
    p.set_defaults(fn=cmd_theme)
    for name, fn, help_text in (("analysis", scope_analysis.export, "save handheld math, FFT or sweep as CSV"),
                                ("capture", scope_analysis.capture, "save stopped channels to NPZ")):
        p = sub.add_parser(name, help=help_text)
        p.add_argument("out", type=Path)
        if name == "analysis":
            p.add_argument("--raw", action="store_true", help="stopped MATH1 samples with CH1 and CH2")
        p.set_defaults(fn=fn)
    p = sub.add_parser("replay", help="measure a saved NPZ offline")
    p.add_argument("archive", type=Path)
    p.add_argument("--csv", type=Path)
    p.add_argument("--fft", type=Path)
    p = sub.add_parser("fixture", help="load a USB generator test frame with output off")
    p.add_argument("kind", choices=("dmx", "rdm", "discovery"))
    p.add_argument("--slots", default="0055aaff", help="DMX slot bytes in hex")
    p.add_argument("--bad-checksum", action="store_true")
    p.set_defaults(fn=scope_analysis.upload)
    p = sub.add_parser("shots")
    p.add_argument("action", nargs="?", default="list", choices=["list", "get", "clear", "status"])
    p.add_argument("which", nargs="?", default="all", help="get: a number from the list, a name (SHOT0007.PNG), or all")
    p.add_argument("-o", "--out", type=Path, help="get: the folder (default out/shots)")
    p.set_defaults(fn=cmd_shots)
    p = sub.add_parser("fpga")
    p.add_argument("reg", help="hex, e.g. 3E")
    p.add_argument("value", nargs="?", help="decimal or 0x hex")
    p.set_defaults(fn=cmd_fpga)
    sub.add_parser("slots").set_defaults(fn=cmd_slots)
    sub.add_parser("loader-update").set_defaults(fn=cmd_loader_update)
    p = sub.add_parser("loader-cut")
    p.add_argument("n", type=int, help="flash operations before the simulated cut (1-100; 0 clears)")
    p.set_defaults(fn=cmd_loader_cut)
    sub.add_parser("dflash").set_defaults(fn=cmd_dflash)
    sub.add_parser("dflash-etest").set_defaults(fn=cmd_dflash_etest)
    args = ap.parse_args()
    try:
        if args.cmd == "replay":
            scope_analysis.replay(args)
            return 0
        with hds25s.HDS25S(ble=args.ble_name if args.ble else None,
                          timeout_ms=10000 if args.cmd == "font-install" else 2000,
                          clock=False if args.cmd == "font-install" else None) as s:
            try:
                args.fn(s, args)
            except KeyboardInterrupt:
                pass
    except (hds25s.HDS25SError, ValueError, OSError, KeyError) as e:
        sys.exit(f"error: {e}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
