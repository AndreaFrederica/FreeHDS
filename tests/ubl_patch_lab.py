"""Check the real Loader with simulated FPGA IDs and reload events. No hardware."""
from pathlib import Path
import sys
from zlib import crc32

sys.path.insert(0, sys.argv[1])
import stock864_lab as lab
from machine import FPGA_BASE
from test_ubl_upgrade import ask, wait

lab.BUILD = Path(sys.argv[2]).resolve()
lab.BACKUP = Path(sys.argv[3]).resolve()


class Patch(lab.Stock):
    custom = True
    reload_ok = True

    def __init__(self):
        self.commands = []
        super().__init__()
        self.peripherals.key_code = self.keys['f1']

    def read(self, cpu, off, size, base):
        if base + off == 0xe0001004:
            self.cycles += 100000
        if base == FPGA_BASE and self.custom and off >> 17 in (0, 4, 5):
            return {0: 0x4648, 4: 0x4453, 5: 1}[off >> 17]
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
assert ask(b, ':UBL:BIOS?').endswith('INVALID') and not b.entered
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
