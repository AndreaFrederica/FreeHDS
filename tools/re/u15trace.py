"""Capture a BENCH_U15 build via PyUSB. Passive unless --probe04 is explicit."""

import argparse
import csv
from pathlib import Path
import time


def decode(reply):
    if not reply.startswith('U15,') or len(reply) < 12 or (len(reply) - 12) % 8:
        raise ValueError('Expected a BENCH_U15 trace reply')
    first = int(reply[4:12], 16)
    events = []
    for offset in range(12, len(reply), 8):
        word = int(reply[offset:offset + 8], 16)
        direction = 'TX' if word & 0x8000 else 'RX'
        events.append((word >> 16, direction, word & 255, (word >> 8) & 14))
    return first, events


def capture(query, send, output, seconds, probe04):
    writer = csv.writer(output)
    writer.writerow(['seq', 'device_ms16', 'direction', 'byte_hex', 'error_mask', 'lost_before'])
    send(':SYST:DMM:TRAC START')
    start = time.monotonic()
    expected = lost = errors = tx04 = 0
    requested = False
    while time.monotonic() - start < seconds:
        first, events = decode(query(':SYST:DMM:TRAC?'))
        if first < expected:
            raise RuntimeError('Trace restarted during capture')
        gap = first - expected
        lost += gap
        for index, (stamp, direction, byte, error) in enumerate(events, first):
            writer.writerow([index, stamp, direction, f'{byte:02X}', error, gap])
            gap = 0
            errors += bool(error)
            tx04 += direction == 'TX' and byte == 4
        expected = first + len(events)
        if probe04 and not requested and time.monotonic() - start >= 2:
            if lost or errors or expected < 500 or query(':DMM:FUNC?') != '"VOLT"' or query(':OUTP?') != '0':
                raise RuntimeError('Need clean DCV traffic and generator output off')
            requested = True
            send(':SYST:DMM:TRAC PROBE04')
        if len(events) < 48:
            time.sleep(0.025)
    print(f'{expected - lost} events, {lost} lost, {errors} UART errors, {tx04} TX 04')
    if not expected or lost or errors or tx04 != int(probe04):
        raise RuntimeError('Incomplete capture or unexpected command count. Inspect CSV before interpreting it.')


def main():
    import usb.core
    import usb.util

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    parser.add_argument('--serial', required=True)
    parser.add_argument('--seconds', default=10, type=int, choices=range(5, 61), metavar='5..60')
    parser.add_argument('--probe04', action='store_true', help='request one experimental 04 after 2 s of DCV')
    args = parser.parse_args()
    try:
        import libusb_package
        backend = libusb_package.get_libusb1_backend()
    except ImportError:
        backend = None
    device = usb.core.find(idVendor=0x1209, idProduct=2, backend=backend,
                           custom_match=lambda d: d.serial_number == args.serial and d.product == 'FreeHDS')
    if device is None:
        parser.error('Matching FreeHDS USB device unavailable')

    def send(command):
        device.write(0x01, (command + '\n').encode('ascii'), timeout=1000)

    def query(command):
        send(command)
        return bytes(device.read(0x81, 1024, timeout=1000)).decode('ascii').strip()

    try:
        usb.util.claim_interface(device, 0)
        decode(query(':SYST:DMM:TRAC?'))
        with args.output.open('x', newline='') as output:
            capture(query, send, output, args.seconds, args.probe04)
    finally:
        usb.util.dispose_resources(device)


if __name__ == '__main__':
    main()
