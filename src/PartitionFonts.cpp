#include "PartitionFonts.h"

#include <Arduino.h>

#if CROSSPOINT_M5PAPER

#include <Logging.h>
#include <esp_heap_caps.h>
#include <esp_partition.h>

#include <cstring>
#include <vector>

namespace {

static_assert(sizeof(EpdGlyph) == 16, "EpdGlyph layout must match build_font_blob.py");
static_assert(sizeof(EpdFontGroup) == 20, "EpdFontGroup layout must match build_font_blob.py");
static_assert(sizeof(EpdUnicodeInterval) == 12, "EpdUnicodeInterval layout must match build_font_blob.py");
static_assert(sizeof(EpdKernClassEntry) == 3, "EpdKernClassEntry layout must match build_font_blob.py");
static_assert(sizeof(EpdLigaturePair) == 8, "EpdLigaturePair layout must match build_font_blob.py");

constexpr uint32_t VERSION = 1;

struct __attribute__((packed)) BlobHeader {
  char magic[4];
  uint32_t version;
  uint32_t fontCount;
  uint32_t totalSize;
};

struct __attribute__((packed)) ArrayRef {
  uint32_t offset;
  uint32_t size;
};

// Mirrors ENTRY_FORMAT in scripts/build_font_blob.py
struct __attribute__((packed)) FontEntry {
  char name[32];
  uint32_t intervalCount;
  uint8_t advanceY;
  uint8_t pad0[3];
  int32_t ascender;
  int32_t descender;
  uint8_t is2Bit;
  uint8_t pad1;
  uint16_t groupCount;
  uint16_t kernLeftEntryCount;
  uint16_t kernRightEntryCount;
  uint8_t kernLeftClassCount;
  uint8_t kernRightClassCount;
  uint32_t ligaturePairCount;
  ArrayRef bitmap, glyph, intervals, groups, glyphToGroup, kernLeft, kernRight, kernMatrix, ligatures;
};
static_assert(sizeof(FontEntry) == 134, "FontEntry must match build_font_blob.py");

struct LoadedFont {
  char name[32];
  EpdFontData data;
};

uint8_t* blob = nullptr;
std::vector<LoadedFont> fonts;

template <typename T>
const T* ptr(const ArrayRef& ref, uint32_t total) {
  if (ref.size == 0 || ref.offset + ref.size > total) return nullptr;
  return reinterpret_cast<const T*>(blob + ref.offset);
}

}  // namespace

namespace PartitionFonts {

bool load() {
  if (blob) return true;
  const esp_partition_t* part =
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "fonts");
  if (!part) {
    LOG_ERR("FONTS", "No 'fonts' partition");
    return false;
  }
  BlobHeader header;
  if (esp_partition_read(part, 0, &header, sizeof(header)) != ESP_OK || memcmp(header.magic, "CPFB", 4) != 0 ||
      header.version != VERSION || header.totalSize > part->size || header.fontCount == 0) {
    LOG_ERR("FONTS", "Font partition is empty or invalid (flash it with a full upload)");
    return false;
  }

  const uint32_t start = millis();
  blob = static_cast<uint8_t*>(heap_caps_malloc(header.totalSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!blob) {
    LOG_ERR("FONTS", "No PSRAM for %u bytes of fonts", header.totalSize);
    return false;
  }
  if (esp_partition_read(part, 0, blob, header.totalSize) != ESP_OK) {
    LOG_ERR("FONTS", "Font partition read failed");
    heap_caps_free(blob);
    blob = nullptr;
    return false;
  }

  const uint32_t total = header.totalSize;
  const auto* entries = reinterpret_cast<const FontEntry*>(blob + sizeof(BlobHeader));
  fonts.reserve(header.fontCount);
  for (uint32_t i = 0; i < header.fontCount; i++) {
    FontEntry e;
    memcpy(&e, &entries[i], sizeof(e));
    LoadedFont f{};
    memcpy(f.name, e.name, sizeof(f.name));
    f.name[sizeof(f.name) - 1] = '\0';
    f.data.bitmap = ptr<uint8_t>(e.bitmap, total);
    f.data.glyph = ptr<EpdGlyph>(e.glyph, total);
    f.data.intervals = ptr<EpdUnicodeInterval>(e.intervals, total);
    f.data.intervalCount = e.intervalCount;
    f.data.advanceY = e.advanceY;
    f.data.ascender = e.ascender;
    f.data.descender = e.descender;
    f.data.is2Bit = e.is2Bit != 0;
    f.data.groups = ptr<EpdFontGroup>(e.groups, total);
    f.data.groupCount = e.groupCount;
    f.data.glyphToGroup = ptr<uint16_t>(e.glyphToGroup, total);
    f.data.kernLeftClasses = ptr<EpdKernClassEntry>(e.kernLeft, total);
    f.data.kernRightClasses = ptr<EpdKernClassEntry>(e.kernRight, total);
    f.data.kernMatrix = ptr<int8_t>(e.kernMatrix, total);
    f.data.kernLeftEntryCount = e.kernLeftEntryCount;
    f.data.kernRightEntryCount = e.kernRightEntryCount;
    f.data.kernLeftClassCount = e.kernLeftClassCount;
    f.data.kernRightClassCount = e.kernRightClassCount;
    f.data.ligaturePairs = ptr<EpdLigaturePair>(e.ligatures, total);
    f.data.ligaturePairCount = e.ligaturePairCount;
    if (!f.data.bitmap || !f.data.glyph || !f.data.intervals) {
      LOG_ERR("FONTS", "Font %s has missing arrays, skipped", f.name);
      continue;
    }
    fonts.push_back(f);
  }
  LOG_INF("FONTS", "Loaded %u fonts (%u bytes) from flash into PSRAM in %lu ms", (unsigned)fonts.size(), total,
          millis() - start);
  return !fonts.empty();
}

bool loaded() { return !fonts.empty(); }

const EpdFontData* find(const char* name) {
  for (const auto& f : fonts) {
    if (strcmp(f.name, name) == 0) return &f.data;
  }
  return nullptr;
}

}  // namespace PartitionFonts

#else

namespace PartitionFonts {
bool load() { return false; }
bool loaded() { return false; }
const EpdFontData* find(const char*) { return nullptr; }
}  // namespace PartitionFonts

#endif
