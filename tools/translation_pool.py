"""Generate the MCU's 9-bit translation stream and index in LABEL order."""
import json
import re
import sys
from pathlib import Path


def encode(source):
    keys, texts = [], []
    for line in source.splitlines():
        if not line.startswith('LABEL(') or not line.endswith(')'):
            raise ValueError(line)
        key, text = json.loads('[' + line[6:-1] + ']')
        if not key or '\0' in key or '\0' in text:
            raise ValueError(line)
        keys.append(key)
        texts.append(text)
    if not keys or keys != sorted(set(keys)):
        raise ValueError('Expected unique English keys in strcmp order')

    glyphs = (Path(__file__).resolve().parents[1] / 'src/ui/hanzi.inc').read_text(encoding='utf8')
    codes = re.findall(r'0x([0-9a-fA-F]+)', glyphs.split('glyph_codes[] = {')[1].split('};')[0])
    alphabet = {chr(i): i - 32 for i in range(32, 128)}
    alphabet.update({chr(int(code, 16)): i for i, code in enumerate(codes, 96)})

    # Count symbols so substrings can share even unaligned bits.
    pool = ''
    for text in sorted(set(texts), key=lambda t: (-len(t), t)):
        if text not in pool:
            pool += text
    if len(pool) > 2048 or max(map(len, texts)) > 31:
        raise ValueError('Translation index exceeds 11-bit start or 5-bit length')
    index = [pool.index(t) | (len(t) << 11) for t in texts]
    packed = bytearray((9 * len(pool) + 7) // 8)
    for i, char in enumerate(pool):
        if char not in alphabet or alphabet[char] >= 512:
            raise ValueError(f'No 9-bit glyph for {char!r}')
        byte, shift = divmod(i * 9, 8)
        value = alphabet[char] << shift
        packed[byte] |= value & 255
        packed[byte + 1] |= value >> 8
    return packed, index, max(len(t.encode('utf8')) for t in texts) + 1


def generate(source):
    packed, index, capacity = encode(source)

    def array(kind, name, values):
        rows = [', '.join(map(str, values[i:i + 16])) for i in range(0, len(values), 16)]
        return f'static const {kind} {name}[] = {{\n    ' + ',\n    '.join(rows) + '\n};\n'

    return (f'#define TRANSLATION_CAPACITY {capacity}U\n#define TRANSLATION_COUNT {len(index)}U\n'
            + array('uint8_t', 'chinese', packed) + '#ifndef FREEHDS_EXTERNAL_INDEX\n'
            + array('uint16_t', 'offsets', index) + '#endif\n')


if __name__ == '__main__':
    source = Path(sys.argv[1]).read_text(encoding='utf8')
    Path(sys.argv[2]).write_text(generate(source), encoding='ascii')
