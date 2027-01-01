"""Exercise the F3 actions on the ARM BIOS, stopping at the PA1 power latch write."""
from pathlib import Path
import subprocess
import sys
from zlib import crc32

sys.path.insert(0, sys.argv[1])
from machine import Machine, FPGA_BASE
from test_ubl_upgrade import wait
from ubl_lab import install

build = Path(sys.argv[2])
nor = Path(sys.argv[3]).read_bytes()
assert crc32(nor[:0xc0000]) == 0x8401b3f3 and crc32(nor[0xd0000:0x190000]) == 0xe9967213
symbols = subprocess.check_output(['arm-none-eabi-nm', build / 'loader.elf'], text=True)
addr = {p[2]: int(p[0], 16) for line in symbols.splitlines() if len(p := line.split()) == 3}


class Board(Machine):
    released = False
    custom = False

    def read(self, cpu, off, size, base):
        if base + off == 0xe0001004:
            self.cycles += 100000
        if base == FPGA_BASE and self.custom and off >> 17 in (0, 4, 5):
            return {0: 0x4648, 4: 0x4453, 5: 1}[off >> 17]
        return super().read(cpu, off, size, base)

    def write(self, cpu, off, size, value, base):
        if base + off == 0x40010814 and value & 2:
            self.released = True
        if base == FPGA_BASE and off >> 17 in (10, 11):
            self.commands.append((off >> 17, value))
        super().write(cpu, off, size, value, base)

    def settle(self):
        end = self.ticks + 420
        wait(self, lambda: self.ticks >= end, 15000)

    def key(self, name, frames=1):
        goal = self.frame_count + frames
        self.press(name)
        wait(self, lambda: self.frame_count >= goal, 45000)
        self.settle()
        assert not self.released and not self.commands

    def action(self):
        return self.cpu.mem_read(addr['confirm_reload'], 1)[0]

    def shot(self, name):
        (build / ('switch-' + name + '.png')).write_bytes(self.picture())


def boot():
    b = Board('freehds', build / 'app.bin', bytes([255])*0x800000, nor)
    b.commands = []
    install(b, build)
    # Seed the confirmed BIOS record used by the V47+ Stage 0 fast boot path.
    check = int.from_bytes((build / 'loader.ubl').read_bytes()[-4:], 'little')
    b.cpu.mem_write(0x08001800, check.to_bytes(4, 'little') + (check ^ 0xffffffff).to_bytes(4, 'little') + bytes([255])*2040)
    b.accelerate(addr['read_bytes'], b.peripherals.nor1, True)
    b.peripherals.key_code = b.keys['f1']
    flash = bytes(b.cpu.mem_read(0x8000000, 0x80000))
    wait(b, lambda: b.frame_count > 0, 20000)
    b.settle()
    b.key('f3')
    b.key('right', 2)
    return b, flash


b, flash = boot()
initial = bytes(b.peripherals.nor1.image)
b.shot('primary')
b.key('right')
assert b.action() == 2
b.shot('confirm')
b.key('back')
assert not b.action()
print('cancel OK', flush=True)
b.custom = True
b.key('right')
assert b.action() == 1
b.shot('stock')
b.custom = False
b.key('play')  # Changing direction requires a new confirmation.
assert not b.action()
print('stale direction rejected', flush=True)
for offset in (0, 0xd0000):
    b.key('right')
    assert b.action() == 2
    b.peripherals.nor1.image[offset] ^= 1
    b.key('play', 2)
    b.key('right')
    assert not b.action()
    b.peripherals.nor1.image[offset] ^= 1
    b.key('play', 2)
    print('damage rejected', hex(offset), flush=True)
b.key('right')
assert b.action() == 2
b.press('play')
wait(b, lambda: b.released, 45000)
assert not b.commands and bytes(b.peripherals.nor1.image) == initial
assert flash == bytes(b.cpu.mem_read(0x8000000, 0x80000))
print('PASS: confirmed power latch release, no reload commands or flash changes')

b, flash = boot()
b.custom = True
b.key('right')
assert b.action() == 1
b.press('play')
wait(b, lambda: len(b.commands) >= 2, 45000)
assert b.commands == [(10, 13), (11, 0xb007)] and not b.released
assert bytes(b.peripherals.nor1.image) == initial
assert flash == bytes(b.cpu.mem_read(0x8000000, 0x80000))
print('PASS: FreeHDS requested Golden without power off or flash changes')
