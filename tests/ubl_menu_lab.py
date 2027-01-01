"""Run the Stage 1 front panel on the HDS272S Unicorn board. No probe required."""
import sys
from pathlib import Path

sys.path.insert(0, sys.argv[1])
from machine import Machine
from ubl_lab import install
from test_ubl_upgrade import ask, wait

build = Path(sys.argv[2])


class Panel(Machine):
    def __init__(self, broken=False, dark=False):
        self.dark = dark
        super().__init__('freehds', build / 'app.bin')
        install(self, build)
        if broken:
            self.cpu.mem_write(0x800c000, bytes(16))
        self.peripherals.key_code = self.keys['f1']

    def read(self, cpu, off, size, base):
        if base + off == 0xe0001004:
            self.cycles += 100000
        if self.dark and base + off == 0x60920000:
            return 0
        return super().read(cpu, off, size, base)

    def settle(self, ms=280):
        end = self.ticks + ms
        wait(self, lambda: self.ticks >= end, 12000)

    def capture(self, name, key=None):
        frames = self.frame_count
        if key:
            self.press(key)
        wait(self, lambda: self.frame_count > frames, 12000)
        self.settle()
        assert self.registers[0xe000ed08] == 0x8002000
        (build / ('bios-' + name + '.png')).write_bytes(self.picture())
        print(name, self.frame_count)


b = Panel()
flash = b.cpu.mem_read(0x8000000, 0x80000)
nor = bytes(b.peripherals.nor1.image)
b.capture('boot')
assert ask(b, ':UBL:BIOS?').endswith('FREEHDS_V4')
for name, key in [('firmware','f2'), ('hardware','f3'), ('rescan','play'), ('recovery','f4'),
                  ('verify','play'), ('select','down'), ('check','play'), ('restart','down')]:
    b.capture(name, key)
b.press('play')
wait(b, lambda: len(b.ubl_trace) >= 4)
b.capture('rescue')
assert flash == b.cpu.mem_read(0x8000000, len(flash)) and nor == bytes(b.peripherals.nor1.image)
b.send(':LOAD:BEG 2048,12345678')
assert ask(b, ':LOAD:STAT?').startswith('RECEIVING')
b.press('play')
b.settle()
assert len(b.ubl_trace) == 4
(build / 'bios-busy.png').write_bytes(b.picture())
b.send(':LOAD:DATA 32,00')  # out-of-order chunk, abort before the first page
b.settle()
assert ask(b, ':LOAD:STAT?').startswith('FAILED')
(build / 'bios-failure.png').write_bytes(b.picture())
b.capture('back', 'back')
b.press('play')
wait(b, lambda: b.registers.get(0xe000ed08) == 0x800c800, 12000)
print('verified launch', b.ubl_trace)

b = Panel(broken=True)
b.capture('invalid')
b.press('play')
b.settle()
assert len(b.ubl_trace) == 2 and ask(b, ':UBL:BIOS?').endswith('INVALID')

b = Panel(dark=True)
b.settle(950)
assert not b.frame_count and 'loader' in ask(b, '*IDN?')
b.peripherals.key_code = 0x3ff
b.settle(100)
b.peripherals.key_code = b.keys['f1']
wait(b, lambda: b.registers.get(0xe000ed08) == 0x800c800, 12000)
print('headless UART recovery and F1 launch OK')
