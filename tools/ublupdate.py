"""Validate a layout 4 image offline by default. --apply opts into USB updates."""
import argparse
import hashlib
from pathlib import Path
import struct
import sys
import time
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'boot'))
import stock_audit
from package import check, profile_layout, verify


AB_TAG = 0x55414201
BRIDGE = 0x33425255


def upstream_image(data):
    """Prefix a return page. The entire upstream app.bin stays byte-for-byte at 0800D000."""
    check(2048 + 266 <= len(data) <= 0x5f800, 'upstream V3 length')
    check(struct.unpack_from('<III', data, 16) == (0x4f534c50, 1, 0x0800d800), 'V3 lead')
    check(data[:8] == data[2048:2056] and data[0x7f0:0x7f4] == bytes([255])*4, 'V3 vectors or stage tag')
    check(verify(data[2048:], 0x0800d800, 0x0806c800, 0x4f534154) == 0x0800d800, 'V3 link')
    page = bytearray([255])*2048
    struct.pack_into('<II', page, 0, 0x2000fff0, 0x0800c909)
    # ldr r0,[pc,#4]; ldr r0,[r0]; bx r0; nop; .word Stage0+4
    struct.pack_into('<5I', page, 256, BRIDGE, 0x0800d800, 0x68004801, 0xbf004700, 0x08000004)
    return bytes(page) + data


def ab_only(data):
    return len(data) >= 264 and struct.unpack_from('<I', data, 256)[0] in (AB_TAG, BRIDGE)


def validate(data, profile, loader):
    base, end = profile_layout(profile)
    ab = ab_only(data)
    check(not ab or profile == 1, 'SPI1 A/B requires VE')
    if loader:
        check(len(data) == 40960 and zlib.crc32(data[:-4]) == struct.unpack_from('<I', data, 40956)[0], 'Loader CRC/size')
        version = verify(data[:-4], 0x8002000, 0x800bffc, AB_TAG if ab else 0x554c4400 + profile)
        check(0 < version <= 0x7fffffff, 'version')
        return version
    if ab:
        check(data == upstream_image(data[2048:]), 'V3 return page')
        return None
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


def check_stock(data):
    check(len(data) == 460800 and hashlib.sha256(data).hexdigest() == stock_audit.APP_SHA and
          struct.unpack_from('<II', data) == (0x2000ffd8, 0x0800c945), 'unknown OWON APP')


def stock_image(data, backup):
    mcu = (backup / 'gd32f303-flash-a.bin').read_bytes()
    token = stock_audit.check(mcu, (backup / 'fpgaflash.bin').read_bytes())
    app = mcu[0xc800:0x7d000]
    check(data == mcu or data == app, 'image differs from audited backup')
    check_stock(app)
    return app, struct.unpack_from('<I', token, 8)[0]


def transfer(s, data, profile, loader, stock_crc=None):
    if stock_crc is None:
        version = validate(data, profile, loader)
    else:
        check(profile == 1 and not loader and 0 <= stock_crc <= 0xffffffff, 'OWON requires VE')
        check_stock(data)
        version = None
    serial, current, ready, trial = inspect(s, profile)
    check(not trial, 'unconfirmed Loader')
    if loader or ab_only(data):
        check(('SPI1-AB' in s.idn()) == ab_only(data), 'incompatible Stage 0 storage layout')
    if stock_crc is not None:
        check(current >= 32 and 'SPI1-AB' in s.idn(), 'requires SPI1-AB BIOS V32 or later')
        check(s.query_raw(f':UBL:OWON? {stock_crc:08X}', timeout_ms=12000).strip() == b'OK',
              'OWON preflight refused, check unit records and FPGA')
        prefix = ':LOAD'
    elif loader:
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
    if stock_crc is not None:
        check(s.query_raw(':UBL:BIOS?', timeout_ms=12000).strip() == b'HDS272S,VE,SPI1-AB,OWON864',
              'OWON readback failed')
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
    formats = p.add_mutually_exclusive_group()
    formats.add_argument('--owon-backup', type=Path, help='same-unit V8.6.4 MCU and FPGA backup directory')
    formats.add_argument('--upstream', action='store_true', help='VE SPI1-AB only: wrap an upstream V3 app.bin')
    p.add_argument('--apply', action='store_true')
    args = p.parse_args()
    profile = ('ve', 'vg', 'at').index(args.profile) + 1
    check(args.image.suffix.lower() != '.upp', 'OWON .upp packages are unsupported')
    stock_crc = None
    data = args.image.read_bytes()
    loader = args.image.suffix == '.ubl'
    if args.upstream:
        check(profile == 1 and not loader, 'V3 requires VE SPI1-AB')
        data = upstream_image(data)
        print('Upstream V3 via SPI1-AB, vectors 0800D800')
    if args.owon_backup:
        check(profile == 1 and not loader, 'OWON requires VE SPI1-AB')
        data, stock_crc = stock_image(data, args.owon_backup)
        version = None
        print('OWON V8.6.4 APP only. Live platform check required before writing.')
    else:
        version = validate(data, profile, loader)
    if not loader and not args.upstream and stock_crc is None:
        verify_commit(data, args.image.with_suffix('.commit').read_bytes())
    print(args.profile, 'Loader v' + str(version) if loader else 'APP', len(data), f'CRC32={zlib.crc32(data[:-4] if loader else data):08X}')
    if not args.apply:
        return
    import oscupdate
    s = oscupdate.into_loader()
    try:
        identity = transfer(s, data, profile, loader, stock_crc)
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
