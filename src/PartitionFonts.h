#pragma once

// Fonts stored in the 'fonts' flash partition and loaded into PSRAM at boot
// (original M5Paper: keeps them out of the ESP32's 4 MB mapped-flash window).
// Blob format: scripts/build_font_blob.py

#include <EpdFontData.h>

namespace PartitionFonts {

// Read the partition into PSRAM. Returns false if it is missing or invalid.
bool load();

// True after a successful load().
bool loaded();

// Font by its generated name (e.g. "opendyslexic_10_bold"), or nullptr.
const EpdFontData* find(const char* name);

}  // namespace PartitionFonts
