"""Run the linked Stage 1 RAM overlay, panel and UART return path. No USB peripheral model."""
import re
import sys
from pathlib import Path
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_PC, UC_ARM_REG_LR

sys.path.insert(0, sys.argv[1])
from machine import Machine
from ubl_lab import install
from test_ubl_upgrade import ask, wait

build = Path(sys.argv[2])
rom = (build / 'loader.disk').read_bytes()
disk = Path(sys.argv[3]).read_bytes()


class Panel(Machine):
    def read(self, cpu, off, size, base):
        if base + off == 0xe0001004:
            self.cycles += 100000
        return super().read(cpu, off, size, base)

    def settle(self, duration=500):
        target = self.ticks + duration
        wait(self, lambda: self.ticks >= target, 15000)


b = Panel('freehds', build / 'app.bin', disk, bytes([255]) * 0x200000)
install(b, build)
b.peripherals.key_code = b.keys['f1']
# Accelerate only SPI0 reads. The CRC check and RAM-resident allocator execute on the ARM CPU.
def copy(cpu, pc, size, ctx):
    a, dst, n = [cpu.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2)]
    assert a + n <= len(disk) and 0x20000000 <= dst < dst+n <= 0x20010000
    cpu.mem_write(dst, disk[a:a+n])
    cpu.reg_write(UC_ARM_REG_R0, 1)
    cpu.reg_write(UC_ARM_REG_PC, cpu.reg_read(UC_ARM_REG_LR))


pc = int(re.search(r'^([0-9a-f]+) <rd[.]constprop[.]0>:', (build / 'loader.dis').read_text(), re.M)[1], 16)
b.cpu.hook_add(UC_HOOK_CODE, copy, begin=pc, end=pc)
wait(b, lambda: b.frame_count > 0, 15000)
b.settle()
b.press('f4')
b.settle()
for good in (False, True, True):
    port = b.peripherals.nor1.image
    port[0x1a6000:0x1a6000+len(rom)] = rom
    if not good:
        port[0x1a6001] ^= 1
    b.press('right')
    b.settle(2400)
    print('overlay', good, hex(b.pc), b.frame_count, flush=True)
    if good:
        wait(b, lambda: b.cpu.mem_read(0x20000000, len(rom)) == rom, 25000)
        b.settle(1900)
        (build / 'bios-disk.png').write_bytes(b.picture())
        b.press('back')
        b.settle(800)
    assert ask(b, ':UBL:BIOS?').endswith('FREEHDS_V4')
    assert b.cpu.mem_read(0x20000000, len(rom)) != rom
    assert bytes(b.peripherals.nor.image[:len(disk)]) == disk
    print('UART restored', flush=True)
b.press('f1')
b.settle()
b.press('play')
wait(b, lambda: b.registers.get(0xe000ed08) == 0x800c800, 12000)
print('BIOS return and APP launch OK')
