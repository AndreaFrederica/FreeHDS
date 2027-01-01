"""Offline HDS272S audit. Emits only a unit-bound metadata record on explicit request."""
import argparse
import hashlib
from pathlib import Path
import re
from struct import pack, unpack_from
from zlib import crc32

APP_SHA = 'd737ab8c314551b5bbef1ebc770581058607fff9e5871947428d7725aad87baf'


def require(cond, reason):
    if not cond:
        raise ValueError(reason)


def check(mcu, fpga):
    require(len(mcu) == 512 * 1024 and len(fpga) == 2 << 20, 'dump size')
    app = mcu[0xc800:0x7d000]
    require(hashlib.sha256(app).hexdigest() == APP_SHA, 'unknown APP')
    require(mcu[0x7d83c:0x7d843] == b'HDS272S' and mcu[0x7d814:0x7d81a] == b'V8.6.4', 'unit record')
    require(crc32(fpga[:0xc0000]) == 0xe9967213, 'primary')
    value = crc32(fpga[:150 * 0x2800], crc32(app))
    require(value == 0xd0e2cc0a == unpack_from('<I', mcu, 0x7d000)[0], 'stock combined CRC')
    print(f'APP={crc32(app):08X} combined={value:08X} golden_blank={all(x == 255 for x in fpga[0xd0000:0x190000])}')
    body = pack('<III', 0x384e574f, crc32(app), crc32(mcu[0x7d000:]))
    return body + pack('<I', crc32(body))


def tail(d):
    require(len(d) == 8 << 20, 'data NOR size')
    bpb = 0x3f000
    require(unpack_from('<HBHBH', d, bpb + 11) == (4096, 1, 1, 1, 512) and
            unpack_from('<H', d, bpb + 22)[0] == 1 and d[bpb+510:bpb+512] == b'\x55\xaa', 'unknown BPB')
    for addr in range(0x67f000, 0x697000, 4096):
        c = (addr - 0x45000) // 4096 + 2
        pair = unpack_from('<H', d, 0x40000 + c * 3 // 2)[0]
        require(((pair >> (4 * (c & 1))) & 4095) == 0, f'FAT12 cluster in use {c:#x}')
    require(all(x == 255 for x in d[0x67f000:0x697000]), 'nonempty MLOG tail or existing UBL data')
    print('FAT12 clusters 0x63c..0x653 free, 24 sectors erased')


def references(path):
    # fwdis.py output. These are candidates. Literal pools may be decoded as code.
    for line in path.read_text(encoding='utf8').splitlines():
        if not '0800C800' <= line[:8] < '0807D000':
            continue
        match = re.match(r'\w+\s+(b\S*|ldr\S*|cbn?z|adr\S*)\s+.*?(?:#|=)0x([\da-f]+)\b', line, re.I)
        if match and any(0x8000000 <= int(x, 16) < 0x800c800 for x in re.findall(r'(?:#|=)0x([\da-f]+)', line, re.I)):
            print('candidate', line[:90])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('backup', type=Path)
    parser.add_argument('--dis', type=Path)
    parser.add_argument('--metadata', type=Path)
    args = parser.parse_args()
    record = check((args.backup / 'gd32f303-flash-a.bin').read_bytes(), (args.backup / 'fpgaflash.bin').read_bytes())
    tail((args.backup / 'dataflash.bin').read_bytes())
    if args.dis:
        references(args.dis)
    if args.metadata:
        with args.metadata.open('xb') as out:
            out.write(record)
