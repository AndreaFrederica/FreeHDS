"""HDS272S VE only. Offline by default. No option-byte or external flash writes."""
import argparse
import hashlib
import struct
import subprocess
import sys
import tempfile
from pathlib import Path
from zlib import crc32

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/re'))
import backup
import mcuflash as swd
from ublupdate import validate, verify_commit, check
from stock_audit import tail

BASE, LIMIT, PAGE = 0x08000000, 0x7d000, 2048


def source(folder):
    problems = backup.problems(folder)
    check(not problems, str(problems))
    old = (folder / 'gd32f303-flash-a.bin').read_bytes()
    opts = (folder / 'gd32f303-optbytes.bin').read_bytes()
    check(old == (folder / 'gd32f303-flash-b.bin').read_bytes(), 'MCU reads differ')
    check(opts == (folder / 'opt-b.bin').read_bytes() == b'\xa5\x5a' + b'\xff'*14, 'options')
    check(len(old) == 512*1024 and old[0x7d83c:0x7d850].split(bytes(1))[0] == b'HDS272S_1', 'VE model')
    check(struct.unpack_from('<II', old, 0xc800) == (0x2000fff0, 0x800c819), 'V3 entry')
    size = struct.unpack_from('<I', old, 0x7c804)[0]
    check(0x800 < size <= 0x5f800, 'V3 APP size')
    verify_commit(old[0xd000:0xd000+size], old[0x7c800:0x7c810])
    versions = [swd._slot_ok(old[i:i+32768], BASE+i) for i in (0x6c800, 0x74800)]
    check(all(versions), 'invalid V3 slots')
    print('Verified V3 slots', versions)
    return old, opts


def target(build):
    stage, loader, app, commit = [(build / n).read_bytes() for n in
                                  ('stage0.bin', 'loader.ubl', 'app.bin', 'app.commit')]
    with tempfile.TemporaryDirectory() as temp:
        raw = Path(temp) / 'stage.bin'
        subprocess.run(['arm-none-eabi-objcopy', '-O', 'binary', build / 'stage0.elf', raw], check=True)
        check(stage == raw.read_bytes(), 'stage ELF mismatch')
    sp, pc = struct.unpack_from('<II', stage)
    check(16 <= len(stage) <= 8192 and sp == 0x2000fff0 and pc & 1 and
          BASE+16 <= pc < BASE+len(stage), 'stage0 vectors')
    check(struct.unpack_from('<I', loader, 256)[0] == 0x554c4401, 'SPI1 A/B not enabled for SWD deployment')
    validate(loader, 1, True)
    validate(app, 1, False)
    verify_commit(app, commit)
    return (stage.ljust(8192, b'\xff') + loader + commit.ljust(PAGE, b'\xff') +
            app.ljust(LIMIT-0xc800, b'\xff'))


def spans(image):
    check(len(image) == LIMIT, 'wrong partition length')
    # Both directions. Write the reset-vector page last. Earlier cuts can still require SWD.
    for lo, hi in [(0x2000, 0xc000), (0xc800, LIMIT), (0xc000, 0xc800), (PAGE, 0x2000), (0, PAGE)]:
        for start in range(lo, hi, 32768):
            yield start, image[start:min(start+32768, hi)]


def compare(offset, data):
    return (f'if {{[flash_crc {BASE+offset:#x} {len(data)}] != {crc32(data)}}} '
            f'{{ error "flash mismatch at {BASE+offset:#x}" }}')


def transaction(work, old, opts, image, restore):
    # Before any erase, bind the session to this unit and its exact backup.
    # Recovery also permits an interrupted migration but still requires the untouched factory tail.
    guard = ['reading {', 'halt', 'if {[rd32 0x40022020] != 0xffffffff} {error "write protection"}',
             'foreach got [read_memory 0x1ffff800 8 16] want {' + ' '.join(map(str, opts)) +
             '} {if {$got != $want} {error "option bytes changed"}}', compare(LIMIT, old[LIMIT:])]
    if not restore:
        guard.append(compare(0, old[:LIMIT]))
    lines = guard + ['}', 'hold_power', 'reset halt', 'hold_power', 'reg primask 1', 'flash probe 0']
    for off, part in spans(image):
        check(off % PAGE == len(part) % PAGE == 0 and off+len(part) <= LIMIT, 'erase range')
        name = f'part-{off:06x}.bin'
        (work / name).write_bytes(part)
        lines += ['feed', f'flash erase_address {BASE+off:#x} {len(part):#x}']
        if part.strip(b'\xff'):
            lines += ['feed', f'flash write_bank 0 {name} {off:#x}']
        lines.append(compare(off, part))
    lines += [compare(LIMIT, old[LIMIT:]), 'feed', 'dump_image after.bin 0x08000000 0x80000',
              'echo UBL_VERIFIED', 'hold_power', 'reset run', 'shutdown']
    return '\n'.join(lines) + '\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('backup', type=Path)
    parser.add_argument('--build', type=Path, default=ROOT / 'build-ve')
    parser.add_argument('--restore-v3', action='store_true', help='MCU only, not external storage')
    parser.add_argument('--apply', metavar='PLAN_SHA256', help='destructive SWD action, replaces bootloader')
    args = parser.parse_args()
    old, opts = source(args.backup)
    if args.restore_v3:
        image = old[:LIMIT]
    else:
        tail((args.backup / 'dataflash.bin').read_bytes())
        image = target(args.build)
    expected = image + old[LIMIT:]
    token = hashlib.sha256(old + opts + image).hexdigest()
    print('Restore V3' if args.restore_v3 else 'Install V4', 'MCU [0x08000000,0x0807d000), plan', token)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        body = transaction(work, old, opts, image, args.restore_v3)
        if args.apply is None:
            print('Offline only. No probe opened.')
            return
        check(args.apply == token, 'stale or incorrect plan')
        script = ('source [find interface/cmsis-dap.cfg]\ncmsis-dap vid_pid 0x1a86 0x7021\n'
                  'cmsis-dap quirk enable\n' + swd.session(500, swd.B512K) + swd.CRC_PROCS + body)
        (work / 'run.cfg').write_text(script, encoding='ascii')
        result = subprocess.run(['openocd', '-f', 'run.cfg'], cwd=work, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True)
        print(result.stdout)
        check(result.returncode == 0 and 'UBL_VERIFIED' in result.stdout and 'Error:' not in result.stdout,
              'SWD session failed. Keep power and probe connected, inspect before retrying.')
        check((work / 'after.bin').read_bytes() == expected, 'full MCU verification failed')
        print('MCU verified including factory tail. Check actual startup separately.')


if __name__ == '__main__':
    main()
