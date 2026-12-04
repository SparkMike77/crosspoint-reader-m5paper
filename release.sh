#!/usr/bin/env bash
set -euo pipefail

# release.sh — Bump the patch version, build the M5Paper release firmware,
# commit, push, and publish a GitHub release.
#
# Usage: ./release.sh [optional commit message suffix]
# Env:   PIO=/path/to/pio      (default: pio)
#        PYTHON=/path/to/python (needs esptool; default: python)
#
# Release assets:
#   firmware.bin               app image; the on-device updater downloads this
#   fonts.bin                  OpenDyslexic font partition (0xC90000), USB flash only
#   bootloader.bin, partitions.bin
#   crosspoint-m5paper-full.bin  everything merged, flash at 0x0 for a first install

# PlatformIO prints non-ASCII marks; keep Windows consoles and log files from choking on them
export PYTHONIOENCODING=utf-8

PIO="${PIO:-pio}"
PYTHON="${PYTHON:-python}"
INI="platformio.ini"
ENV_NAME="m5paper_release"
OUT=".pio/build/$ENV_NAME"
REPO="SparkMike77/crosspoint-reader-m5paper"

# 1. Read current version and bump the patch number
CURRENT=$(sed -n 's/^version = //p' "$INI" | tr -d '\r')
if [[ -z "$CURRENT" ]]; then
  echo "ERROR: Could not read version from $INI"
  exit 1
fi
IFS='.' read -r MAJOR MINOR PATCH <<< "$CURRENT"
NEW_VERSION="${MAJOR}.${MINOR}.$((PATCH + 1))"
echo "==> Bumping version: $CURRENT -> $NEW_VERSION"
sed -i.bak "s/^version = .*/version = $NEW_VERSION/" "$INI" && rm -f "$INI.bak"

# 2. Build
echo "==> Building $ENV_NAME..."
"$PIO" run -e "$ENV_NAME"
for f in firmware.bin bootloader.bin partitions.bin fonts.bin; do
  [[ -f "$OUT/$f" ]] || { echo "ERROR: $OUT/$f not found"; exit 1; }
done

# 3. Merged image for first-time installs (offsets match partitions_m5paper.csv)
BOOT_APP0="$HOME/.platformio/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin"
FULL="$OUT/crosspoint-m5paper-full.bin"
echo "==> Merging full image..."
"$PYTHON" -m esptool --chip esp32 merge-bin -o "$FULL" \
  --flash-mode dio --flash-freq 40m --flash-size 16MB \
  0x1000 "$OUT/bootloader.bin" \
  0x8000 "$OUT/partitions.bin" \
  0xe000 "$BOOT_APP0" \
  0x10000 "$OUT/firmware.bin" \
  0xc90000 "$OUT/fonts.bin"

# 4. Commit the version bump and push
SUFFIX="${1:-}"
MSG="Release $NEW_VERSION"
[[ -n "$SUFFIX" ]] && MSG="$MSG — $SUFFIX"
git add "$INI"
git commit -m "$MSG"
git push origin master

# 5. Publish the release
NOTES="$(mktemp)"
cat > "$NOTES" <<EOF
CrossPoint Reader for the **original M5Stack M5Paper** (ESP32 + IT8951). Not for the M5Paper S3.

**First install (USB):** flash \`crosspoint-m5paper-full.bin\` at address 0x0, for example:
\`esptool --chip esp32 --port <PORT> write-flash 0x0 crosspoint-m5paper-full.bin\`

**Updating:** the reader's built-in updater (Settings, Wi-Fi) installs \`firmware.bin\`.
It does not rewrite the font partition (\`fonts.bin\`). Only a USB flash does.

See docs/m5paper-port.md for what differs from the Paper S3 port.
EOF
echo "==> Creating GitHub release $NEW_VERSION..."
gh release create "$NEW_VERSION" \
  "$OUT/firmware.bin" "$OUT/fonts.bin" "$OUT/bootloader.bin" "$OUT/partitions.bin" "$FULL" \
  --repo "$REPO" --target master \
  --title "CrossPoint M5Paper $NEW_VERSION" \
  --notes-file "$NOTES" --generate-notes
rm -f "$NOTES"

echo ""
echo "==> Done! https://github.com/$REPO/releases/tag/$NEW_VERSION"
