"""PyUSB-free integration of the Python client and real C SCPI implementation."""
from pathlib import Path
from struct import pack, pack_into
import subprocess
import sys
from zlib import crc32

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import ublupdate as host


class Pipe:
    def __init__(self, proc):
        self.proc = proc
        self.lost = False

    def query(self, line):
        print(line, file=self.proc.stdin, flush=True)
        response = self.proc.stdout.readline().strip()
        assert response, line
        if line.startswith(':UBL:PUT?') and not self.lost:
            self.lost = True
            raise TimeoutError
        return response

    def idn(self):
        return self.query('*IDN?')

    def write(self, line):
        assert self.query(line) == '-'

    def query_raw(self, line, timeout_ms):
        return self.query(line).encode()


def test_ab(s):
    assert s.query(':UBL:BIOS?').endswith(',INVALID')
    native = bytearray(2048)
    pack_into('<II', native, 0, 0x2000fff0, 0x0800c92d)
    pack_into('<II', native, 256, 0x55415001, 0x0800c800)
    s.write(f':LOAD:BEG 2048,{crc32(native):08X}')
    for off in range(0, len(native), 64):
        s.write(f':LOAD:DATA {off},{native[off:off+64].hex()}')
    assert s.query(':LOAD:END?') == 'OK'
    assert s.query(':UBL:OWON? 1234ABCE') == 'REFUSED'
    assert s.query(':UBL:OWON? 1234ABCD') == 'OK'
    page = bytearray(2048)
    for off in range(0, len(page), 64):
        s.write(f':LOAD:DATA {off},{page[off:off+64].hex()}')
    assert not s.query(':SYST:ERR?').startswith('0,')
    assert s.query(':UBL:BIOS?').endswith(',FREEHDS_V4')
    assert s.query(':UBL:OWON? 1234ABCD') == 'OK'
    pack_into('<II', page, 0, 0x2000ffd8, 0x0800c945)
    for off in range(0, len(page), 64):
        s.write(f':LOAD:DATA {off},{page[off:off+64].hex()}')
    assert s.query('valid') == 'no'
    assert s.query(':LOAD:END?') != 'OK'
    assert not s.query(':SYST:ERR?').startswith('0,')
    assert s.query(':UBL:OWON? 1234ABCD') == 'OK'
    for off in range(0, 460800, 64):
        s.write(f':LOAD:DATA {off},{page[:64].hex()}')
    assert s.query(':LOAD:END?') != 'OK'
    assert not s.query(':SYST:ERR?').startswith('0,')
    assert s.query('valid') == 'no'
    app = bytearray([255])*5000
    for offset in (0, 2048):
        pack_into('<II', app, offset, 0x2000fff0, 0x0800d925)
    pack_into('<III', app, 16, 0x4f534c50, 1, 0x0800d800)
    pack_into('<II', app, 2304, 0x4f534154, 0x0800d800)
    for i in (0, 4, 16, 20, 24, 2032, 2048, 2052, 2304, 2308):
        broken = app.copy()
        broken[i] ^= 1
        try:
            host.upstream_image(broken)
        except ValueError:
            continue
        raise AssertionError(i)
    wrapped = host.upstream_image(app)
    assert wrapped[2048:] == app
    host.transfer(s, wrapped, 1, False)
    assert s.query('valid') == 'yes'
    assert s.query(':UBL:BIOS?').endswith(',UPSTREAM_V3')
    assert s.query(':UBL:BOOT?') == '0800D800,0800D000'
    print('upstream V3 wrap and transfer passed')


def test(s, profile):
    app = bytearray(4130)
    base, _ = host.profile_layout(profile)
    pack_into('<II', app, 0, 0x2000fff0, base+301)
    pack_into('<II', app, 256, 0x55415000+profile, base)
    data = bytearray(40960)
    pack_into('<II', data, 0, 0x2000fff0, 0x800212d)
    pack_into('<II', data, 256, 0x554c4400+profile, 29)
    pack_into('<I', data, 40956, crc32(data[:-4]))
    magic = 0x4f53434c
    record = pack('<4I', magic, len(app), crc32(app), 0xffffffff ^ magic ^ len(app) ^ crc32(app))
    host.verify_commit(app, record)
    for fn, args in [(host.verify_commit, (app[:-1] + b'X', record)),
                     (host.validate, (data, profile % 3 + 1, True)),
                     (host.validate, (app, profile % 3 + 1, False)),
                     (host.validate, (bytes([1]) + data[1:], profile, True))]:
        try:
            fn(*args)
        except ValueError:
            continue
        raise AssertionError('damaged or wrong-profile package accepted')
    assert s.query('valid') == 'no'
    identity = host.transfer(s, data, profile, True)
    assert s.query('reboot') == 'ok'
    assert host.inspect(s, profile)[-1] == 1
    s.query('reboot')
    assert host.inspect(s, profile)[1:] == (28, 1, 0)
    host.transfer(s, data, profile, True)
    s.query('reboot')
    host.accept(s, profile, identity)
    s.query('reboot')
    assert host.inspect(s, profile)[1:] == (29, 1, 0)
    host.transfer(s, app, profile, False)
    assert s.query('valid') == 'yes'
    for bad in (True, False):
        s.write(f':LOAD:BEG {len(app)},1234')
        part = bytearray(app)
        if bad:
            part[256] ^= 1
        for off in range(0, 2048, 64):
            s.write(f':LOAD:DATA {off},{part[off:off+64].hex()}')
        assert s.query('valid') == ('yes' if bad else 'no')
    print('profile', profile, 'retransmit, trial rollback, confirmation, interrupted APP and wrong tag passed')


if __name__ == '__main__':
    with subprocess.Popen([sys.argv[1]], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as proc:
        if sys.argv[2] == 'ab':
            test_ab(Pipe(proc))
        else:
            test(Pipe(proc), int(sys.argv[2]))
        proc.stdin.close()
        assert proc.wait(timeout=5) == 0
