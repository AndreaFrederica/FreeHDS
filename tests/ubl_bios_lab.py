"""VE native and stock boot checks with the external HDS272S Unicorn lab."""
from pathlib import Path
import sys
from zlib import crc32

sys.path.insert(0, sys.argv[1])
import stock864_lab as lab
from lab_board import LabBoard
from test_ubl_upgrade import ask, wait

lab.BUILD = Path(sys.argv[2]).resolve()
lab.BACKUP = Path(sys.argv[3]).resolve()


class FastSettle:
    def read(self, cpu, off, size, base):
        if base + off == 0xe0001004:
            self.cycles += 100000
        return super().read(cpu, off, size, base)


class Native(FastSettle, LabBoard):
    pass


class Stock(FastSettle, lab.Stock):
    pass


b = Native(lab.BUILD / 'app.bin')
wait(b, lambda: b.frame_count > 0, 15000)
assert b.registers[0xe000ed08] == 0x800c800 and 'loader' not in ask(b, '*IDN?')
print('native first frame', b.ubl_trace)
b.send(':SYST:LOAD')
wait(b, lambda: len(b.ubl_trace) >= 5 and b.registers.get(0xe000ed08) == 0x8002000)
for _ in range(350):
    b.advance(18000)
assert ask(b, ':UBL:BIOS?').endswith(',FREEHDS_V4')

b = Stock()
b.peripherals.nor1.image[0xd0000] ^= 1
wait(b, lambda: len(b.ubl_trace) >= 2)
b.step(1900)
assert not b.entered and not b.writes and 'loader' in ask(b, '*IDN?')
assert ask(b, ':UBL:BIOS?').endswith(',INVALID')
before = bytes(b.cpu.mem_read(0x800c000, 0x74000))
tail = crc32(before[-0x3000:])
assert ask(b, f':UBL:OWON? {tail:08X}') == 'REFUSED'
assert ask(b, f':UBL:UPP? {tail:08X},08BEBF02') == 'REFUSED'
assert before == b.cpu.mem_read(0x800c000, len(before))
b.peripherals.nor1.image[0xd0000] ^= 1
for index in (0, 4, 0xfff):
    b.internal_flash.settings[index] ^= 1
    assert ask(b, f':UBL:UPP? {tail:08X},F8209C11') == 'REFUSED'
    b.internal_flash.settings[index] ^= 1
assert ask(b, f':UBL:OWON? {tail:08X}') == 'OK'
assert before == b.cpu.mem_read(0x800c000, len(before))
print('modified FPGA refused, matching FPGA accepted, preflight left flash intact')

b = Stock()
b.peripherals.key_code = b.keys['f1']
wait(b, lambda: b.frame_count > 0, 20000)
assert not b.entered and ask(b, ':UBL:BIOS?').endswith('OWON864')
for key, name in [('f2', 'stock-info'), ('back', 'stock-boot')]:
    frames = b.frame_count
    b.press(key)
    wait(b, lambda: b.frame_count > frames, 12000)
    (lab.BUILD / ('bios-' + name + '.png')).write_bytes(b.picture())
b.press('play')
for _ in range(60):
    b.step(250)
    if b.loops > 8:
        break
assert b.entered and b.loops > 8 and b.frame_count and not b.writes
assert crc32(b.peripherals.nor1.image[:1536000], crc32(b.cpu.mem_read(0x800c800, 460800))) == 0xd0e2cc0a
frames = b.frame_count
b.meter_mv = -1234
b.step(690)
assert b.frame_count > frames and not b.writes
(lab.BUILD / 'stock-meter.png').write_bytes(b.picture())
for name, key, steps in [('generator', 'mode', 510), ('output', 'play', 510), ('scope', 'mode', 1100)]:
    b.press(key)
    b.step(steps)
    assert not b.writes
    (lab.BUILD / ('stock-' + name + '.png')).write_bytes(b.picture())
b.scope.signals = (lab.Signal('sine', 1000000, 55), lab.Signal('square', 500, 22))
b.step(2200)
(lab.BUILD / 'stock-sine.png').write_bytes(b.picture())
print('stock main loop', b.frame_count, b.loops, 'samples', len(set(b.scope.records[0])))
assert len(set(b.scope.records[0])) > 1 and not b.writes
b.press('play')
b.step(510)
assert b.scope.stopped
b.press('play')
b.step(2200)
assert not b.scope.stopped and not b.writes
print('scope hold and resume OK')
