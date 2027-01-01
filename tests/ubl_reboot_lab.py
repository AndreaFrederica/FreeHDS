"""Drive System > Reboot to BIOS with front-panel events on the linked ARM firmware."""
import sys
from pathlib import Path

sys.path.insert(0, sys.argv[1])
from lab_board import LabBoard
from test_ubl_upgrade import ask, wait

build = Path(sys.argv[2])


class Panel(LabBoard):
    def read(self, cpu, off, size, base):
        if base + off == 0xe0001004:
            self.cycles += 100000
        return super().read(cpu, off, size, base)

    def tap(self, key, duration=145):
        self.press(key, duration)
        end = self.ticks + duration + 230
        wait(self, lambda: self.ticks >= end and not self.presses, 15000)


for mode in sys.argv[3:] or ['scope', 'meter', 'generator']:
    b = Panel(build / 'app.bin')
    wait(b, lambda: b.frame_count > 0, 15000)
    assert b.registers[0xe000ed08] == 0x800c800
    if mode != 'scope':
        b.tap('mode', 145 if mode == 'meter' else 1200)
    for key in ['system', 'up', 'right', 'up']:
        b.tap(key)
    prefix = build / ('reboot-' + mode)
    prefix.with_suffix('.png').write_bytes(b.picture())
    b.tap('right')
    prefix.with_suffix('.confirm.png').write_bytes(b.picture())
    b.tap('f4')
    assert len(b.ubl_trace) == 3 and 'loader' not in ask(b, '*IDN?')
    if mode == 'scope':
        # Corrupt only the simulated BIOS CRC and check the APP refuses to leave.
        addr = 0x800bffc
        saved = bytes(b.cpu.mem_read(addr, 4))
        b.cpu.mem_write(addr, bytes([saved[0] ^ 1]) + saved[1:])
        b.tap('right')
        b.tap('f1')
        assert len(b.ubl_trace) == 3 and b.registers[0xe000ed08] == 0x800c800
        prefix.with_suffix('.invalid.png').write_bytes(b.picture())
        b.tap('back')
        b.cpu.mem_write(addr, saved)
    b.tap('right')
    b.tap('f1')
    wait(b, lambda: len(b.ubl_trace) >= 5 and b.registers.get(0xe000ed08) == 0x8002000, 6000)
    assert [e[0] for e in b.ubl_trace] == ['stage0', 'loader', 'app', 'stage0', 'loader']
    assert ask(b, ':UBL:BIOS?').endswith(',FREEHDS_V4')
    prefix.with_suffix('.bios.png').write_bytes(b.picture())
    print(mode, 'cancel and reboot OK', flush=True)
