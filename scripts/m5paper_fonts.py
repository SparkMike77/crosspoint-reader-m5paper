"""
PlatformIO pre-build script for the original M5Paper: packs the OpenDyslexic
headers into a font blob and adds it to the upload at the 'fonts' partition.

See scripts/build_font_blob.py for the blob format.
"""

import os
import sys

Import("env")  # noqa: F821  (provided by PlatformIO)

FONTS_OFFSET = "0xc90000"  # 'fonts' partition in partitions_m5paper.csv

project_dir = env["PROJECT_DIR"]  # noqa: F821
sys.path.insert(0, os.path.join(project_dir, "scripts"))
from build_font_blob import build  # noqa: E402

font_dir = os.path.join(project_dir, "lib", "EpdFont", "builtinFonts")
headers = [
    os.path.join(font_dir, f"opendyslexic_{size}_{style}.h")
    for size in (8, 10, 12, 14)
    for style in ("regular", "bold", "italic", "bolditalic")
]

build_dir = env.subst("$BUILD_DIR")  # noqa: F821
os.makedirs(build_dir, exist_ok=True)
blob_path = os.path.join(build_dir, "fonts.bin")
size = build(headers, blob_path)
print(f"[m5paper_fonts] {len(headers)} fonts, {size} bytes -> {blob_path} @ {FONTS_OFFSET}")

env.Append(FLASH_EXTRA_IMAGES=[(FONTS_OFFSET, blob_path)])  # noqa: F821
