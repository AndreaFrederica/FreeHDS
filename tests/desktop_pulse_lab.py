"""Exercise desktop pulse readback on a full ARM image in the HDS272S lab."""
import struct
import sys
from pathlib import Path

simulator, desktop, directory = sys.argv[1:]
sys.path[:0] = [simulator, desktop]
from lab_board import LabBoard
from test_ubl_upgrade import ask, wait
from scopelink.link import Link

build = Path(directory)
board = LabBoard(str(build / 'app.bin'))
crc = int.from_bytes((build / 'loader.ubl').read_bytes()[-4:], 'little')
board.cpu.mem_write(0x08001800, struct.pack('<II', crc, crc ^ 0xffffffff) + bytes([255])*2040)
wait(board, lambda: board.frame_count > 1, 30000)
for _ in range(300):
    board.advance(5500)


class Transport:
    freehds = True
    data = b''

    def write(self, command):
        self._send(command.data)

    def _send(self, data):
        if b'?' in data:
            self.data = ask(board, data.decode()).encode() + bytes([10])
        else:
            board.send(data.decode())
            wait(board, lambda: not board.rx)

    def read(self, timeout, size=64):
        part, self.data = self.data[:size], self.data[size:]
        return part

    def drain(self, quiet, limit):
        return b''

    def close(self):
        pass


link = Link(Transport())
try:
    ident = link.connect().result(20)
    print(ident)
    assert ident.pulse_edges
    assert link.query(':CHANnel').result(10) == 'OFF'
    for key, value in [('FUNCtion', 'PULSe'), ('FUNCtion:FREQuency', 100000), ('FUNCtion:DTYCycle', 50),
                       ('FUNCtion:RISing', 200e-9), ('FUNCtion:FALing', 400e-9)]:
        print(key, link.set(':'+key, value, confirmed=True).result(20))
    for key, points in [('RISing', 205), ('FALing', 410)]:
        got = float(link.query(':FUNCtion:'+key).result(10))
        assert abs(got - points * .8 / 8192 / 100000) < 1e-14, got
    assert link.query(':CHANnel').result(10) == 'OFF'
    print('ARM pulse timing OK')
finally:
    link.close()
