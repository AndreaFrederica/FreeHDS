"""Offline UBL artifacts. No probe access or calibration data."""
from pathlib import Path
from struct import pack, unpack_from
from zlib import crc32
import re
import subprocess
import sys


def check(ok, why):
    if not ok:
        raise ValueError(why)


def profile_layout(profile):
    check(profile in (1, 2, 3), 'profile')
    return (0x800c800, 0x807d000) if profile == 1 else (0x800d000, 0x80fc000)


def verify(data, base, end, tag=None):
    check(264 <= len(data) <= end-base, 'length')
    sp, pc = unpack_from('<II', data)
    check(sp == 0x2000fff0 and pc & 1 and base+264 <= pc < base+len(data), 'vectors')
    if tag:
        check(unpack_from('<I', data, 256)[0] == tag, 'profile/type')
    return unpack_from('<I', data, 260)[0]


def build(profile, spi1_ab=False):
    base, end = profile_layout(profile)
    stage, loader, app = [Path(name+'.bin').read_bytes() for name in ('stage0','loader','app')]
    check(len(stage)<=6144 and unpack_from('<I',stage)[0]==0x2000fff0 and
          0x8000000 < unpack_from('<I',stage,4)[0] < 0x8000000+len(stage) and stage[4]&1,'stage')
    version = verify(loader,0x8002000,0x800bffc,0x55414201 if spi1_ab else 0x554c4400+profile)
    check(version>0 and verify(app,base,end,0x55415000+profile)==base,'link')
    body=loader.ljust(40956,bytes([255]))
    update=body+pack('<I',crc32(body))
    Path('loader.ubl').write_bytes(update)
    if spi1_ab and version >= 42:
        disk = Path('loader.disk').read_bytes()
        check(len(disk) == 8448 and crc32(disk) == unpack_from('<I', body, 264)[0], 'mismatched disk image')
        # The original .ubl stays usable by SWD and the ARM lab. Distribute only full.ubl.
        payload = update + disk + pack('<4I', 0x324b5344, version, len(update), len(disk)) + bytes(236)
        Path('full.ubl').write_bytes(payload + pack('<I', crc32(payload)))
        print('full.ubl: paired BIOS + disk,', len(payload)+4, 'bytes')
    magic=0x4f53434c
    c=crc32(app)
    commit=pack('<4I',magic,len(app),c,0xffffffff^magic^len(app)^c)
    Path('app.commit').write_bytes(commit)
    # Keep internal partitions separate. No file spans factory data.
    names=['stage0','loader','app']
    report=[f'profile={profile} stage={len(stage)} loader={len(loader)} v={version} app={len(app)} free={end-base-len(app)} base={base:#x} limit={end:#x}']
    if spi1_ab:
        report.append('SPI1-AB: requires matching Stage 0. Experimental, not for SPI0 installations.')
    for name in names:
        with open(name+'.dis','wb') as out:
            subprocess.run(['arm-none-eabi-objdump','-d',name+'.elf'],stdout=out,check=True)
        report.append(subprocess.check_output(['arm-none-eabi-size',name+'.elf'],text=True))
    check('loader_blobs.c.obj' not in Path('app.map').read_text().split('Linker script and memory map')[0], 'embedded loader')
    layout = Path('app.map').read_text()
    def symbol(name):
        return int(re.search(r'0x([\da-fA-F]+)\s+' + name + r' =', layout)[1], 16)
    fast = symbol('_fast_end')
    gap = symbol('_estack') - symbol('_edata') - 4096
    limit = 0x8020000 if profile == 3 else 0x8040000
    check(gap >= 0 and fast <= limit, 'RAM or hot flash')
    report.append(f'fast_end={fast:#x} fast_free={limit-fast} stack=4096 mailbox=16 ram_free={gap}')
    report.append('stage0.bin @08000000, loader.ubl @08002000, app.commit @0800c000, app.bin @%08x' % base)
    report.append('Do not install raw loader.bin. Factory region excluded.')
    print(report[0])
    Path('partitions.txt').write_text(chr(10).join(report))


if __name__ == '__main__':
    build(int(sys.argv[1]), sys.argv[2:] == ['1'])
