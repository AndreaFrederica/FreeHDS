"""Run the linked Stage 1 RAM overlay, panel and UART return path. No USB peripheral model."""
import subprocess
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
    ep1_rx = 0

    def read(self, cpu, off, size, base):
        # The generic MMIO model echoes writes. EP_STRX is write-zero-to-clear,
        # so an EP setup write of 1 must not synthesize a pending OUT packet.
        if base + off == 0x40005c04:
            return self.ep1_rx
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


symbols = subprocess.check_output(['arm-none-eabi-nm', build / 'loader.elf'], text=True)
addr = {parts[2]: int(parts[0], 16) for line in symbols.splitlines() if len(parts := line.split()) == 3}
pc = addr['rd.constprop.0']
b.cpu.hook_add(UC_HOOK_CODE, copy, begin=pc, end=pc)
wait(b, lambda: b.frame_count > 0, 15000)
b.settle()
b.press('f4')
b.settle()
for attempt, good in enumerate((False, True, True)):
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
        if 'eject_busy' in addr:
            def flag(name):
                return b.cpu.mem_read(addr[name], 1)[0]
            assert not flag('drop_ejected')
            if attempt == 1:
                b.press('play')
                b.settle()
                assert flag('drop_active') and not flag('drop_ejected')
                b.cpu.mem_write(addr['disk_tx'], bytes([1]))
                b.press('right')
                b.settle()
                assert flag('eject_busy') and not flag('drop_ejected')
                (build / 'bios-usb-busy.png').write_bytes(b.picture())
                b.cpu.mem_write(addr['disk_tx'], bytes([0]))
                b.ep1_rx = 0x8000
                b.press('right')
                b.settle()
                assert flag('eject_busy') and not flag('drop_ejected')
                b.ep1_rx = 0
                b.press('right')
                b.settle()
                assert flag('drop_active') and flag('drop_ejected') and not flag('eject_busy')
                (build / 'bios-manual-eject.png').write_bytes(b.picture())
                print('Premature PLAY, busy guard and manual eject OK', flush=True)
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
