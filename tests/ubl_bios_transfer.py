"""Transport integration with local binaries. Requires the test_ubl_transport_ab executable."""
from pathlib import Path
import subprocess
import sys
from test_ubl_host import Pipe, host

exe, build, backup, *upstream = map(Path, sys.argv[1:])
app = (build / 'app.bin').read_bytes()
host.verify_commit(app, (build / 'app.commit').read_bytes())
mcu = (backup / 'gd32f303-flash-a.bin').read_bytes()
stock, tail = host.stock_image(mcu, backup)
assert host.stock_image(stock, backup) == (stock, tail)
try:
    host.stock_image(stock[:-1], backup)
except ValueError:
    pass
else:
    raise AssertionError('short APP accepted')

for name, data in [('FREEHDS_V4', app), ('OWON864', stock)] + [
        ('UPSTREAM_V3', host.upstream_image(path.read_bytes())) for path in upstream]:
    with subprocess.Popen([str(exe.resolve())], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as proc:
        s = Pipe(proc)
        # The transport fixture has a synthetic unit record. ARM tests use the actual backup.
        host.transfer(s, data, 1, False, 0x1234abcd if name == 'OWON864' else None)
        assert s.query(':UBL:BIOS?') == 'HDS272S,VE,SPI1-AB,' + name
        assert s.query('valid') == 'yes'
        proc.stdin.close()
        assert proc.wait(timeout=5) == 0
        print(name, len(data), 'OK')
