"""Experimental VE USB rescue. Offline by default. Only repairs the 40 KiB Loader core."""
import argparse
from pathlib import Path
import struct
import time
from ublupdate import ab_only, check, validate, CORE


def transfer(dev, data):
    def status():
        info = bytes(dev.ctrl_transfer(0xc0, 0x51, 0, 0, 8, timeout=10000))
        check(len(info) == 8 and info[:5] == b'UBLR\x01', 'unexpected rescue protocol')
        return struct.unpack_from('<BH', info, 5)

    def send(request, value=0, payload=b''):
        n = dev.ctrl_transfer(0x40, request, value, 0, payload, timeout=3000)
        check(n == len(payload), 'short transfer')

    status()
    send(0x52)
    for start in range(0, CORE, 64):
        send(0x53, start // 64, data[start:start + 64])
    check(status() == (0, CORE // 64), 'incomplete upload')
    send(0x54, 0x5242)
    time.sleep(0.4)
    code, _ = status()
    check(code == 1, {2: 'bad image', 3: 'internal write or readback failed',
                      4: 'core verified but external journal unavailable; old mirror may return'}.get(
                          code, 'unknown result; do not assume success'))
    print('Core verified. Release rescue keys and power cycle. Disk overlay unchanged.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path)
    parser.add_argument('--apply', action='store_true', help='overwrite the internal Loader in USB rescue mode')
    args = parser.parse_args()
    data = args.image.read_bytes()
    check(ab_only(data), 'need a VE SPI1 A/B Loader')
    version = validate(data, 1, True)
    print(f'VE SPI1 A/B V{version}. Rescue writes only the 40 KiB core, never loader.disk.')
    if not args.apply:
        return
    import usb.core
    devices = list(usb.core.find(find_all=True, idVendor=0x1209, idProduct=3))
    check(len(devices) == 1, 'connect exactly one rescue device')
    dev = devices[0]
    if not dev.get_active_configuration().bConfigurationValue == 1:
        dev.set_configuration(1)
    transfer(dev, data[:CORE])


if __name__ == '__main__':
    main()
