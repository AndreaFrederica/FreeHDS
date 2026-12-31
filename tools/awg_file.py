"""Build FreeHDS AWG1, direct AWG2 or run-length AWG3 files."""
import argparse
import csv
import math
from pathlib import Path
import struct
import zlib


def encode(samples, rate, direct=False):
    limit = 8192 if direct else 1024
    if not 2 <= len(samples) <= limit or not 1 <= rate <= 20_000_000:
        raise ValueError(f'Expected 2..{limit} samples and 1..20000000 samples/s')
    if not all(math.isfinite(v) and -1 <= v <= 1 for v in samples):
        raise ValueError('Each amplitude must be finite and in [-1, 1]')
    codes = [round((v + 1) * 2047.5) for v in samples]
    raw = struct.pack(f'<{len(codes)}H', *codes)
    return pack_file(b'AWG2' if direct else b'AWG1', rate, raw)


def pack_file(kind, rate, raw):
    if not 1 <= rate <= 20_000_000:
        raise ValueError('Expected 1..20000000 samples/s')
    header = struct.pack('<4sI', kind, rate)
    return header + struct.pack('<I', zlib.crc32(header + raw)) + raw


def encode_runs(segments, rate):
    """Compile (12-bit code, tick count) segments without expanding long holds."""
    words = []
    for code, count in segments:
        if not 0 <= code <= 4095 or count < 1:
            raise ValueError('Expected code 0..4095 and positive duration')
        if words and words[-2] == code:
            extra = min(count, 4095 - words[-1])
            words[-1] += extra
            count -= extra
        while count:
            if len(words) >= 8192:
                raise ValueError('AWG3 exceeds 4096 runs')
            length = min(count, 4096)
            words.extend((code, length - 1))
            count -= length
    if not words:
        raise ValueError('Empty sequence')
    return pack_file(b'AWG3', rate, struct.pack(f'<{len(words)}H', *words))


def sequence(rows):
    """CSV: code,hold_ticks or start_code,ticks,end_code[,repeat]."""
    for row in rows:
        if len(row) not in (2, 3, 4):
            raise ValueError('Expected code,ticks[,end_code[,repeat]]')
        start, ticks = row[:2]
        end = row[2] if len(row) >= 3 else start
        repeat = row[3] if len(row) == 4 else 1
        if not 0 <= start <= 4095 or not 0 <= end <= 4095 or ticks < 1 or repeat < 1:
            raise ValueError('Invalid code, duration or repeat count')
        if start == end:
            yield start, ticks * repeat
        else:
            if ticks < 2:
                raise ValueError('A ramp needs at least two ticks')
            for _ in range(repeat):
                for i in range(ticks):
                    yield round(start + (end - start) * i / (ticks - 1)), 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('destination', type=Path, help='Directory for WAVE0.AWG ... WAVE9.AWG')
    parser.add_argument('--slot', type=int, choices=range(10), default=0)
    parser.add_argument('--csv', type=Path, help='One amplitude per row, no header. Default is a 1024-point sine.')
    parser.add_argument('--rate', type=int, default=1024000, help='Sample rate in Hz')
    parser.add_argument('--direct', action='store_true', help='AWG2: hold each sample, up to 8192 points')
    parser.add_argument('--sequence', type=Path, help='AWG3 CSV: code,ticks[,end_code[,repeat]]')
    parser.add_argument('--replace', action='store_true')
    args = parser.parse_args()
    if args.sequence:
        if args.csv or args.direct:
            parser.error('--sequence is a separate input format')
        with args.sequence.open(encoding='utf-8-sig', newline='') as f:
            rows = [list(map(int, row)) for row in csv.reader(f)]
        data = encode_runs(sequence(rows), args.rate)
        points = sum(1 + count for _, count in struct.iter_unpack('<HH', data[12:]))
    elif args.csv:
        with args.csv.open(encoding='utf-8-sig', newline='') as f:
            values = [float(v) for (v,) in csv.reader(f)]
    else:
        values = [math.sin(math.tau * i / 1024) for i in range(1024)]
    if not args.sequence:
        data = encode(values, args.rate, args.direct)
        points = len(values)
    target = args.destination / f'WAVE{args.slot}.AWG'
    with target.open('wb' if args.replace else 'xb') as f:
        f.write(data)
    if target.read_bytes() != data:
        raise IOError('AWG readback mismatch')
    print(f'{target}  {points} samples  {args.rate/points:g} Hz')


if __name__ == '__main__':
    main()
