"""Offline tests: unit parsing, value nudge and waveform scaling against a fake transport."""
import datetime
import tempfile
from types import SimpleNamespace
import math
import struct
import sys
import time
import unittest
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools" / "host"))
import hds25s  # noqa: E402
import scope_analysis as analysis  # noqa: E402
import oscm  # noqa: E402

# WAV:PRE? at 200 mV/div (yinc = V/div x 3/80), trace position 0, 250 MSa/s, trigger 2500 samples into the record
PRE = "0,0,8000,1,4.000000000e-09,-1.000000000e-05,0,7.500000000e-03,0.000000000e+00,128"


class FakeDevice:
    """A pyusb device: whether configuration 1 is active, and what set_configuration was asked."""

    def __init__(self, active):
        self.active, self.set_calls = active, 0

    def get_active_configuration(self):
        if self.active is None:
            raise hds25s.usb.core.USBError("Configuration not set")
        cfg = type("Cfg", (), {"bConfigurationValue": self.active})
        return cfg

    def set_configuration(self):
        self.set_calls += 1
        self.active = 1


class UsbConfigurationTest(unittest.TestCase):
    def link(self, dev):
        link = hds25s.UsbLink.__new__(hds25s.UsbLink)
        link.dev = dev
        return link

    def test_active_configuration_is_left_alone(self):
        dev = FakeDevice(1)
        self.link(dev)._configure()
        self.assertEqual(dev.set_calls, 0)  # a composite device keeps its drivers on the other interfaces

    def test_unconfigured_device_is_configured(self):
        for active in (None, 0):
            dev = FakeDevice(active)
            self.link(dev)._configure()
            self.assertEqual(dev.set_calls, 1)


class FakeLink:
    """A link (as UsbLink/BleLink) that answers each command from a function of the command text."""
    binary = True

    def __init__(self, answer):
        self.answer, self.pending = answer, b""

    def write(self, data, timeout_ms):
        self.pending = self.answer(data.decode().rstrip("\n"))

    def reply(self, timeout_ms):
        return self.pending

    more = reply

    def drain(self):
        pass

    def close(self):
        pass


def FakeScope(data: bytes, pre: str = PRE):
    """Answers WAV:PRE? and WAV:DATA? (an IEEE block), as the open firmware; other commands get nothing."""
    def answer(cmd):
        if cmd == "WAV:PRE?":
            return (pre + "\n").encode()
        if cmd == "WAV:DATA?":
            return b"#4" + f"{len(data):04d}".encode() + data + b"\n"
        return b""
    return hds25s.HDS25S(link=FakeLink(answer), lock=False)


def FakeMeter(func: str, meas: str, rang: str = "3", ranges: str = "5,0.2,2,20,200,1000", func2: str = '"NONe"'):
    """Replies like the open firmware's meter (OpenOSC's commands)."""
    replies = {"FUNC?": func, "FUNC2?": func2, "MEAS?": meas, "RANG?": rang, "SYST:DMM:RANG:LIST?": ranges}
    return hds25s.HDS25S(link=FakeLink(lambda cmd: (replies[cmd] + "\n").encode()), lock=False)


class Tests(unittest.TestCase):
    def test_kept_gives_an_unset_stop_back_whole(self):
        """A WAV:STOP never set answers the 32K record's length; given back as that, it cut a later 64K Single (session 4)."""
        class Scope(hds25s.HDS25S):
            def __init__(self, stop=None):
                self.stop, self.sent = stop, []
            def query(self, cmd):
                return {"WAV:STOP?": self.stop or "32768", "ACQ:MDEP?": "32768", "SYST:MODE?": "SCOP", "TRIG:STAT?": "RUN"}.get(cmd, "0")
            def write(self, cmd):
                self.sent.append(cmd)
                if cmd.startswith("WAV:STOP "):
                    self.stop = cmd.split()[1]
        s = Scope()
        with s.kept("CHAN1:SCAL"):  # no WAV:STOP among the keys: nothing about it (a KeyError once)
            pass
        self.assertEqual(s.stop, None)
        for set_, end in ((None, "65536"), ("1000", "1000")):
            s = Scope(set_)
            with s.kept("WAV:STOP"):
                pass
            self.assertEqual(s.stop, end)

    def test_dmm(self):
        self.assertEqual(FakeMeter('"RES"', "1E+9").dmm_read(), float("inf"))  # overload
        self.assertAlmostEqual(FakeMeter('"VOLT"', "1.200000e-04").dmm_read(), 1.2e-4)  # SI, mV ranges too
        self.assertTrue(math.isnan(FakeMeter('"VOLT"', "NAN").dmm_read()))
        self.assertEqual(FakeMeter('"VOLT"', "0").dmm_function(), "DCV")
        self.assertEqual(FakeMeter('"VOLT AC"', "0", func2='"FREQ"').dmm_function(), "FREQ")
        self.assertEqual(FakeMeter('"VOLT"', "0").dmm_range(), "20V")
        self.assertEqual(FakeMeter('"VOLT"', "0", rang="1").dmm_range(), "200mV")
        self.assertEqual(FakeMeter('"RES"', "0", rang="2", ranges="7,200,2000,2e4,2e5,2e6,2e7,1e8").dmm_range(), "2kΩ")
        self.assertEqual(FakeMeter('"DIOD"', "0", rang="NAN", ranges="0").dmm_range(), "")
        self.assertEqual(FakeMeter('"CURR"', "0", rang="1", ranges="1,10").dmm_range(), "10A")

    def test_dmm_set_range(self):
        """A label as RANG's index in the volts table, also from mV, which lists only its own range; current is never left
        or entered by a range."""
        class Meter(hds25s.HDS25S):
            def __init__(self, func, ranges):
                self.func, self.ranges, self.sent = func, ranges, []
            def query(self, cmd):
                return {"FUNC?": self.func, "FUNC2?": '"NONe"', "SYST:DMM:RANG:LIST?": self.ranges}[cmd]
            def write(self, cmd):
                self.sent.append(cmd)
                if cmd == "CONF:VOLT:DC":
                    self.ranges = "5,0.2,2,20,200,1000"
        for start, rng, sent in (("5,0.2,2,20,200,1000", "20V", ["RANG 3"]), ("1,0.2", "200mV", ["RANG 1"]),
                                 ("1,0.2", "20V", ["CONF:VOLT:DC", "RANG 3"])):
            m = Meter('"VOLT"', start)
            m.dmm_set_range(rng)
            self.assertEqual(m.sent, sent)
        m = Meter('"CURR"', "1,10")
        with self.assertRaises(hds25s.HDS25SError):
            m.dmm_set_range("200mA")
        self.assertEqual(m.sent, [])

    def test_parse_si(self):
        for text, want in [("200mV", 0.2), ("20us", 20e-6), ("25MSa/s", 25e6), ("1.40V", 1.4),
                           ("10X", 10), ("500 mV", 0.5), ("-1.5V", -1.5)]:
            self.assertAlmostEqual(hds25s.parse_si(text), want, msg=text)

    def test_num_has_no_exponent(self):
        self.assertEqual(hds25s._num(9.9e-05), "0.000099")
        self.assertEqual(hds25s._num(100000.0), "100000")
        self.assertEqual(hds25s._num(-0.2001), "-0.2001")
        self.assertEqual(hds25s._num(0), "0")

    def test_waveform_scaling(self):
        counts = np.zeros(8000, dtype=int)
        counts[0], counts[1] = 25, -25  # +-1 division
        data = (np.round(counts * 16 / 15) + 128).astype(np.uint8)  # the firmware's bytes (docs/scpi.md)
        t, v = FakeScope(data.tobytes()).waveform(1)
        self.assertEqual(len(v), 8000)
        self.assertAlmostEqual(v[0], 0.2, delta=0.004)  # within half a code
        self.assertAlmostEqual(v[1], -0.2, delta=0.004)
        self.assertAlmostEqual(v[2], 0.0)
        self.assertAlmostEqual(t[0], -1e-5)
        self.assertAlmostEqual(t[2500], 0.0)
        self.assertAlmostEqual(t[1] - t[0], 4e-9)

    def test_counts_round_trip(self):
        counts = np.arange(-119, 120)  # the codes that fit a byte (16/15 x 119 + 128 = 255)
        data = (np.round(counts * 16 / 15) + 128).astype(np.uint8)
        _, got = FakeScope(data.tobytes()).counts(1)
        self.assertTrue(np.array_equal(got, counts))

    def test_decode_items(self):
        body = b"110,629,48,0,48\n630,1149,69,1,69!\n"
        replies = {"DEC:DATA?": b"#2" + f"{len(body):02d}".encode() + body + b"\n"}
        s = hds25s.HDS25S(link=FakeLink(lambda cmd: replies[cmd]), lock=False)
        self.assertEqual(s.decode_items(), [(110, 629, 0x48, 0, "48"), (630, 1149, 0x69, 1, "69!")])
        replies = {"DEC:DATA?": b"NAN\n", "DEC:RES?": b"NONE,UART,0,500000,0,0,0,0,0,0\n"}
        s = hds25s.HDS25S(link=FakeLink(lambda cmd: replies[cmd]), lock=False)
        with self.assertRaises(hds25s.HDS25SError):
            s.decode_items()

    def test_stopped_dmx_export(self):
        import csv
        import tempfile
        from types import SimpleNamespace
        import oscm

        def answer(cmd):
            if cmd == "TRIG:STAT?":
                return b"STOP\n"
            if cmd == "DEC:STAM?":
                return b"42,2000\n"
            if cmd == "DEC:RES?":
                return b"OK,DMX,514,2000000,0,-30,30,0,0,0,0\n"
            self.assertIn(cmd, ["DEC:DATA? 0", "DEC:DATA? 200", "DEC:DATA? 400"])
            first = int(cmd.split()[1])
            body = "".join(f"{i},{i+1},AB,{4 if not i else 0},AB\n" for i in range(first, min(first + 200, 514)))
            return (f"#4{len(body):04d}" + body + "\n").encode()

        with tempfile.TemporaryDirectory() as d, hds25s.HDS25S(link=FakeLink(answer), lock=False) as scope:
            path = Path(d) / "capture.csv"
            oscm.cmd_packets(scope, SimpleNamespace(out=path, follow=False))
            with path.open(newline="") as f:
                rows = list(csv.DictReader(f))
            self.assertEqual([int(row["start"]) for row in rows], list(range(514)))
            self.assertEqual(rows[-1]["packet"], "1")

    def test_ble_text_reply_end(self):
        import hds25s_ble
        self.assertTrue(hds25s_ble._is_text_reply(b"OWON,HDS25S,12345678,V8.8.0\r\n"))
        self.assertTrue(hds25s_ble._is_text_reply("200Ω\r\n".encode()))
        self.assertFalse(hds25s_ble._is_text_reply(b"2.0000e-0"))  # split mid-reply
        self.assertFalse(hds25s_ble._is_text_reply(struct.pack("<I", 9) + b'{"a":"b"}\n'))  # binary block

    def test_ble_reply_split_and_cut(self):
        import queue
        import hds25s_ble
        link = hds25s_ble.BleLink.__new__(hds25s_ble.BleLink)  # framing only: no radio
        link._q = queue.Queue()
        for part in (b"12.3", b"45\r\n"):
            link._q.put(part)
        self.assertEqual(link.reply(500), b"12.345\r\n")
        link._q.put(b"12.3")  # the rest never comes: an error, not a wrong reading
        with self.assertRaises(TimeoutError):
            link.reply(300)

    def test_ble_b64_reply(self):
        """OpenScopemeter's binary replies on USART0: one base64 line, in any number of notifications."""
        from unittest import mock
        import base64
        import queue
        import hds25s_ble
        payload = bytes(range(256)) * 20 + b"\x00\n"
        line = b"B64 " + base64.b64encode(payload) + b"\r\n"
        link = hds25s_ble.BleLink.__new__(hds25s_ble.BleLink)
        link._q = queue.Queue()
        for i in range(0, len(line), 237):  # the bridge notifies in MTU-sized pieces
            link._q.put(line[i:i + 237])
        self.assertEqual(link.reply(500), payload)
        for part in (b"B", b"6", b"4 AAEC", b"AwQ=\r\n"):  # a notification cut inside the prefix
            link._q.put(part)
        self.assertEqual(link.reply(500), bytes([0, 1, 2, 3, 4]))
        link._q.put(line[:100])  # the rest never comes: an error, not a short block
        with mock.patch.object(hds25s_ble, "BIN_STALL_S", 0.2):
            with self.assertRaises(TimeoutError):
                link.reply(500)
        for bad in (b"B64 AAE\r\n", b"B64 A*EC\r\n"):  # base64 lost a character, or got a stray one
            with self.assertRaises(hds25s.HDS25SError):
                hds25s_ble.decode_b64_reply(bad)
        self.assertEqual(hds25s_ble.decode_b64_reply(b"B64 \r\n"), b"")

    def test_ble_raw_binary_reply(self):
        """A bridge since 2026-12-11 decodes the scope's B64 lines: blocks and PNGs arrive as USB gives them."""
        from unittest import mock
        import queue
        import zlib
        import hds25s_ble
        data = bytes(range(256)) * 20 + b"\r\n\x00B64 \n"  # line ends and a "B64 " inside the data
        block = b"#4" + b"%04d" % len(data) + data + b"\n"
        link = hds25s_ble.BleLink.__new__(hds25s_ble.BleLink)
        link._q = queue.Queue()
        for i in range(0, len(block), 244):
            link._q.put(block[i:i + 244])
        self.assertEqual(link.reply(500), block)
        for part in (b"#", b"3", b"00", b"4\x00\x01\x02", b"\x03", b"\n"):  # split anywhere, the \n alone at the end
            link._q.put(part)
        self.assertEqual(link.reply(500), b"#3004\x00\x01\x02\x03\n")
        chunk = lambda kind, body: (len(body).to_bytes(4, "big") + kind + body
                                    + zlib.crc32(kind + body).to_bytes(4, "big"))
        png = (hds25s_ble.PNG_SIGNATURE + chunk(b"IHDR", bytes(13)) + chunk(b"IDAT", b"IEND" * 300)
               + chunk(b"IEND", b""))
        for i in range(0, len(png), 100):
            link._q.put(png[i:i + 100])
        self.assertEqual(link.reply(500), png)
        link._q.put(b"#3004\x00\x01\x02\x03\nOpenHDS,HDS25S,1,2\r\n")  # two replies in one notification (a burst)
        self.assertEqual(link.reply(500), b"#3004\x00\x01\x02\x03\n")
        self.assertEqual(link.reply(500), b"OpenHDS,HDS25S,1,2\r\n")
        link._q.put(block[:1000])  # the rest never comes: an error, not a short block
        with mock.patch.object(hds25s_ble, "BIN_STALL_S", 0.2):
            with self.assertRaises(TimeoutError):
                link.reply(500)
        self.assertEqual(hds25s_ble.binary_length(b"error\r\n"), -1)
        self.assertEqual(hds25s_ble.binary_length(b"#x"), -1)
        self.assertIsNone(hds25s_ble.binary_length(b"\x89PN"))
        link._q.put(b"LOG END 0 0\r\n")  # more(): whatever comes next, as it comes
        self.assertEqual(link.more(500), b"LOG END 0 0\r\n")

    def test_binary_over_ble_only_from_open_firmware(self):

        class B64Link(FakeLink):  # a BleLink that has decoded its B64 lines
            binary, b64 = False, True

        block = b"#3004" + b"\x00\x01\x02\x03"
        def open_fw(cmd):
            return b"OpenScopemeter,HDS25S,SER,0.5\r\n" if cmd == "*IDN?" else block
        s = hds25s.HDS25S(link=B64Link(open_fw), lock=False)
        self.assertTrue(s.binary_ok())
        self.assertEqual(s.query_ieee(":DEBug:STATus?"), b"\x00\x01\x02\x03")
        stock = hds25s.HDS25S(link=B64Link(lambda cmd: b"OWON,HDS25S,12345678,V8.8.0\r\n"), lock=False)
        self.assertFalse(stock.binary_ok())
        with self.assertRaises(hds25s.HDS25SError):
            stock.query_ieee(":DEBug:STATus?")
        self.assertTrue(hds25s.HDS25S(link=FakeLink(lambda c: b""), lock=False).binary_ok())  # USB: no question asked

    def test_clock_sync(self):
        sent = []

        def scope(idn, sync_reply):
            def answer(cmd):
                sent.append(cmd)
                return (idn if cmd == "*IDN?" else sync_reply) + b"\r\n"
            return FakeLink(answer)

        # OpenHDS with the clock: UTC now, the local offset, now as the stamp
        s = hds25s.HDS25S(link=scope(b"OpenHDS,HDS25S,SER,0.15.0", b"1796336100,-300,1796336100"), lock=False,
                          clock=True)
        self.assertEqual(sent[0], "*IDN?")
        utc, tz, stamp = sent[1].split(" ")[1].split(",")
        self.assertTrue(sent[1].startswith(":SYST:CLOC:SYNC? ") and utc == stamp and abs(int(utc) - time.time()) < 5)
        offset = datetime.datetime.now().astimezone().utcoffset().total_seconds() / 60
        self.assertEqual(int(tz), round(offset))
        self.assertTrue(s.sync_clock())
        # an older OpenHDS or its loader: "error", no exception; stock: nothing sent; a given link: not by default
        sent.clear()
        self.assertFalse(hds25s.HDS25S(link=scope(b"OpenHDS,HDS25S,SER,0.14", b"error"), lock=False).sync_clock())
        sent.clear()
        hds25s.HDS25S(link=scope(b"OWON,HDS25S,1,V8.8.0", b""), lock=False, clock=True)
        self.assertEqual(sent, ["*IDN?"])
        sent.clear()
        hds25s.HDS25S(link=scope(b"OpenHDS,HDS25S,SER,0.15.0", b"1,0,1"), lock=False)
        self.assertEqual(sent, [])

    def test_ble_wake_retries_a_lost_first_line(self):
        class LossyLink(FakeLink):  # the first line after the bridge wakes is lost
            b64, binary, sent, drained = True, False, 0, 0

            def write(self, data, timeout_ms):
                self.sent += 1
                self.pending = None if self.sent == 1 else b"OpenHDS,HDS25S,SER,0.7\r\n"

            def reply(self, timeout_ms):
                if self.pending is None:
                    raise TimeoutError
                return self.pending

            def drain(self):
                self.drained += 1

        link = LossyLink(None)
        s = hds25s.HDS25S(link=link, lock=False)
        s.wake()
        self.assertEqual(link.sent, 2)
        self.assertTrue(s.binary_ok() and link.sent == 2)  # settled by the wake: no third *IDN?
        self.assertEqual(link.drained, 2)  # at open, then after the retry

        class DeadLink(LossyLink):
            def write(self, data, timeout_ms):
                self.pending = None

        with self.assertRaises(hds25s.HDS25SError):
            hds25s.HDS25S(link=DeadLink(None), lock=False).wake()

    def test_binary_over_ble_from_the_renamed_firmware(self):
        class B64Link(FakeLink):
            binary, b64 = False, True

        block = b"#3004" + b"\x00\x01\x02\x03"
        s = hds25s.HDS25S(link=B64Link(lambda c: b"OpenHDS,HDS25S,SER,0.6\r\n" if c == "*IDN?" else block), lock=False)
        self.assertTrue(s.binary_ok())
        self.assertEqual(s.query_ieee(":DEBug:STATus?"), b"\x00\x01\x02\x03")

    def test_oscm_status_through_a_decoded_link(self):
        """oscm status reads the 160-byte block the firmware sends as base64 over BLE, same as over USB."""
        import oscm

        class B64Link(FakeLink):
            binary, b64 = False, True

        fields = {n: i + 1 for i, (n, f) in enumerate(oscm.STATUS) if f in "Ii"}
        raw = b"".join(struct.pack("<" + f, fields[n]) if n in fields else bytes(range(12))
                       for n, f in oscm.STATUS)
        block = b"#3" + b"%03d" % len(raw) + raw + b"\n"
        link = B64Link(lambda cmd: b"OpenScopemeter,HDS25S,SER,0.5\r\n" if cmd == "*IDN?" else block)
        st = oscm.status(hds25s.HDS25S(link=link, lock=False))
        self.assertEqual(st["loops"], fields["loops"])
        self.assertEqual(st["battery_mv"], fields["battery_mv"])
        self.assertEqual(st["meter_frame"], bytes(range(12)))

    def test_show_reply(self):
        import hds
        self.assertEqual(hds.show_reply("2kΩ\r\n".encode()), "2kΩ")
        self.assertEqual(hds.show_reply(b"#3004\x00\x01\x02\x03\n"), "<10 bytes binary> 23 33 30 30 34 00 01 02 03 0a")

    def test_blelog_parse(self):
        import blelog
        self.assertIsNone(blelog.parse_dump(b"120 boot\r\n"))  # trailer not here yet
        self.assertIsNone(blelog.parse_dump(b"120 boot\r\nLOG END 10 0"))  # trailer cut
        self.assertEqual(blelog.parse_dump(b"LOG END 0 0\r\n"), ([], 0, 0))  # nothing logged
        self.assertEqual(blelog.parse_dump(b"120 boot\r\n135 key 5\r\nLOG END 21 2\r\n"),
                         (["120 boot", "135 key 5"], 2, 0))
        self.assertEqual(blelog.parse_dump(b"120 bo\r\nLOG END 10 0\r\n")[2], 2)  # bridge lost 2 bytes
        self.assertIsNone(blelog.parse_dump(b"99 text LOG END 1 1\r\n"))  # only at a line start

    def test_blelog_poll_reads_to_the_trailer(self):
        import blelog

        class ChunkLink(FakeLink):  # BleLink.reply returns a reply in pieces, each ending at a \n
            def __init__(self, chunks):
                super().__init__(None)
                self.reply_chunks = chunks

            def write(self, data, timeout_ms):
                self.sent, self.chunks = data, list(self.reply_chunks)

            def reply(self, timeout_ms):
                if not self.chunks:
                    raise TimeoutError
                return self.chunks.pop(0)

            more = reply

        link = ChunkLink([b"120 boot\r\n", b"135 key 5\r\n", b"LOG END 21 0\r\n"])
        self.assertEqual(blelog.poll(hds25s.HDS25S(link=link, lock=False)), (["120 boot", "135 key 5"], 0, 0))
        self.assertEqual(link.sent, b"LOG?\n")
        cut = ChunkLink([b"120 boot\r\n"])  # the trailer never arrives: an error, not a silent gap
        with self.assertRaises(hds25s.HDS25SError):
            blelog.poll(hds25s.HDS25S(link=cut, lock=False))

    def test_one_session_at_a_time(self):
        import tempfile
        from unittest import mock
        with tempfile.TemporaryDirectory() as d, mock.patch.object(hds25s, "LOCK_PATH", Path(d) / "hds25s.lock"):
            first = hds25s.HDS25S(link=FakeLink(lambda c: b""))
            with self.assertRaises(hds25s.BusyError):
                hds25s.HDS25S(link=FakeLink(lambda c: b""))
            first.close()
            hds25s.HDS25S(link=FakeLink(lambda c: b"")).close()   # free again after close

    def test_busy_closes_the_callers_link(self):
        import tempfile
        from unittest import mock
        with tempfile.TemporaryDirectory() as d, mock.patch.object(hds25s, "LOCK_PATH", Path(d) / "hds25s.lock"):
            first = hds25s.HDS25S(link=FakeLink(lambda c: b""))
            link = mock.MagicMock()
            with self.assertRaises(hds25s.BusyError):
                hds25s.HDS25S(link=link)
            link.close.assert_called_once()
            with mock.patch("hds25s_ble.BleLink") as ble, self.assertRaises(hds25s.BusyError):
                hds25s.HDS25S(ble="HDS25S")           # busy: the BLE link is never built
            ble.assert_not_called()
            first.close()

    def test_find_stock_then_open_firmware(self):
        from types import SimpleNamespace as Dev
        from unittest import mock
        stock, ours = Dev(product="12345678"), Dev(product="OpenScopemeter HDS25S")
        other = Dev(product="Some other test device")

        def finder(found, shared):
            def find(idVendor, idProduct, find_all=False, backend=None):
                if (idVendor, idProduct) == (hds25s.VID, hds25s.PID):
                    return [found] if find_all and found else found
                return list(shared) if find_all else (shared[0] if shared else None)
            return find

        with mock.patch.object(hds25s.usb.core, "find", finder(stock, [ours])):
            self.assertIs(hds25s._find(None), stock)          # stock's pair first
        with mock.patch.object(hds25s.usb.core, "find", finder(None, [other, ours])):
            self.assertIs(hds25s._find(None), ours)           # ours only by its product string
        with mock.patch.object(hds25s.usb.core, "find", finder(None, [other])):
            self.assertIsNone(hds25s._find(None))             # a test device sharing the IDs is not taken
        for name in ("FreeHDS", "FreeHDS HDS25S"):               # 0.21.1's name for every model, and the one before
            new = Dev(product=name)
            with mock.patch.object(hds25s.usb.core, "find", finder(None, [other, new])):
                self.assertIs(hds25s._find(None), new)


class PortTest(unittest.TestCase):
    def test_math_snapshots(self):
        from mathlink import decode
        frame = b"FFT2" + struct.pack("<12f", 25, 4096, 1, 0, 100, -6, 1, 2, 19, 22, 3, 0)
        frame += struct.pack("<h", -6 * 128) * 2048
        names, table, stats = analysis.analysis_table(frame)
        self.assertEqual(names, ("frequency_hz", "dbfs"))
        self.assertEqual(tuple(table[-1]), (25 * 2047, -6))
        self.assertEqual(stats["peak_hz"], 100)
        data = b"MTH1" + struct.pack("<4f", .125, -1, 8, 2)
        data += struct.pack("<ff", -.25, .75)*300 + struct.pack("<ff", -2, 3)*300
        names, table, _ = analysis.analysis_table(data)
        self.assertEqual(names, ("time_s", "M1_min", "M1_max", "M2_min", "M2_max"))
        self.assertEqual(tuple(table[2]), (-.75, -.25, .75, -2, 3))
        raw = b"MTR1" + struct.pack("<8f", 8, -.25, 1, 2, 1, 2, -1, math.nan)
        client = SimpleNamespace(record=lambda raw, data=raw: decode(data) if raw else None)
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "math.csv"
            args = SimpleNamespace(out=path, raw=True)
            analysis.export(SimpleNamespace(math_channel=lambda: client), args)
            self.assertEqual(path.read_text().splitlines(), [
                "time_s,CH1_V,CH2_V,M1,M2", "-0.25,1.0,2.0,-1.0,"])
            with self.assertRaises(FileExistsError):
                analysis.export(SimpleNamespace(math_channel=lambda: client), args)

    def test_analysis_snapshots(self):
        block = b"FFT1" + struct.pack("<6f", 4, 80, 1, 2, 34, 5.35) + bytes(512 * 4)
        names, table, stats = analysis.analysis_table(block)
        self.assertEqual(table[-1, 0], 2044)
        self.assertEqual(stats["peak_hz"], 80)
        bode = b"BODE" + struct.pack("<6f", 10, 0, 0, 1000, -6, -90)
        self.assertAlmostEqual(analysis.analysis_table(bode)[2]["crossing_0_hz"], 100)
        for bad in (block[:-4], bode[:-4], b"BODE", b"BODE" + bytes(12), b"????"):
            with self.assertRaises(ValueError):
                analysis.analysis_table(bad)

    def test_archive(self):
        commands = []
        replies = {"TRIG:STAT?": "STOP", "CHAN1:DISP?": "1", "CHAN2:DISP?": "1", "WAV:SOUR?": "CHAN2",
                   "WAV:STAR?": "17", "WAV:STOP?": "111", "WAV:POIN?": "100", "ACQ:MDEP?": "8000", "WAV:PRE?": PRE}
        seq = iter([21, 21, 21, 22])
        angle = np.arange(8000) * (2 * np.pi / 80)
        def answer(cmd):
            commands.append(cmd)
            if cmd == "WAV:SEQ?":
                return str(next(seq)).encode()
            if cmd == "WAV:DATA?":
                second = commands[-4] == "WAV:SOUR CHAN2"
                v = 40 * np.sin(angle - np.pi / 4) if second else 80 * np.sin(angle)
                return b"#48000" + np.rint(128 + v).astype(np.uint8).tobytes()
            return replies.get(cmd, "").encode()
        with tempfile.TemporaryDirectory() as d, hds25s.HDS25S(link=FakeLink(answer), lock=False) as scope:
            root = Path(d)
            args = SimpleNamespace(out=root / "wave.npz", csv=root / "wave.csv", fft=root / "fft.csv")
            analysis.capture(scope, args)
            args.archive = args.out
            result = analysis.replay(args)
            self.assertAlmostEqual(result["ch1"]["frequency_hz"], 3125000, delta=1)
            self.assertAlmostEqual(result["ch2_over_ch1"]["phase_deg"], -45, delta=.2)
            self.assertAlmostEqual(result["ch2_over_ch1"]["gain_db"], -6.02, delta=.1)
            self.assertEqual(len(args.csv.read_text().splitlines()), 8001)
            self.assertEqual(len(args.fft.read_text().splitlines()), 4002)
            args.out = root / "changed.npz"
            with self.assertRaisesRegex(ValueError, "record changed"):
                analysis.capture(scope, args)
            self.assertFalse(args.out.exists())
            self.assertEqual(commands[-4:], ["WAV:SOUR CHAN2", "WAV:POIN 100", "WAV:STAR 17", "WAV:STOP 111"])
            self.assertNotIn("RUN", commands)

    def test_packets(self):
        stamps = iter(["7,10", "7,10", "8,10", "9,10"])
        def query(cmd):
            return next(stamps) if cmd == "DEC:STAM?" else "OK,DMX,514,1000000,0,0,0,0,0,0,0"
        def items(offset):
            return [(n, n+1, 0, 4 if n == 0 else 0, "00") for n in range(offset, min(offset+200, 514))]
        scope = SimpleNamespace(query=query, decode_items=items)
        stamp, rows = oscm.packet_snapshot(scope)
        self.assertEqual(len(rows), 514)
        self.assertEqual(rows[0][9], -1e-5)
        self.assertIsNone(oscm.packet_snapshot(scope, stamp))

    def test_dmx_timing(self):
        def query(cmd):
            return "4,0" if cmd == "DEC:STAM?" else "OK,DMX,2,2000000,0,0,0,0,0,0,0"
        def items(offset):
            return [(10, 233, 200, 4, "BRK"), (4010, 4233, 200, 4, "BRK")]
        _, rows = oscm.packet_snapshot(SimpleNamespace(query=query, decode_items=items))
        self.assertEqual(rows[1][-4:], [100, 12, 2000, 500])

    def test_generator_frames(self):
        for kind, count, start in (("dmx", 5, 33), ("rdm", 26, 52), ("discovery", 24, 4)):
            for bad in (False, True):
                rate, data = analysis.fixture(kind, bytes.fromhex("0055aaff"), bad)
                self.assertLessEqual(len(data), 2048)
                bits = np.frombuffer(data, "<u2")[::rate // 250000] // 4095
                words = bits[start:start+count*11].reshape(count, 11)
                self.assertTrue((words[:, 0] == 0).all() and (words[:, -2:] == 1).all())
                frame = np.packbits(words[:, 1:9], axis=1, bitorder="little").tobytes()
                if kind == "dmx":
                    self.assertEqual(frame, bytes.fromhex("000055aaff"))
                elif kind == "rdm":
                    self.assertEqual(frame[2], len(frame) - 2)
                    self.assertEqual(sum(frame[:-2]) ^ bad, int.from_bytes(frame[-2:], "big"))
                else:
                    self.assertEqual(sum(frame[8:20]) ^ bad, (frame[20] & frame[21]) * 256 + (frame[22] & frame[23]))
        with self.assertRaises(ValueError):
            analysis.fixture("dmx", bytes(89), False)
        with self.assertRaises(ValueError):
            analysis.upload(SimpleNamespace(query=lambda cmd: "1"), SimpleNamespace(ble=False))


if __name__ == "__main__":
    unittest.main()
