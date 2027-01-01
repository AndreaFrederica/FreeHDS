"""Exercise actual VE Stage0, Loader and unmodified upstream V3 APP. No hardware."""
from pathlib import Path
import sys
import struct
from zlib import crc32
import re
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_R0

sys.path[:0] = [sys.argv[1], str(Path(__file__).resolve().parents[1] / 'tools')]
from machine import Machine
from ubl_lab import install
from ublupdate import upstream_image, validate
from test_ubl_upgrade import ask, wait, writable_loader

build = Path(sys.argv[2])
original = Path(sys.argv[3])
wrapped = upstream_image(original.read_bytes())
validate(wrapped, 1, False)
magic = 0x4f53434c
checksum = crc32(wrapped)
record = struct.pack('<4I', magic, len(wrapped), checksum, ~(magic ^ len(wrapped) ^ checksum) & 0xffffffff)


class Bench(Machine):
    def read(self, cpu, off, size, base):
        if base + off == 0xe0001004:  # advance vendor-independent cycle counter during bus settle
            self.cycles += 100000
        return super().read(cpu, off, size, base)


b = Bench('freehds', original)
b.ubl_profile = 1
b.cpu.mem_write(0x800c800, wrapped[:2048])
install(b, build, record)
assert b.cpu.mem_read(0x800d000, len(wrapped)-2048) == original.read_bytes()
wait(b, lambda: b.frame_count > 0, 15000)
print('V3 boot', b.ubl_trace, hex(b.registers[0xe000ed08]), b.frame_count)
assert b.registers[0xe000ed08] == 0x800d800
ident = ask(b, '*IDN?')
assert ident.startswith('FreeHDS,') and 'loader' not in ident
print('upstream', ident.split(',')[-1])
b.send(':SYST:LOAD')
wait(b, lambda: len(b.ubl_trace) >= 5 and b.registers.get(0xe000ed08) == 0x8002000)
for _ in range(350): b.advance(18000)
print('return', b.ubl_trace, ask(b, '*IDN?').split(',')[-1])
assert ask(b, ':UBL:BIOS?') == 'HDS272S,VE,SPI1-AB,UPSTREAM_V3'
assert ask(b, ':UBL:BOOT?') == '0800D800,0800D000'
b.send(':UBL:BOOT 0807D000')
assert not ask(b, ':SYST:ERR?').startswith('0,')
print('invalid target rejected', ask(b, ':UBL:INFO?'))
# Lead and direct routes share a reset PC. Check the actual handoff argument.
lead = []
entry = int(re.search(r'^(\w+) <handoff_jump>:', (build / 'loader.dis').read_text(), re.M)[1], 16)
b.cpu.hook_add(UC_HOOK_CODE, lambda cpu, pc, size, ctx: lead.append(cpu.reg_read(UC_ARM_REG_R0)),
               begin=entry, end=entry)
if len(sys.argv) > 4:
    b.send(':UBL:BOOT 0800D000')
else:
    frames = b.frame_count
    b.press('down')
    wait(b, lambda: b.frame_count > frames)
    (build / 'bios-upstream.png').write_bytes(b.picture())
    b.press('play')
frames = b.frame_count
wait(b, lambda: b.frame_count > frames, 15000)
assert b.registers[0xe000ed08] == 0x800d800
assert lead == [0x800d000], lead
print('manual V3 lead boot OK')

if len(sys.argv) > 4:
    raw = Path(sys.argv[4]).read_bytes()
    current = struct.unpack_from('<I', (build / 'loader.ubl').read_bytes(), 260)[0]
    assert len(raw) <= 40956 and struct.unpack_from('<II', raw, 256) == (0x55414201, current + 1)
    body = raw.ljust(40956, bytes([255]))
    candidate = body + struct.pack('<I', crc32(body))
    b.send(':SYST:LOAD')
    wait(b, lambda: len(b.ubl_trace) >= 8 and b.registers.get(0xe000ed08) == 0x8002000)
    for _ in range(350): b.advance(18000)
    nor = b.peripherals.nor1.image
    data = b.peripherals.nor.image
    nor[:0x190000] = bytes([0x5a])*0x190000
    nor[0x1a6000:0x200000] = bytes([0x33])*0x5a000
    before = bytes(nor[:0x190000] + nor[0x1a6000:0x200000])
    logs = bytes(data[0x67f000:0x697000])
    old = bytes(b.cpu.mem_read(0x8002000,40960))
    pages = writable_loader(b)
    print('starting A/B')
    b.send(':UBL:START')
    assert ask(b, ':SYST:ERR?').startswith('0,')
    assert nor[0x192000:0x19c000] == old
    for off in range(0,len(candidate),64):
        reply = ask(b, f':UBL:PUT? {off},{candidate[off:off+64].hex().upper()}')
        assert reply == str(off+64), (off,reply)
    assert nor[0x19c000:0x1a6000] == candidate
    assert ask(b, ':UBL:END?') == 'OK'
    wait(b, lambda: len(b.ubl_trace) >= 10 and b.registers.get(0xe000ed08) == 0x8002000, 12000)
    for _ in range(350): b.advance(18000)
    assert ask(b, ':UBL:INFO?') == f'1,{current+1},1,1'
    assert ask(b, ':UBL:CONFIRM?') == 'OK'
    assert bytes(b.cpu.mem_read(0x8002000,40960)) == candidate
    assert bytes(nor[:0x190000] + nor[0x1a6000:0x200000]) == before
    assert bytes(data[0x67f000:0x697000]) == logs
    assert nor[0x192000:0x19c000] == old
    print(f'SPI1 A/B V{current} -> V{current+1} confirmed, internal pages changed', len(pages), 'neighbors intact')
