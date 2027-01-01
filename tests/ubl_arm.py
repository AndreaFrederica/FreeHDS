"""Run actual UBL images through the APP branch or up to usb_init with mock MMIO."""
from pathlib import Path
import re
from struct import pack, unpack_from
import sys
from unicorn import UC_MEM_WRITE, Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_LR, UC_ARM_REG_PRIMASK
from unicorn.arm_const import UC_ARM_REG_SP, UC_ARM_REG_PC, UC_CPU_ARM_CORTEX_M4


def run(folder, fault, expected, backup=None):
    profile = ('ve', 'vg', 'at').index(folder.name.split('-')[-1])
    flash = 0x8000000
    base = flash + (0xd000 if profile else 0xc800)
    u = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    u.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M4)
    for address, size in [(flash, 1 << 20), (0x20000000, 65536), (0x1ffff000, 4096),
                          (0x40000000, 0x40000), (0xe0000000, 0x50000)]:
        u.mem_map(address, size)
    u.mem_write(flash, b'\xff' * (1 << 20))

    def rd(a):
        return unpack_from('<I', u.mem_read(a, 4))[0]

    def wr(a, v):
        u.mem_write(a, pack('<I', v))

    for offset, name in [(0, 'stage0.bin'), (0x2000, 'loader.ubl'), (0xc000, 'app.commit'), (base-flash, 'app.bin')]:
        u.mem_write(flash + offset, (folder / name).read_bytes())
    if backup:
        sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'boot'))
        import stock_audit
        mcu = (backup / 'gd32f303-flash-a.bin').read_bytes()
        gate = (backup / 'fpgaflash.bin').read_bytes()
        u.mem_write(flash + 0xc000, stock_audit.check(mcu, gate))
        u.mem_write(base, mcu[0xc800:])
        if fault == 'cal':
            wr(flash + 0x7d900, rd(flash + 0x7d900) ^ 1)
        if fault == 'golden':
            gate = gate[:0xd0000] + gate[:0xc0000] + gate[0x190000:]
        dis = (folder / 'loader.dis').read_text()

        def spi1(cpu, addr, size, symbol):
            if symbol == 'read_bytes':
                off, dest, count = [cpu.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2)]
                assert off + count <= len(gate)
                cpu.mem_write(dest, gate[off:off+count])
            else:
                cpu.reg_write(UC_ARM_REG_R0, 0xc84015 if symbol == 'jedec' else 0)
            cpu.reg_write(UC_ARM_REG_PC, cpu.reg_read(UC_ARM_REG_LR))

        for sym in ('read_bytes', 'jedec', 'status_reg'):
            addr = int(re.search(r'^(\w+) <' + sym + '>:', dis, re.M)[1], 16)
            u.hook_add(UC_HOOK_CODE, spi1, sym, begin=addr, end=addr)
    wr(0xe0042000, 0 if fault == 'mcu' else (0x414, 0x430, 0x70050344)[profile])
    wr(0x1ffff7e0, 1024 if profile else 512)
    if fault in ('loader', 'app', 'commit'):
        a = {'loader': flash + 0x2400, 'app': base + 0x400, 'commit': flash + 0xc000}[fault]
        wr(a, rd(a) ^ 1)
    if fault == 'mail':
        wr(0x2000fff0, 0x4c4f4144)
        wr(0x2000fff4, 0xb3b0bebb)
    m = (folder / 'loader.map').read_text()
    usb = int(re.search(r'0x(\w+)\s+usb_init\n', m)[1], 16)
    ticks = int(re.search(r'\.bss.millis\s+0x(\w+)', m)[1], 16)
    spi = bytearray()
    ident = bytes.fromhex('ffffff' if fault == 'missing' else '123456' if fault == 'id' else 'c84017')
    result = []
    writes = []

    def bus(cpu, access, a, size, v, ctx):
        if access == UC_MEM_WRITE:
            if a == 0x40010814 and v == 16:
                spi.clear()
            if a == 0x4001300c:
                spi.append(v & 255)
            if a in (0x40010810, 0x40003000):
                writes.append((a, v))
            return
        if a == 0x4001300c and len(spi) > 1:
            reply = 0xff
            if spi[0] == 5 and fault != 'missing':
                reply = 0
            if spi[0] == 0x9f:
                reply = ident[len(spi) - 2]
            wr(a, reply)
        if a == 0x40021004 and (rd(a) & 3) == 2:
            wr(a, rd(a) | 8)
        if a == 0x40021000:
            wr(a, rd(a) | 0x2020000)
        if a == 0x40021024:
            wr(a, rd(a) | 2)
        if a == 0x40007004:
            wr(a, 0x30000)
        if a == ticks:
            wr(a, rd(a) + 1)

    wr(0x40013008, 3)
    u.hook_add(UC_HOOK_MEM_WRITE | UC_HOOK_MEM_READ, bus, begin=0x40000000, end=0x4003ffff)
    u.hook_add(UC_HOOK_MEM_READ, bus, begin=ticks, end=ticks)

    def hit(cpu, addr, size, label):
        result.append(label)
        if label != 'loader':
            cpu.emu_stop()

    for pc, label in [(rd(flash+0x2004), 'loader'), (rd(base+4), 'app'), (usb, 'usb')]:
        u.hook_add(UC_HOOK_CODE, hit, label, begin=pc & ~1, end=pc & ~1)
    u.reg_write(UC_ARM_REG_SP, rd(flash))
    u.emu_start(rd(flash+4), 0, count=90000000 if backup else 30000000 if expected else 2200000)
    print(folder.name, fault, result, hex(u.reg_read(UC_ARM_REG_PC)))
    assert (0x40010810, 2) in writes
    assert result == (['loader', expected] if expected else [])
    if expected:
        assert (0x40003000, 0xcccc) in writes
    if expected == 'app':
        assert u.reg_read(UC_ARM_REG_SP) == rd(base)
        if backup:
            assert u.reg_read(UC_ARM_REG_PRIMASK) == 0 and rd(0xe000ed08) == base


if __name__ == '__main__':
    if sys.argv[1:2] == ['--stock']:
        for issue, target in [('stock', 'app'), ('cal', 'usb'), ('golden', 'usb')]:
            run(Path(sys.argv[2]), issue, target, Path(sys.argv[3]))
        sys.exit(0)
    for arg in sys.argv[1:]:
        for issue, target in [('clean', 'app'), ('app', 'usb'), ('commit', 'usb'), ('mail', 'usb'),
                              ('missing', 'usb'), ('id', 'usb'), ('mcu', None), ('loader', None)]:
            run(Path(arg), issue, target)
