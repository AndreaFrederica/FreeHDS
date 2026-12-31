"""Build a FreeHDS AWG1 file from one period of uniformly spaced samples."""
import argparse
import csv
import math
from pathlib import Path
import struct
import zlib


def encode(samples, rate):
    if not 2 <= len(samples) <= 1024 or not 1 <= rate <= 20_000_000:
        raise ValueError('Expected 2..1024 samples and 1..20000000 samples/s')
    if not all(math.isfinite(v) and -1 <= v <= 1 for v in samples):
        raise ValueError('Each amplitude must be finite and in [-1, 1]')
    codes = [round((v + 1) * 2047.5) for v in samples]
    raw = struct.pack(f'<{len(codes)}H', *codes)
    header = struct.pack('<4sI', b'AWG1', rate)
    return header + struct.pack('<I', zlib.crc32(header + raw)) + raw


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('destination', type=Path, help='Directory for WAVE0.AWG ... WAVE9.AWG')
    parser.add_argument('--slot', type=int, choices=range(10), default=0)
    parser.add_argument('--csv', type=Path, help='One amplitude per row, no header. Default is a 1024-point sine.')
    parser.add_argument('--rate', type=int, default=1024000, help='Sample rate in Hz')
    parser.add_argument('--replace', action='store_true')
    args = parser.parse_args()
    if args.csv:
        with args.csv.open(encoding='utf-8-sig', newline='') as f:
            values = [float(v) for (v,) in csv.reader(f)]
    else:
        values = [math.sin(math.tau * i / 1024) for i in range(1024)]
    data = encode(values, args.rate)
    target = args.destination / f'WAVE{args.slot}.AWG'
    with target.open('wb' if args.replace else 'xb') as f:
        f.write(data)
    if target.read_bytes() != data:
        raise IOError('AWG readback mismatch')
    print(f'{target}  {len(values)} samples  {args.rate/len(values):g} Hz')


if __name__ == '__main__':
    main()
