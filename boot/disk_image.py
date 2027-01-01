"""Seal the RAM section into this exact BIOS build, before package.py computes the slot CRC."""
from pathlib import Path
from struct import pack
from subprocess import run
import sys
from zlib import crc32


def copy(*args):
    run([sys.argv[1], *args, 'loader.elf'], check=True)


copy('--dump-section', '.disk=loader.disk')
image = Path('loader.disk').read_bytes()
if len(image) != 8448:
    raise SystemExit('unexpected disk overlay size')
Path('disk.crc').write_bytes(pack('<I', crc32(image)))
copy('--update-section', '.disk_crc=disk.crc')
run([sys.argv[1], '-O', 'binary', '-R', '.disk', 'loader.elf', 'loader.bin'], check=True)
print('BIOS disk @ SPI1 0x1a6000, %d bytes, CRC32 %08X' % (len(image), crc32(image)))
