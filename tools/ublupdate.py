"""Validate a UBL image or a supported HDS272S V8 UpgradePack offline by default. --apply opts into USB updates."""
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
CORE = 40960
DISK = 8448
PAIRED = CORE + DISK + 256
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
        paired = len(data) == PAIRED
        if paired:
            footer = data[CORE + DISK:]
            version = struct.unpack_from('<I', data, 260)[0]
            check(ab and version >= 42 and footer[:-4] == struct.pack('<4I', 0x324b5344, version, CORE, DISK) + bytes(236),
                  'invalid paired BIOS footer')
            check(zlib.crc32(data[:-4]) == struct.unpack_from('<I', footer, 252)[0], 'package CRC')
            check(zlib.crc32(data[CORE:CORE + DISK]) == struct.unpack_from('<I', data, 264)[0], 'disk CRC')
            data = data[:CORE]
        check(len(data) == 40960 and zlib.crc32(data[:-4]) == struct.unpack_from('<I', data, 40956)[0], 'Loader CRC/size')
        version = verify(data[:-4], 0x8002000, 0x800bffc, AB_TAG if ab else 0x554c4400 + profile)
        check(0 < version <= 0x7fffffff, 'version')
        check(not ab or version < 42 or paired, 'use full.ubl for paired BIOS updates')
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


# Exact V8 release files. The HDS272 V8 download is the documented source for
# both HDS272S-on-V8 packages. Never generalize this alias to another model.
PACKAGES = {
    'ade5db86e6a7e8ef61093101ddae6867dfcff60acf0e152e2a45097c97b42270': ('HDS272_1', 'OWON882'),
    'a766b6cb3d893148cdff238f23ad8786fa746f0a915aded5ebaab21b216d4c30': ('HDS272S_1', 'OWON882'),
    '59811a73b2322265733af28a19a06b511c516315f7880de5c985735e82d1bdec': ('HDS272S_1', 'OPENHDS30469525'),
}
APPS = {
    'OWON864': stock_audit.APP_SHA,
    'OWON882': '5861be6f6e834fa354b305c52e5a8e9b91beb511a1c9b3e8caa6cd869151e254',
    'OPENHDS30469525': 'c61f318f1cc391ae5ba49408e0f06c1fcc72c7a84344b3dc8f5449dd1a0422be',
}


def unpack_upp(raw):
    check(200 < len(raw) <= 200 + 460800 + 0xc0000, 'UPP length')
    key = bytes.fromhex('949490a191899192')
    b = bytes((v - key[i % 8]) & 255 for i, v in enumerate(raw))
    check(b[20:32] == b'UpgradePack' + bytes(1), 'UPP magic')
    check(zlib.crc32(b[4:]) == struct.unpack_from('<I', b)[0], 'UPP CRC')
    parts = {}
    end = 200
    for slot in range(8):
        entry = struct.unpack_from('<4I', b, 32 + 16 * slot)
        if not any(entry):
            continue
        kind, off, size, crc = entry
        check(slot in (0, 4) and kind == 1 and off == end and size and off + size <= len(b), 'UPP section')
        end += size
        parts[slot] = b[off:end]
        check(zlib.crc32(parts[slot]) == crc, 'UPP section CRC')
    check(end == len(b) and 4 in parts and len(parts[4]) <= 460800, 'UPP APP or trailing bytes')
    release = PACKAGES.get(hashlib.sha256(raw).hexdigest())
    check(release is not None, 'unsupported UPP release, expected OWON V8.8.2 or OpenHDS 30469525 for HDS272S V8')
    model, name = release
    check(b[160:200].rstrip(bytes(1)) == model.encode() and b[4:20].rstrip(bytes(1)) == b'V8.8.2', 'UPP target')
    app = parts[4].ljust(460800, bytes([255]))
    check(hashlib.sha256(app).hexdigest() == APPS[name], 'unexpected UPP APP')
    return name, app, parts.get(0)


def upp_image(raw, backup):
    name, app, gate = unpack_upp(raw)
    fpga = (backup / 'fpgaflash.bin').read_bytes()
    token = stock_audit.check((backup / 'gd32f303-flash-a.bin').read_bytes(), fpga)
    check(gate is None or gate == fpga[:len(gate)], 'UPP needs a different FPGA')
    return name, app, struct.unpack_from('<I', token, 8)[0]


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


def transfer(s, data, profile, loader, stock_crc=None, name='OWON864'):
    upp = name != 'OWON864'
    check(not upp or stock_crc is not None, 'UPP requires unit audit')
    if stock_crc is None:
        version = validate(data, profile, loader)
    else:
        check(profile == 1 and not loader and 0 <= stock_crc <= 0xffffffff, 'OWON requires VE')
        if upp:
            check(hashlib.sha256(data).hexdigest() == APPS.get(name), 'unknown UPP APP')
        else:
            check_stock(data)
        version = None
    serial, current, ready, trial = inspect(s, profile)
    check(not trial, 'unconfirmed Loader')
    if loader or (stock_crc is None and ab_only(data)):
        check(('SPI1-AB' in s.idn()) == ab_only(data), 'incompatible Stage 0 storage layout')
    if stock_crc is not None:
        check(current >= 32 and 'SPI1-AB' in s.idn(), 'requires SPI1-AB BIOS V32 or later')
        check(not upp or current >= 39, 'UPP requires SPI1-AB BIOS V39 or later')
        cmd = f':UBL:UPP? {stock_crc:08X},{zlib.crc32(data):08X}' if upp else f':UBL:OWON? {stock_crc:08X}'
        check(s.query_raw(cmd, timeout_ms=24000).strip() == b'OK',
              'OWON preflight refused, check unit records and FPGA')
        prefix = ':LOAD'
    elif loader:
        check(ready == 1 and version > current, 'storage unavailable or Loader not newer')
        if len(data) == PAIRED:
            check(current >= 42, 'paired updates require an installed V42+ BIOS')
            data = data[:CORE + DISK]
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
    check(s.query_raw(prefix + ':END?', timeout_ms=24000).strip() == b'OK', 'commit failed')
    if stock_crc is not None:
        check(s.query_raw(':UBL:BIOS?', timeout_ms=24000).strip() == b'HDS272S,VE,SPI1-AB,' + name.encode(),
              'OWON readback failed')
    if not loader and not upp:
        s.write(':LOAD:RUN')
    return serial, version


def accept(s, profile, identity):
    check(inspect(s, profile) == (*identity, 1, 1), 'unexpected unit, version or trial state')
    check(s.query(':UBL:CONFIRM?') == 'OK', 'confirmation failed')
    check(inspect(s, profile) == (*identity, 1, 0), 'trial still active')


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('profile', choices=['ve', 'vg', 'at'])
    p.add_argument('image', type=Path, help='UBL .ubl, APP .bin or supported HDS272S V8 Scope.upp')
    formats = p.add_mutually_exclusive_group()
    formats.add_argument('--owon-backup', type=Path, help='same-unit V8.6.4 MCU and FPGA backup directory')
    formats.add_argument('--upstream', action='store_true', help='VE SPI1-AB only: wrap an upstream V3 app.bin')
    p.add_argument('--apply', action='store_true')
    args = p.parse_args()
    profile = ('ve', 'vg', 'at').index(args.profile) + 1
    upp = args.image.suffix.lower() == '.upp'
    name = 'OWON864'
    if upp:
        check(profile == 1 and not args.upstream, 'UPP requires VE SPI1-AB')
        check(args.image.stat().st_size <= 200 + 460800 + 0xc0000, 'UPP length')
    stock_crc = None
    check(args.image.suffix.lower() != '.hdspatch', 'use the OpenHDS patcher to generate Scope.upp first')
    data = args.image.read_bytes()
    loader = args.image.suffix.lower() == '.ubl'
    if args.upstream:
        check(profile == 1 and not loader, 'V3 requires VE SPI1-AB')
        data = upstream_image(data)
        print('Upstream V3 via SPI1-AB, vectors 0800D800')
    if upp:
        if not args.owon_backup:
            name, app, gate = unpack_upp(data)
            print(name, len(app), 'FPGA bytes', len(gate or b''), 'package only, no device check')
            check(not args.apply, 'UPP installation requires --owon-backup BACKUP')
            return
        name, data, stock_crc = upp_image(data, args.owon_backup)
        version = None
        print(name, 'MCU only, FPGA preserved. Manual PLAY after commit. Back up user files before boot.')
    elif args.owon_backup:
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
        identity = transfer(s, data, profile, loader, stock_crc, name)
        if upp:
            print(name, "committed and verified. Remains in BIOS until PLAY or power cycle.")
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
    try:
        main()
    except (ValueError, OSError) as exc:
        raise SystemExit(str(exc)) from exc
