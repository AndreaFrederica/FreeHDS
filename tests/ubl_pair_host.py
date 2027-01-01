"""Run with the BIOS_PAIR build of tests/ubl_disk.c and a newer full.ubl."""
from pathlib import Path
from subprocess import Popen, PIPE
from struct import pack_into
import sys
from zlib import crc32
from test_ubl_host import host, Pipe

package = Path(sys.argv[2]).read_bytes()
for offset in (0, 264, host.CORE, host.CORE + host.DISK + 4, len(package) - 1):
    bad = bytearray(package)
    bad[offset] ^= 1
    if offset < len(bad) - 4:
        pack_into('<I', bad, len(bad) - 4, crc32(bad[:-4]))
    try:
        host.validate(bad, 1, True)
    except ValueError:
        continue
    raise AssertionError(offset)
with Popen([sys.argv[1], 'pipe'], stdin=PIPE, stdout=PIPE, text=True) as proc:
    client = Pipe(proc)
    try:
        identity = host.transfer(client, package, 1, True)
        assert client.lost and client.query('reboot') == 'ok'
        host.accept(client, 1, identity)
        assert client.query('reboot') == 'ok'
        assert host.inspect(client, 1) == (*identity, 1, 0)
        print('Paired SCPI transfer, retry, confirmation and restart OK')
    finally:
        proc.stdin.close()
    assert proc.wait() == 0
