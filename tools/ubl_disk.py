"""Prepare a local folder for the BIOS recovery disk. Does not open a device."""
import argparse
from pathlib import Path
from struct import pack
from zlib import crc32
import ublupdate as host


def prepare(path, backup=None, upstream=False):
    data = path.read_bytes()
    ext = path.suffix.lower()
    if ext == '.upp' and backup and not upstream:
        _, app, tail = host.upp_image(data, backup)
        audit = pack('<4I', 0x31505055, crc32(data), crc32(app), tail)
        return {'SCOPE.UPP': data, 'VERIFY.OK': audit}
    if ext == '.ubl' and not upstream and host.ab_only(data):
        if host.validate(data, 1, True) < 42:
            raise ValueError('Use a V42+ full.ubl package')
        return {'LOADER.UBL': data}
    if ext == '.bin':
        if upstream:
            data = host.upstream_image(data)
        else:
            host.verify_commit(data, path.with_suffix('.commit').read_bytes())
        host.validate(data, 1, False)
        magic = 0x4f53434c
        record = pack('<4I', magic, len(data), crc32(data), 0xffffffff ^ magic ^ len(data) ^ crc32(data))
        return {'APP.BIN': data, 'VERIFY.OK': record}
    raise ValueError('Expected VE APP, SPI1-AB Loader or a supported UPP with --backup')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path)
    parser.add_argument('directory', type=Path, help='new local directory')
    parser.add_argument('--backup', type=Path, help='original same-unit V8.6.4 backup for UPP audit')
    parser.add_argument('--upstream', action='store_true', help='prepend a V3 return page')
    args = parser.parse_args()
    files = prepare(args.image, args.backup, args.upstream)
    args.directory.mkdir()
    for name, data in files.items():
        (args.directory / name).write_bytes(data)
        print(name, len(data))
