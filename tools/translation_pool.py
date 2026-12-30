"""Generate the MCU's UTF-8 translation pool and offsets in LABEL order."""
import json
import sys
from pathlib import Path


def generate(source):
    keys, texts = [], []
    for line in source.splitlines():
        if not line.startswith('LABEL(') or not line.endswith(')'):
            raise ValueError(line)
        key, text = json.loads('[' + line[6:-1] + ']')
        if not key or '\0' in key or '\0' in text:
            raise ValueError(line)
        keys.append(key)
        texts.append(text.encode('utf8') + b'\0')
    if not keys or keys != sorted(set(keys)):
        raise ValueError('Expected unique English keys in strcmp order')

    # Longest first so every suffix can point inside a longer, terminated string.
    pool = bytearray()
    offsets = {}
    for text in sorted(set(texts), key=lambda t: (-len(t), t)):
        start = pool.find(text)
        if start < 0:
            start = len(pool)
            pool.extend(text)
        offsets[text] = start

    # Pack the minimum number of bits per offset. Two guard bytes allow a
    # three-byte read at the last entry even when it fits in one byte.
    bits = max(1, (len(pool) - 1).bit_length())
    if bits > 16:
        raise ValueError('Translation offsets exceed 16 bits')
    packed = bytearray((len(texts) * bits + 7) // 8 + 2)
    for index, text in enumerate(texts):
        byte, shift = divmod(index * bits, 8)
        value = offsets[text] << shift
        for i in range(3):
            packed[byte + i] |= (value >> (8 * i)) & 255

    def array(kind, name, values):
        rows = [', '.join(map(str, values[i:i + 16])) for i in range(0, len(values), 16)]
        return f'static const {kind} {name}[] = {{\n    ' + ',\n    '.join(rows) + '\n};\n'

    return (f'#define TRANSLATION_BITS {bits}U\n#define TRANSLATION_COUNT {len(texts)}U\n'
            + array('uint8_t', 'chinese', pool) + array('uint8_t', 'offsets', packed))


if __name__ == '__main__':
    source = Path(sys.argv[1]).read_text(encoding='utf8')
    Path(sys.argv[2]).write_text(generate(source), encoding='ascii')
