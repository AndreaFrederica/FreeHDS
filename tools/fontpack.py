"""Build the byte-for-byte SPI0 payload and the app's expected layout."""
import sys
import zlib
from pathlib import Path


def array(file, name):
    source = (Path(__file__).resolve().parents[1] / "src/ui" / file).read_text(encoding="utf8")
    body = source.split(f"uint8_t {name}[]", 1)[1].split("= {", 1)[1].split("};", 1)[0]
    data = bytes(int(x.strip(), 16) for x in body.split(",") if x.strip())
    if not data:
        raise ValueError(name)
    return data


out = Path(sys.argv[1])
hanzi = array("hanzi.inc", "glyph_bits")
large = array("fonts.c", "large_bits")
pack = hanzi + large
(out / "ui-font.bin").write_bytes(pack)
(out / "font_layout.h").write_text(
    f"#define FONT_HANZI_BYTES {len(hanzi)}U\n"
    f"#define FONT_BYTES {len(pack)}U\n"
    f"#define FONT_CRC 0x{zlib.crc32(pack):08X}U\n", encoding="ascii")
