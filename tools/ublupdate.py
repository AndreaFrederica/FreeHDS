"""Validate a layout 4 image offline by default. --apply opts into USB updates."""
import argparse
from pathlib import Path
import struct
import sys
import time
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'boot'))
from package import check, profile_layout, verify


def validate(data, profile, loader):
    base, end = profile_layout(profile)
    if loader:
        check(len(data) == 40960 and zlib.crc32(data[:-4]) == struct.unpack_from('<I', data, 40956)[0], 'Loader CRC/size')
        version = verify(data[:-4], 0x8002000, 0x800bffc, 0x554c4400 + profile)
        check(0 < version <= 0x7fffffff, 'version')
        return version
    check(verify(data, base, end, 0x55415000 + profile) == base, 'APP link')
    return None


def verify_commit(data, record):
    magic, size, crc, inverse = struct.unpack('<4I', record)
    check(magic == 0x4f53434c and size == len(data) and crc == zlib.crc32(data)
          and (magic ^ size ^ crc ^ inverse) == 0xffffffff, 'APP commit or CRC mismatch')


def inspect(s, profile):
    name = s.idn().split(',')
    check(len(name) == 4 and name[:2] == ['FreeHDS', 'HDS272S'] and name[2] and 'loader' in name[3] and 'UBL' in name[3], 'not UBL')
    base, end = profile_layout(profile)
    layout = s.query(':LOAD:LAY?').split(',')
    check(len(layout) == 4 and (int(layout[0], 16), int(layout[1]), *layout[2:]) == (base, end-base, '4', '0'), 'layout')
    board, version, ready, trial = map(int, s.query(':UBL:INFO?').split(','))
    check(profile == board, 'target')
    return name[2], version, ready, trial


def transfer(s, data, profile, loader):
    version = validate(data, profile, loader)
    serial, current, ready, trial = inspect(s, profile)
    check(not trial, 'unconfirmed Loader')
    if loader:
        check(ready == 1 and version > current, 'storage unavailable or Loader not newer')
        s.write(':UBL:START')
        prefix = ':UBL'
    else:
        s.write(f':LOAD:BEG {len(data)},{zlib.crc32(data):08X}')
        prefix = ':LOAD'
    check(s.query(':SYST:ERR?').startswith('0,'), 'start refused')
    for off in range(0, len(data), 64):
        chunk = data[off:off+64]
        raw = chunk.hex().upper()
        line = f':UBL:PUT? {off},{raw}' if loader else f':LOAD:DATA? {off},{raw},{zlib.crc32(chunk):08X}'
        for attempt in range(3):
            try:
                got = int(s.query(line))
            except TimeoutError:
                continue
            if got == off + len(chunk):
                break
            check(got == off, 'unexpected offset')
        else:
            raise TimeoutError(f'no progress at {off}')
    check(s.query_raw(prefix + ':END?', timeout_ms=10000).strip() == b'OK', 'commit failed')
    if not loader:
        s.write(':LOAD:RUN')
    return serial, version


def accept(s, profile, identity):
    check(inspect(s, profile) == (*identity, 1, 1), 'unexpected unit, version or trial state')
    check(s.query(':UBL:CONFIRM?') == 'OK', 'confirmation failed')
    check(inspect(s, profile) == (*identity, 1, 0), 'trial still active')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('profile', choices=['ve', 'vg', 'at'])
    p.add_argument('image', type=Path)
    p.add_argument('--apply', action='store_true')
    args = p.parse_args()
    profile = ('ve', 'vg', 'at').index(args.profile) + 1
    data = args.image.read_bytes()
    loader = args.image.suffix == '.ubl'
    version = validate(data, profile, loader)
    if not loader:
        verify_commit(data, args.image.with_suffix('.commit').read_bytes())
    print(args.profile, 'Loader v' + str(version) if loader else 'APP', len(data), f'CRC32={zlib.crc32(data[:-4] if loader else data):08X}')
    if not args.apply:
        return
    import oscupdate
    s = oscupdate.into_loader()
    try:
        identity = transfer(s, data, profile, loader)
    finally:
        s.close()
    if loader:
        time.sleep(1.5)
        s = oscupdate.connect()
        try:
            accept(s, profile, identity)
            print('Loader confirmed. Remains in recovery until RUN or power cycle.')
        finally:
            s.close()


if __name__ == '__main__':
    main()
