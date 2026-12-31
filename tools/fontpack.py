"""Build the byte-for-byte SPI0 payload and the app's expected layout."""
import argparse
import zlib
from pathlib import Path


def array(file, name):
    source = (Path(__file__).resolve().parents[1] / "src/ui" / file).read_text(encoding="utf8")
    body = source.split(f"uint8_t {name}[]", 1)[1].split("= {", 1)[1].split("};", 1)[0]
    data = bytes(int(x.strip(), 16) for x in body.split(",") if x.strip())
    if not data:
        raise ValueError(name)
    return data


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("out", type=Path)
parser.add_argument("--no-chinese", action="store_true")
parser.add_argument("--external-index", action="store_true")
parser.add_argument("--no-plex", action="store_true")
args = parser.parse_args()
out = args.out
hanzi = b"" if args.no_chinese else array("hanzi.inc", "glyph_bits")
large = b"" if args.no_plex else array("fonts.c", "large_bits")
# The theme store shares the font ownership marker and requires a valid upload.
pack = hanzi + large or bytes(1)
index_offset = len(pack)
if args.external_index:
    from translation_pool import encode
    source = Path(__file__).resolve().parents[1] / "src/ui/zh_cn.inc"
    _, index, _ = encode(source.read_text(encoding="utf8"))
    pack += b"".join(entry.to_bytes(2, "little") for entry in index)
(out / "ui-font.bin").write_bytes(pack)
(out / "font_layout.h").write_text(
    f"#define FONT_HANZI_BYTES {len(hanzi)}U\n"
    f"#define FONT_INDEX_OFFSET {index_offset}U\n"
    f"#define FONT_BYTES {len(pack)}U\n"
    f"#define FONT_CRC 0x{zlib.crc32(pack):08X}U\n", encoding="ascii")
