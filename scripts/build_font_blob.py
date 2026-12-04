"""
Pack generated EpdFont headers (lib/EpdFont/builtinFonts/*.h) into one binary
blob that firmware loads from a flash partition into PSRAM at boot.

Used on the original M5Paper: the ESP32 maps at most 4 MB of flash as read-only
data, which every built-in font together exceeds. Fonts in the blob cost no
mapped flash at all.

Blob layout (little-endian, every array 4-byte aligned):
  header  : magic 'CPFB', u32 version, u32 font count, u32 total size
  entries : one FontEntry per font (layout mirrors src/PartitionFonts.cpp)
  arrays  : bitmaps, glyphs, intervals, groups, glyphToGroup,
            kern left/right classes, kern matrix, ligature pairs

The structs are packed to match lib/EpdFont/EpdFontData.h on ESP32:
  EpdGlyph            <BBHhhHxxI  (16 bytes)
  EpdFontGroup        <IIIHxxI    (20 bytes)
  EpdUnicodeInterval  <III        (12 bytes)
  EpdKernClassEntry   <HB         ( 3 bytes, packed)
  EpdLigaturePair     <II         ( 8 bytes, packed)
"""

import re
import struct
import sys

MAGIC = b"CPFB"
VERSION = 1

ARRAY_FORMATS = {
    "uint8_t": "<B",
    "int8_t": "<b",
    "uint16_t": "<H",
    "EpdGlyph": "<BBHhhHxxI",
    "EpdFontGroup": "<IIIHxxI",
    "EpdUnicodeInterval": "<III",
    "EpdKernClassEntry": "<HB",
    "EpdLigaturePair": "<II",
}

# EpdFontData initializer order (lib/EpdFont/EpdFontData.h)
FIELDS = [
    "bitmap", "glyph", "intervals", "intervalCount", "advanceY", "ascender", "descender", "is2Bit",
    "groups", "groupCount", "glyphToGroup", "kernLeftClasses", "kernRightClasses", "kernMatrix",
    "kernLeftEntryCount", "kernRightEntryCount", "kernLeftClassCount", "kernRightClassCount",
    "ligaturePairs", "ligaturePairCount",
]
ARRAY_FIELDS = ["bitmap", "glyph", "intervals", "groups", "glyphToGroup", "kernLeftClasses",
                "kernRightClasses", "kernMatrix", "ligaturePairs"]

# Must match FontEntry in src/PartitionFonts.cpp
ENTRY_FORMAT = "<32sIBxxxiiBxHHHBBI" + "II" * len(ARRAY_FIELDS)
HEADER_FORMAT = "<4sIII"


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def parse_number(tok):
    tok = tok.strip()
    if tok in ("true", "false"):
        return 1 if tok == "true" else 0
    return int(tok, 0)


def parse_header(path):
    text = strip_comments(open(path, encoding="utf-8").read())
    arrays = {}
    for m in re.finditer(r"static const (\w+) (\w+)\[\d*\]\s*=\s*\{(.*?)\};", text, flags=re.S):
        ctype, name, body = m.groups()
        fmt = ARRAY_FORMATS[ctype]
        if "{" in body:
            rows = re.findall(r"\{([^{}]*)\}", body)
            data = b"".join(struct.pack(fmt, *[parse_number(v) for v in r.split(",") if v.strip()]) for r in rows)
        else:
            data = b"".join(struct.pack(fmt, parse_number(v)) for v in body.split(",") if v.strip())
        arrays[name] = data
    m = re.search(r"static const EpdFontData (\w+)\s*=\s*\{(.*?)\};", text, flags=re.S)
    font_name, body = m.groups()
    values = [v.strip() for v in body.split(",") if v.strip()]
    if len(values) != len(FIELDS):
        raise SystemExit(f"{path}: expected {len(FIELDS)} EpdFontData fields, got {len(values)}")
    fields = dict(zip(FIELDS, values))
    return font_name, fields, arrays


def build(headers, out_path):
    fonts = [parse_header(h) for h in headers]
    entry_size = struct.calcsize(ENTRY_FORMAT)
    offset = struct.calcsize(HEADER_FORMAT) + entry_size * len(fonts)
    offset = (offset + 3) & ~3
    entries, payload = [], bytearray()
    for font_name, fields, arrays in fonts:
        refs = []
        for field in ARRAY_FIELDS:
            sym = fields[field]
            if sym in ("nullptr", "NULL", "0"):
                refs += [0, 0]
                continue
            data = arrays[sym]
            pad = (-(offset + len(payload))) & 3
            payload += b"\0" * pad
            refs += [offset + len(payload), len(data)]
            payload += data
        n = lambda k: parse_number(fields[k])
        entries.append(struct.pack(
            ENTRY_FORMAT, font_name.encode(), n("intervalCount"), n("advanceY"), n("ascender"), n("descender"),
            n("is2Bit"), n("groupCount"), n("kernLeftEntryCount"), n("kernRightEntryCount"),
            n("kernLeftClassCount"), n("kernRightClassCount"), n("ligaturePairCount"), *refs))
    head = struct.pack(HEADER_FORMAT, MAGIC, VERSION, len(fonts), 0)
    table = head + b"".join(entries)
    table += b"\0" * ((-len(table)) & 3)
    blob = bytearray(table + payload)
    struct.pack_into("<I", blob, 12, len(blob))
    open(out_path, "wb").write(blob)
    return len(blob)


if __name__ == "__main__":
    size = build(sys.argv[2:], sys.argv[1])
    print(f"font blob: {len(sys.argv) - 2} fonts, {size} bytes -> {sys.argv[1]}")
