"""Boot the post-eject INSTALL journal on the ARM simulator, then exercise local confirmation."""
import re
import sys
from pathlib import Path
from struct import pack, unpack_from
from zlib import crc32

sys.path.insert(0, sys.argv[1])
from machine import Machine
from ubl_lab import install
from test_ubl_upgrade import ask, wait, writable_loader, slot


class Panel(Machine):
    def read(self, cpu, off, size, base):
        if base + off == 0xe0001004:
            self.cycles += 100000
        return super().read(cpu, off, size, base)

    def settle(self, duration=500):
        until = self.ticks + duration
        wait(self, lambda: self.ticks >= until, 15000)


old, new = map(Path, sys.argv[2:4])
for action in ('play', 'back', 'timeout'):
    b = Panel('freehds', old / 'app.bin', bytes([255])*0x800000, bytes([255])*0x200000)
    install(b, old)
    pages = writable_loader(b)
    b.cpu.mem_protect(0x08001000, 4096, 7)
    b.cpu.mem_write(0x08001800, bytes([255])*2048)
    nor = b.peripherals.nor1.image
    a, d = [(p / 'full.ubl').read_bytes() for p in (old, new)]
    nor[0x192000:0x1a6000] = a[:40960] + d[:40960]
    nor[0x1a6000:0x1a8100] = a[40960:-256]
    nor[0x1a9000:0x1ab100] = d[40960:-256]
    journal = pack('<11I', 0x324c4255, 1, 3, 1, 1, 0x19c000, 40960, crc32(d[:40956]),
                   0x192000, 40960, crc32(a[:40956]))
    nor[0x190000:0x190034] = journal + pack('<II', crc32(journal), 0x54494d43)
    wait(b, lambda: b.frame_count > 0, 25000)
    b.settle()
    version = unpack_from('<I', d, 260)[0]
    print(action, 'trial', ask(b, ':UBL:INFO?'), len(pages), flush=True)
    assert slot(b) == d[:40960] and ask(b, ':UBL:INFO?') == f'1,{version},1,1'
    (new / 'bios-trial.png').write_bytes(b.picture())
    if action == 'timeout':
        # Advance only board_millis, keeping the real timeout branch and Stage 0 restore.
        addr = int(re.search(r'[.]bss[.]millis +0x([0-9a-f]+)', (new / 'loader.map').read_text())[1], 16)
        ms = unpack_from('<I', b.cpu.mem_read(addr, 4))[0]
        b.cpu.mem_write(addr, pack('<I', ms + 61000))
    else:
        b.press(action)
    if action != 'play':
        wait(b, lambda: len([x for x in b.ubl_trace if x[0] == 'stage0']) == 2, 10000)
        wait(b, lambda: b.registers.get(0xe000ed08) == 0x8002000 and slot(b) == a[:40960], 25000)
    b.settle(1800)
    expected = d if action == 'play' else a
    assert slot(b) == expected[:40960]
    assert ask(b, ':UBL:INFO?') == f"1,{unpack_from('<I', expected, 260)[0]},1,0"
    if unpack_from('<I', expected, 260)[0] >= 47:
        check = crc32(expected[:40956])
        assert b.cpu.mem_read(0x08001800, 16) == pack('<II', check, ~check & 0xffffffff) + bytes([255])*8
    print(action, 'OK', flush=True)
