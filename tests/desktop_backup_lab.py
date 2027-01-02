"""Run with Python and paths to hds272s/simulator, OpenHDS/desktop and a VE full build."""
import base64
import json
from pathlib import Path
import struct
import sys
import tempfile

simulator, desktop, build_path = sys.argv[1:]
sys.path[:0] = [simulator, desktop]
from lab_board import LabBoard
from test_ubl_upgrade import ask, wait
from scopelink.freehds import Wire
from scopelink.parsers import parse_head
from scopelink.update_protocols import backup, inspect

build = Path(build_path)
board = LabBoard(str(build / 'app.bin'))
crc = int.from_bytes((build / 'loader.ubl').read_bytes()[-4:], 'little')
board.cpu.mem_write(0x08001800, struct.pack('<II', crc, crc ^ 0xffffffff) + bytes([255])*2040)
wait(board, lambda: board.frame_count > 1, 30000)
for _ in range(300):
    board.advance(5500)


class LabTransport:
    freehds = True

    def _send(self, data):
        reply = ask(board, data.decode())
        self.data = base64.b64decode(reply[4:]) if reply.startswith('B64 ') else reply.encode()+bytes([10])

    def read(self, timeout, size):
        part, self.data = self.data[:64], self.data[64:]
        return part


wire = Wire(LabTransport())
assert 'BACKUP4' in wire.ask('SYST:CAP?')
parse_head(wire.head())
assert len(wire.block('DEB:WAV:SCR1?', 600)) == 600
assert inspect(build / 'app.bin')[0] == 'v4'
assert inspect(build / 'full.ubl')[0] == 'bios'
with tempfile.TemporaryDirectory() as root:
    for bank, size in enumerate((524288, 2097152, 8388608)):
        joined = backup(wire, root, bank, 37, 4097, False, print)
        parts = backup(wire, root, bank, 37, 4097, True, print)
        raw = (joined/'full.raw').read_bytes()
        rows = json.loads((parts/'layout.json').read_text())['partitions']
        assert len(raw) == 4097
        assert raw == b''.join((parts/(r['bank']+'-'+r['name']+'.bin')).read_bytes() for r in rows)
        assert wire.ask(f'SYST:BACK:READ? {bank},{size-1},2') == 'error'
        print('ARM backup OK', bank)
