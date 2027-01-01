"""Offline integration using locally supplied OWON and OpenHDS release files."""
from pathlib import Path
import subprocess
import sys
from test_ubl_host import Pipe, host

exe, backup, *files = map(Path, sys.argv[1:])
seen = set()
for path in files:
    raw = path.read_bytes()
    name, app, _ = host.upp_image(raw, backup)
    seen.add(name)
    for damaged in (raw[:199], raw[:-1], raw[:-1] + bytes([raw[-1] ^ 1]), raw + bytes(1)):
        try:
            host.unpack_upp(damaged)
        except ValueError:
            pass
        else:
            raise AssertionError('damaged package accepted')
    with subprocess.Popen([str(exe.resolve()), 'upp'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as p:
        try:
            s = Pipe(p)
            for args in ('1234ABCD,00000000', '1234ABCD,5B79D004', 'FFFFFFFF,08BEBF02', '1234ABCD'):
                assert s.query(':UBL:UPP? ' + args) == 'REFUSED'
            host.transfer(s, app, 1, False, 0x1234abcd, name)
            assert s.query('reboot') == 'ok'
            assert s.query('valid') == 'yes'
            assert bytes.fromhex(s.query('apphex')) == app
            assert s.query(':UBL:BIOS?') == 'HDS272S,VE,SPI1-AB,' + name
            # Admission alone must leave the previous commit intact. A first
            # page from the old APP has the wrong stack pointer for V8.8.2.
            assert s.query(':UBL:UPP? 1234ABCD,08BEBF02') == 'OK'
            old = (backup / 'gd32f303-flash-a.bin').read_bytes()[0xc800:0xd000]
            for off in range(0, len(old), 64):
                s.write(f':LOAD:DATA {off},{old[off:off+64].hex()}')
            assert s.query('valid') == 'yes'
            assert bytes.fromhex(s.query('apphex')) == app
            assert s.query(':UBL:BIOS?').endswith(',' + name)
            print(name, path.name, 'transfer and reboot OK')
        finally:
            p.stdin.close()
assert seen == {'OWON882', 'OPENHDS30469525'}
