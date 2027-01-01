"""Boot both release APPs under the real Stage 0 and Stage 1 on the external Unicorn lab."""
from pathlib import Path
import re
import struct
import sys
from zlib import crc32

sim, build, backup, *files = map(Path, sys.argv[1:])
sys.path[:0] = [str(sim), str(Path(__file__).resolve().parents[1] / 'tools')]
import ublupdate as host
from machine import Machine, FPGA_BASE
from ubl_lab import install


class Board(Machine):
    custom = False

    def write(self, cpu, off, size, value, base):
        if self.custom and base == FPGA_BASE and off >> 17 in (10, 11):
            self.commands.append((off >> 17, value))
            if self.commands == [(10, 13), (11, 0xb007)] and mode != 'failed':
                self.custom = False
            return
        super().write(cpu, off, size, value, base)

    def read(self, cpu, off, size, base):
        if base + off == 0xe0001004:
            self.cycles += 100000
        if self.custom and base == FPGA_BASE and off >> 17 in (0, 4, 5):
            return {0: 0x4648, 4: 0x4453, 5: 1}[off >> 17]
        return super().read(cpu, off, size, base)


mcu = (backup / 'gd32f303-flash-a.bin').read_bytes()
original = mcu[0x7d000:]
fpga = (backup / 'fpgaflash.bin').read_bytes()
disk = (backup / 'dataflash.bin').read_bytes()
settings = original
mode = 'stock'
if files[0].is_dir():
    snapshot = files.pop(0)
    disk = (snapshot / 'dataflash.bin').read_bytes()
    fpga = (snapshot / 'fpgaflash.bin').read_bytes()
    assert len(fpga) == 2 << 20 and len(disk) == 8 << 20
    assert (snapshot / 'gd32f303-flash-a.bin').read_bytes()[0x7d000:] == original
    mode = 'snapshot'
elif files[0].suffix == '.fpga':
    image = files.pop(0).read_bytes()[64:]
    mode = str(files.pop(0))
    assert mode in ('dual', 'failed', 'bad-primary', 'bad-golden', 'warm')
    nor = bytearray(fpga)
    nor[0xd0000:0x190000] = fpga[:0xc0000]
    assert len(image) <= 0xc0000
    nor[:0xc0000] = image.ljust(0xc0000, bytes([255]))
    if mode == 'bad-golden':
        nor[0x18f000] ^= 1  # outside the stock window, inside Golden
    if mode == 'bad-primary':
        nor[0x1000] ^= 1
    fpga = bytes(nor)
images = [host.upp_image(path.read_bytes(), backup) for path in files]
assert {item[0] for item in images} == {'OWON882', 'OPENHDS30469525'}
sequence = images + [('OWON864', mcu[0xc800:0x7d000], crc32(original))]
for name, app, tail in sequence if mode in ('warm', 'snapshot') else [item for image in sequence for item in (image, image)]:
    b = Board('stock864', backup / 'gd32f303-flash-a.bin', disk, fpga)
    b.commands = []
    b.custom = mode not in ('stock', 'warm')
    b.internal_flash.settings[:] = settings[:len(b.internal_flash.settings)]
    b.ubl_profile = 1
    b.peripherals.nor.jedec_id = bytes.fromhex('c84017')
    b.peripherals.adc0_samples.update({13: 2400, 16: 1700, 17: 1500})
    b.cpu.mem_write(0x800c800, app)
    record = struct.pack('<III', 0x384e574f, crc32(app), tail)
    install(b, build, record + struct.pack('<I', crc32(record)))
    read = int(re.search(r'^([0-9a-f]+) <read_bytes>:', (build / 'loader.dis').read_text(), re.M)[1], 16)
    b.accelerate(read, b.peripherals.nor1, True)
    b.accelerate(0x803e3c0 if name == 'OWON864' else 0x8041984, b.peripherals.nor1, False)
    for i in range(16000):
        b.advance(40000)
        if mode in ('failed', 'bad-primary', 'bad-golden') and b.frame_count:
            assert b.ubl_trace[-1][0] == 'loader'
            assert b.commands == ([(10, 13), (11, 0xb007)] if mode == 'failed' else [])
            assert b.cpu.mem_read(0x800c800, len(app)) == app
            assert b.cpu.mem_read(0x807d000, len(original)) == original
            assert bytes(b.peripherals.nor1.image[:len(fpga)]) == fpga
            print(mode, 'stayed in BIOS', b.commands)
            sys.exit(0)
        if b.frame_count >= 12:
            break
    print(name, b.ubl_trace, hex(b.pc), b.frame_count, hex(crc32(b.cpu.mem_read(0x807d000, 12288))), hex(tail))
    assert b.ubl_trace[-1][0] == 'app' and b.frame_count >= 12
    assert mode in ('dual', 'stock', 'warm', 'snapshot') and not b.custom
    assert b.commands == ([(10, 13), (11, 0xb007)] if mode in ('dual', 'snapshot') else [])
    assert b.cpu.mem_read(0x800c800, len(app)) == app
    (build / (name + ('-' + mode if mode != 'stock' else '') + '.png')).write_bytes(b.picture())
    disk = bytes(b.peripherals.nor.image[:len(disk)])
    settings = bytes(b.cpu.mem_read(0x807d000, len(original)))
    assert settings[4:] == original[4:] and bytes(b.peripherals.nor1.image[:len(fpga)]) == fpga
    expected = struct.pack('<I', crc32(fpga[:1536000], crc32(app)))
    assert settings[:4] == expected
    print('combined record', settings[:4].hex(), 'computed', expected.hex())
