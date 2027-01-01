"""Inject a late READY and an unavailable SPI1 into the linked BIOS, without opening a probe."""
from pathlib import Path
import subprocess
import sys
from zlib import crc32

sim, build, backup, snapshot = map(Path, sys.argv[1:])
sys.path.insert(0, str(sim))
from machine import Machine, FPGA_BASE
from ubl_lab import install
from test_ubl_upgrade import ask, wait

symbols = subprocess.check_output(['arm-none-eabi-nm', build / 'loader.elf'], text=True)
addr = {p[2]: int(p[0], 16) for line in symbols.splitlines() if len(p := line.split()) == 3}
valid = next(k for k in addr if k.startswith('valid.lto_priv'))


class LateBoard(Machine):
    def read(self, cpu, off, size, base):
        if base + off == 0xe0001004:
            self.cycles += 100000
        if base == FPGA_BASE and off >> 17 == 0x49:
            return int(self.ticks >= 600)
        return super().read(cpu, off, size, base)

    def flag(self, name):
        return self.cpu.mem_read(addr[name], 1)[0]

    def settle(self, duration=500):
        end = self.ticks + duration
        wait(self, lambda: self.ticks >= end, 25000)

    def query(self, command):
        self.tx.clear()
        self.send(command)
        wait(self, lambda: not self.rx and self.tx and self.tx[-1] == 10, 40000)
        return bytes(self.tx).decode().strip()


mcu = (snapshot / 'after.bin').read_bytes()
assert crc32(mcu[0xc800:0x7d000]) == 0xf8209c11
nor = (backup / 'fpgaflash.bin').read_bytes()
assert crc32(nor[:0xc0000]) == 0x8401b3f3
b = LateBoard('stock864', backup / 'gd32f303-flash-a.bin', (snapshot / 'dataflash.bin').read_bytes(), nor)
b.ubl_profile = 1
# The panel is scanned by FreeHDS, not the stock APP used to initialize the lab.
b.keys.update(f1=0x37b, f2=0x3bb, play=0x3dd)
b.internal_flash.settings[:] = mcu[0x7d000:0x7d000+len(b.internal_flash.settings)]
b.cpu.mem_write(0x800c800, mcu[0xc800:0x7d000])
install(b, build, mcu[0xc000:0xc010])
b.accelerate(addr['read_bytes'], b.peripherals.nor1, True)
b.peripherals.key_code = b.keys['f1']
port = b.peripherals.nor1
port.jedec_id = bytes(3)
wait(b, lambda: b.frame_count > 0, 30000)
b.settle()
b.press('f2')
b.settle()
assert b.flag('page') == 1 and not b.flag(valid) and not b.flag('available')
(build / 'spi1-late.png').write_bytes(b.picture())
print('SPI1 unavailable: stayed in BIOS', b.ticks, flush=True)
port.jedec_id = bytes.fromhex('c84015')
wait(b, lambda: b.flag(valid) and b.flag('available'), 50000)
b.settle()
assert ask(b, ':UBL:INFO?') == '1,%d,1,0' % int.from_bytes((build / 'loader.ubl').read_bytes()[260:264], 'little')
(build / 'spi1-ready.png').write_bytes(b.picture())
print('Automatic recovery OK', b.ticks, flush=True)
port.image[0x18f000] ^= 1
assert b.query(':UBL:BIOS?').endswith('INVALID')
b.settle()
assert not b.flag(valid)
(build / 'spi1-bad-crc.png').write_bytes(b.picture())
port.image[0x18f000] ^= 1
assert b.query(':UBL:BIOS?').endswith('OPENHDS30469525')
b.settle()
assert b.flag(valid) and bytes(port.image[:len(nor)]) == nor
assert b.cpu.mem_read(0x800c800, 460800) == mcu[0xc800:0x7d000]
print('Golden CRC rejection, SCPI and panel synchronization OK')
