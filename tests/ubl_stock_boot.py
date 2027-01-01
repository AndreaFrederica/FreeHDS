"""Exercise a local V8.6.4 backup in the HDS272S simulator. No probe or USB access."""
from pathlib import Path
import sys
from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_READ
from unicorn.arm_const import UC_ARM_REG_PC

sys.path.insert(0, str(Path(sys.argv[1]).resolve()))
from boot import Board, SpiNor

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'boot'))
from stock_audit import check

root = Path(sys.argv[2])
mcu, data, gate = [(root / (name + '.bin')).read_bytes() for name in ('gd32f303-flash-a', 'dataflash', 'fpgaflash')]
check(mcu, gate)
for seed in (0, 0xa5):
    board = Board(mcu[0xc800:], SpiNor(data, bytes.fromhex('c84017')), SpiNor(gate, bytes.fromhex('c84015')),
                  'fpga-poll', False, True)
    board.cpu.mem_write(0x20000000, bytes([seed]) * 65536)
    seen = []

    def reject(cpu, *args):
        raise AssertionError(f'BL access or option write path at {cpu.reg_read(UC_ARM_REG_PC):08X}')

    def mark(cpu, address, size, user):
        seen.append(address)

    for hook in (UC_HOOK_CODE, UC_HOOK_MEM_READ):
        board.cpu.hook_add(hook, reject, begin=0x8000000, end=0x800c7ff)
    board.cpu.hook_add(UC_HOOK_CODE, reject, begin=0x803afe0, end=0x803afe0)
    points = [0x801f168, 0x803a1bc, 0x803afcc, 0x803c094]
    for pc in points:
        board.cpu.hook_add(UC_HOOK_CODE, mark, begin=pc, end=pc)
    board.run(5000000)
    assert seen == points and board.reached_checkpoint
    print(f'SRAM={seed:02X} FPGA poll pc={board.cpu.reg_read(UC_ARM_REG_PC):08X} no BL access or option routine')
