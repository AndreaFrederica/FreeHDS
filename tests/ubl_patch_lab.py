"""Check the real Loader with simulated FPGA IDs and reload events. No hardware."""
from pathlib import Path
import sys
from zlib import crc32
from struct import pack

sys.path.insert(0, sys.argv[1])
import stock864_lab as lab
from machine import FPGA_BASE
from test_ubl_upgrade import ask, wait

lab.BUILD = Path(sys.argv[2]).resolve()
lab.BACKUP = Path(sys.argv[3]).resolve()


class Patch(lab.Stock):
    custom = True
    reload_ok = True
    version = 1
    extended = False

    def __init__(self):
        self.commands = []
        super().__init__()
        self.peripherals.key_code = self.keys['f1']

    def read(self, cpu, off, size, base):
        if base + off == 0xe0001004:
            self.cycles += 100000
        if base == FPGA_BASE and self.custom and off >> 17 in (0, 4, 5, 15, 0x98):
            return {0: 0x4648, 4: 0x4453, 5: self.version, 15: 0x8000 if self.extended else 0,
                    0x98: 0x534d if self.extended else 0}[off >> 17]
        return super().read(cpu, off, size, base)

    def write(self, cpu, off, size, value, base):
        if base == FPGA_BASE and off >> 17 in (10, 11):
            self.commands.append((off >> 17, value))
            if self.reload_ok and off >> 17 == 11 and value == 0xb007:
                self.custom = False  # simulate a successful FPGA SRAM reload
            return
        super().write(cpu, off, size, value, base)

    def key(self, key, frames=1):
        target = self.frame_count + frames
        self.press(key)
        wait(self, lambda: self.frame_count >= target, 16000)
        self.step(210)
        print(key, self.ticks, self.frame_count)

    def shot(self, name):
        (lab.BUILD / ('patch-' + name + '.png')).write_bytes(self.picture())


if len(sys.argv) > 4 and sys.argv[4] in ('map1', 'extended', 'legacy', 'wrong-map'):
    # Test the final handoff only. The board's FPGA ID and reload response are simulated.
    mode = sys.argv[4]
    b = Patch()
    b.extended = mode == 'extended'
    b.version = 2 if mode == 'wrong-map' else 1
    data = (lab.BUILD / 'app.bin').read_bytes()
    assert b'FPGA-MAP:1' in data
    if mode == 'legacy':
        data = data.replace(b'FPGA-MAP:1', b'NO-MAP-TAG')
        nor = b.peripherals.nor1.image
        nor[0xd0000:0x190000] = nor[:0xc0000]
        nor[0] ^= 1
    magic = 0x4f53434c
    b.cpu.mem_write(0x800c800, data)
    b.cpu.mem_write(0x800c000, pack('<4I', magic, len(data), crc32(data), 0xffffffff ^ magic ^ len(data) ^ crc32(data)))
    b.peripherals.key_code = 0x3ff
    wait(b, lambda: b.registers.get(0xe000ed08) == 0x800c800 or b.frame_count, 22000)
    assert (b.registers.get(0xe000ed08) == 0x800c800) == (mode != 'wrong-map')
    assert b.commands == ([(10, 13), (11, 0xb007)] if mode == 'legacy' else [])
    print(mode, 'handoff test passed', b.commands)
    sys.exit(0)

if len(sys.argv) > 4 and sys.argv[4] in ('play', 'run', 'boot', 'retry'):
    b = Patch()
    wait(b, lambda: b.frame_count > 0, 20000)
    assert ask(b, ':UBL:BIOS?').endswith('OWON864')
    assert ask(b, ':UBL:BOOT?') == '0800C800'
    assert not b.commands and not b.entered
    mode = sys.argv[4]
    if mode == 'retry':
        b.reload_ok = False
        b.press('play')
        wait(b, lambda: b.frame_count >= 2, 22000)
        b.step(200)
        assert not b.entered and len(b.commands) == 2
        b.reload_ok = True
    if mode in ('play', 'retry'):
        b.press('play')
    else:
        b.send(':LOAD:RUN' if mode == 'run' else ':UBL:BOOT 0800C800')
    wait(b, lambda: b.entered, 22000)
    assert b.commands == [(10, 0), (11, 0xb007)] * (2 if mode == 'retry' else 1)
    assert not b.custom and not b.writes
    print(mode, 'reload before APP OK')
    sys.exit(0)

if len(sys.argv) > 4:
    b = Patch()
    b.peripherals.key_code = 0x3ff
    b.reload_ok = sys.argv[4] == 'auto'
    if sys.argv[4] == 'mismatch':
        b.peripherals.nor1.image[0xd0000] ^= 1
    before = bytes(b.peripherals.nor1.image)
    wait(b, lambda: b.entered or b.frame_count > 0, 25000)
    assert b.entered == b.reload_ok and not b.writes
    assert b.commands == ([] if sys.argv[4] == 'mismatch' else [(10, 0), (11, 0xb007)])
    assert before == bytes(b.peripherals.nor1.image)
    print(sys.argv[4], 'entered', b.entered, 'reload commands', b.commands)
    sys.exit(0)

b = Patch()
nor = b.peripherals.nor1.image
app = b.cpu.mem_read(0x800c800, 460800)
assert crc32(nor[:0x177000], crc32(app)) == 0xd0e2cc0a
wait(b, lambda: b.frame_count > 0, 15000)
assert ask(b, ':UBL:BIOS?').endswith('OWON864') and not b.entered and not b.commands
b.key('f3')
b.key('right', 2)
b.shot('primary')
b.key('right')
b.key('back')
assert not b.commands
nor[0xd0000:0x190000] = nor[:0xc0000]
assert crc32(nor[:0x177000], crc32(app)) == 0xdc28ae0a
nor[0] ^= 1  # synthetic non-stock Primary, never loaded
before = bytes(nor)
flash = b.cpu.mem_read(0x8000000, 0x80000)
b.key('play', 2)
b.shot('golden')
b.key('right')
b.shot('confirm')
b.press('play')
wait(b, lambda: len(b.ubl_trace) >= 4, 15000)
assert b.commands == [(10, 13), (11, 0xb007)], b.commands
b.step(2300)
assert not b.entered and ask(b, ':UBL:BIOS?').endswith('INVALID')
assert bytes(nor) == before and flash == b.cpu.mem_read(0x8000000, 0x80000)
print('Golden reload request, cancel, strict mismatch and flash preservation OK')
