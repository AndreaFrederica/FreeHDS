"""Keep arguments in the firmware log and ship the format dictionary beside the image."""
import json
from pathlib import Path
import re
import sys
import zlib

out = Path(sys.argv[1])
messages = {}
lines = []
for source in sorted((Path(__file__).resolve().parents[1] / 'src').glob('*.c')):
    # Gateware embeds a literal marker used by the update tool.
    if source.stem in ('gateware', 'log'):
        continue
    for line, text in enumerate(source.read_text(encoding='utf8').splitlines(), 1):
        match = re.search(r'log_printf\("([^"\\]*)"', text)
        if not match:
            continue
        fmt = match[1]
        key = 'L%04X' % (zlib.crc32(fmt.encode()) & 0xffff)
        if messages.setdefault(key, fmt) != fmt:
            raise ValueError(f'Log ID collision {key}: {fmt}')
        fields = re.findall(r'%[-0-9]*l?[diuxXcs%]', fmt)
        if sum(field.count('%') for field in fields) != fmt.count('%'):
            raise ValueError(fmt)
        short = ' '.join([key, *fields])
        lines.append(f'#define log_id_{source.stem}_{line} "{short}"')
(out / 'log_ids.h').write_text('\n'.join(lines) + '\n', encoding='ascii')
(out / 'log_ids.json').write_text(json.dumps(messages, indent=2, sort_keys=True), encoding='utf8')
