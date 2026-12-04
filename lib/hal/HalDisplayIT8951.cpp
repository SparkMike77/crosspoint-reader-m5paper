// HalDisplay for the original M5Paper: IT8951 e-paper controller over SPI.
//
// The app renders into the same 8bpp framebuffer the Paper S3 port uses
// (960x540, 0 = white .. 3 = black). On display, changed rows are packed to
// 4bpp, loaded into the IT8951's image memory, and only the changed rectangle
// is refreshed.
//
// The SD card shares this SPI bus (SCK 14 / MOSI 12 / MISO 13). Both drivers
// use the global Arduino `SPI` object, whose beginTransaction() holds the bus
// lock, so every IT8951 exchange below is one transaction with CS 15 low only
// inside it.
//
// Protocol reference: M5GFX Panel_IT8951 (MIT licence).
#if CROSSPOINT_M5PAPER

#include <HalDisplay.h>
#include <Logging.h>
#include <SPI.h>

#include <cstring>

namespace {

constexpr int PIN_CS = 15;
constexpr int PIN_BUSY = 27;  // HRDY: high = ready
constexpr int PIN_EPD_PWR = 23;

// Image load rotation. 0 = framebuffer row 0 at the panel's native top edge.
#ifndef M5PAPER_IT8951_ROTATION
#define M5PAPER_IT8951_ROTATION 0
#endif

constexpr uint16_t CMD_SYS_RUN = 0x0001;
constexpr uint16_t CMD_SLEEP = 0x0003;
constexpr uint16_t CMD_REG_RD = 0x0010;
constexpr uint16_t CMD_REG_WR = 0x0011;
constexpr uint16_t CMD_LD_IMG_AREA = 0x0021;
constexpr uint16_t CMD_LD_IMG_END = 0x0022;
constexpr uint16_t CMD_DPY_BUF_AREA = 0x0037;
constexpr uint16_t CMD_VCOM = 0x0039;
constexpr uint16_t CMD_GET_DEV_INFO = 0x0302;

constexpr uint16_t REG_I80CPCR = 0x0004;
constexpr uint16_t REG_LISAR = 0x0208;
constexpr uint16_t REG_LUTAFSR = 0x1224;

constexpr uint16_t MODE_INIT = 0;
constexpr uint16_t MODE_DU = 1;
constexpr uint16_t MODE_GC16 = 2;
constexpr uint16_t MODE_GL16 = 3;

constexpr uint32_t DEFAULT_IMG_ADDR = 0x001236E0;

const SPISettings writeSpi(20000000, MSBFIRST, SPI_MODE0);
const SPISettings readSpi(10000000, MSBFIRST, SPI_MODE0);

uint32_t imgAddr = DEFAULT_IMG_ADDR;
bool ready = false;

bool waitBusy(uint32_t timeoutMs = 3000) {
  const uint32_t start = millis();
  while (!digitalRead(PIN_BUSY)) {
    if (millis() - start > timeoutMs) return false;
    delayMicroseconds(20);
  }
  return true;
}

// One CS-low burst: preamble, then words, waiting on HRDY before each word.
bool burst(uint16_t preamble, const uint16_t* words, size_t n) {
  if (!waitBusy()) return false;
  SPI.beginTransaction(writeSpi);
  digitalWrite(PIN_CS, LOW);
  SPI.transfer16(preamble);
  bool ok = true;
  for (size_t i = 0; i < n && ok; i++) {
    ok = waitBusy();
    if (ok) SPI.transfer16(words[i]);
  }
  digitalWrite(PIN_CS, HIGH);
  SPI.endTransaction();
  return ok;
}

bool command(uint16_t cmd) { return burst(0x6000, &cmd, 1); }
bool writeWords(const uint16_t* words, size_t n) { return burst(0x0000, words, n); }
bool writeWord(uint16_t w) { return writeWords(&w, 1); }
bool commandArgs(uint16_t cmd, const uint16_t* args, size_t n) { return command(cmd) && writeWords(args, n); }

bool readWords(uint16_t* out, size_t n) {
  if (!waitBusy()) return false;
  SPI.beginTransaction(readSpi);
  digitalWrite(PIN_CS, LOW);
  SPI.transfer16(0x1000);
  bool ok = waitBusy();
  if (ok) {
    SPI.transfer16(0);  // dummy
    ok = waitBusy();
  }
  for (size_t i = 0; i < n && ok; i++) out[i] = SPI.transfer16(0);
  digitalWrite(PIN_CS, HIGH);
  SPI.endTransaction();
  return ok;
}

bool writeReg(uint16_t reg, uint16_t value) { return command(CMD_REG_WR) && writeWord(reg) && writeWord(value); }

bool readReg(uint16_t reg, uint16_t* value) { return command(CMD_REG_RD) && writeWord(reg) && readWords(value, 1); }

// Wait until every LUT engine is idle, so the image memory can be rewritten.
void waitDisplayIdle(uint32_t timeoutMs = 3000) {
  const uint32_t start = millis();
  uint16_t status = 1;
  while (millis() - start < timeoutMs) {
    if (!readReg(REG_LUTAFSR, &status)) return;
    if (status == 0 || status == 0xFFFF) return;
    delay(2);
  }
  LOG_ERR("EPD", "IT8951 still busy after %lu ms", (unsigned long)timeoutMs);
}

inline uint8_t toNibble(uint8_t v) {
  // 8bpp framebuffer 0 (white) .. 3 (black) -> IT8951 4bpp 0xF (white) .. 0x0 (black)
  if (v > 3) v = 3;
  return 15 - v * 5;
}

}  // namespace

HalDisplay::HalDisplay() : frameBuffer(nullptr) {}

HalDisplay::~HalDisplay() {
  freeGrayscaleBuffers();
  if (frameBuffer) heap_caps_free(frameBuffer);
  if (shadow) heap_caps_free(shadow);
  frameBuffer = nullptr;
  shadow = nullptr;
}

void HalDisplay::freeGrayscaleBuffers() {
  if (grayLsbBuffer) heap_caps_free(grayLsbBuffer);
  if (grayMsbBuffer) heap_caps_free(grayMsbBuffer);
  grayLsbBuffer = nullptr;
  grayMsbBuffer = nullptr;
}

void HalDisplay::begin() {
  frameBuffer = static_cast<uint8_t*>(heap_caps_malloc(BUFFER_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  // Packed 4bpp copy of what is in IT8951 image memory, for change detection.
  shadow = static_cast<uint8_t*>(heap_caps_malloc(BUFFER_SIZE / 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (frameBuffer) memset(frameBuffer, 0, BUFFER_SIZE);

  pinMode(PIN_CS, OUTPUT);
  digitalWrite(PIN_CS, HIGH);
  pinMode(PIN_BUSY, INPUT_PULLUP);
  pinMode(PIN_EPD_PWR, OUTPUT);
  if (!digitalRead(PIN_EPD_PWR)) {
    digitalWrite(PIN_EPD_PWR, HIGH);
    delay(500);  // IT8951 boot after power-up
  }

  uint16_t info[20] = {0};
  if (command(CMD_GET_DEV_INFO) && readWords(info, 20)) {
    const uint32_t addr = info[2] | (static_cast<uint32_t>(info[3]) << 16);
    if (addr != 0 && addr != 0xFFFFFFFF) imgAddr = addr;
    ready = info[0] == DISPLAY_WIDTH && info[1] == DISPLAY_HEIGHT;
    LOG_INF("EPD", "IT8951 panel %ux%u, image buffer 0x%06lX", info[0], info[1], (unsigned long)imgAddr);
  }
  if (!ready) {
    LOG_ERR("EPD", "IT8951 not responding or unexpected panel size");
  } else {
    command(CMD_SYS_RUN);
    writeReg(REG_I80CPCR, 0x0001);  // packed writes
    writeReg(REG_LISAR + 2, imgAddr >> 16);
    writeReg(REG_LISAR, imgAddr & 0xFFFF);
    uint16_t vcom = 0;
    if (command(CMD_VCOM) && writeWord(0x0000) && readWords(&vcom, 1)) LOG_INF("EPD", "IT8951 VCOM %u mV", vcom);
  }

  // Clear the panel to white with the INIT waveform (removes the old image).
  if (ready && frameBuffer && shadow) {
    memset(shadow, 0x00, BUFFER_SIZE / 2);  // force a full load
    pushFrame(MODE_INIT, true);
  }

  if (Serial)
    Serial.printf("[%lu] HalDisplay: begin() - framebuffer %s, IT8951 %s\n", millis(), frameBuffer ? "OK" : "FAIL",
                  ready ? "OK" : "FAIL");
}

// Pack the framebuffer, load the changed rows into the IT8951 and refresh
// that rectangle with the given waveform. `full` refreshes the whole panel.
void HalDisplay::pushFrame(uint16_t mode, bool full) {
  if (!ready || !frameBuffer || !shadow) return;

  constexpr uint16_t rowBytes = DISPLAY_WIDTH / 2;
  uint8_t row[rowBytes];

  // Find the changed rows/columns (in 4-pixel units, the IT8951's granularity).
  int top = -1, bottom = -1, left = DISPLAY_WIDTH, right = -1;
  for (uint16_t y = 0; y < DISPLAY_HEIGHT; y++) {
    const uint8_t* src = frameBuffer + static_cast<uint32_t>(y) * DISPLAY_WIDTH;
    const uint8_t* old = shadow + static_cast<uint32_t>(y) * rowBytes;
    for (uint16_t b = 0; b < rowBytes; b++) {
      const uint8_t packed = (toNibble(src[b * 2]) << 4) | toNibble(src[b * 2 + 1]);
      if (packed != old[b]) {
        if (top < 0) top = y;
        bottom = y;
        if (b * 2 < left) left = b * 2;
        if (b * 2 + 1 > right) right = b * 2 + 1;
      }
    }
  }
  if (full) {
    top = 0;
    bottom = DISPLAY_HEIGHT - 1;
    left = 0;
    right = DISPLAY_WIDTH - 1;
  }
  if (top < 0) return;  // nothing changed

  left &= ~3;
  right |= 3;
  if (right >= DISPLAY_WIDTH) right = DISPLAY_WIDTH - 1;
  const uint16_t x = left, y = top;
  const uint16_t w = right - left + 1, h = bottom - top + 1;

  // The image memory is shared with the running update: wait for it to finish.
  waitDisplayIdle();

  const uint16_t area[5] = {static_cast<uint16_t>(1 << 8 | 2 << 4 | M5PAPER_IT8951_ROTATION), x, y, w, h};
  if (!commandArgs(CMD_LD_IMG_AREA, area, 5) || !waitBusy()) {
    LOG_ERR("EPD", "IT8951 image load failed");
    return;
  }

  SPI.beginTransaction(writeSpi);
  digitalWrite(PIN_CS, LOW);
  SPI.transfer16(0x0000);
  for (uint16_t r = 0; r < h; r++) {
    const uint32_t yy = y + r;
    const uint8_t* src = frameBuffer + yy * DISPLAY_WIDTH + x;
    uint8_t* dst = shadow + yy * rowBytes + x / 2;
    for (uint16_t b = 0; b < w / 2; b++) row[b] = (toNibble(src[b * 2]) << 4) | toNibble(src[b * 2 + 1]);
    memcpy(dst, row, w / 2);
    SPI.writeBytes(row, w / 2);
  }
  digitalWrite(PIN_CS, HIGH);
  SPI.endTransaction();
  command(CMD_LD_IMG_END);

  const uint16_t dpy[7] = {x, y, w, h, mode, static_cast<uint16_t>(imgAddr & 0xFFFF),
                           static_cast<uint16_t>(imgAddr >> 16)};
  commandArgs(CMD_DPY_BUF_AREA, dpy, 7);
}

void HalDisplay::clearScreen(uint8_t color) const {
  if (!frameBuffer) return;
  memset(frameBuffer, (color == 0xFF) ? 0 : 3, BUFFER_SIZE);
}

void HalDisplay::drawImage(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                           bool fromProgmem) const {
  if (!frameBuffer) return;
  const uint16_t imageWidthBytes = w / 8;
  for (uint16_t row = 0; row < h; row++) {
    const uint16_t destY = y + row;
    if (destY >= DISPLAY_HEIGHT) break;
    const uint32_t destRowStart = destY * DISPLAY_WIDTH + x;
    const uint16_t srcOffset = row * imageWidthBytes;
    for (uint16_t col = 0; col < imageWidthBytes; col++) {
      if (x + col * 8 >= DISPLAY_WIDTH) break;
      uint8_t srcByte = fromProgmem ? pgm_read_byte(&imageData[srcOffset + col]) : imageData[srcOffset + col];
      uint32_t dstIdx = destRowStart + col * 8;
      for (int bit = 7; bit >= 0; bit--) {
        if (dstIdx < BUFFER_SIZE) frameBuffer[dstIdx] = (srcByte & (1 << bit)) ? 0 : 3;
        dstIdx++;
      }
    }
  }
}

void HalDisplay::drawImageTransparent(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                                      bool fromProgmem) const {
  if (!frameBuffer) return;
  const uint16_t imageWidthBytes = w / 8;
  for (uint16_t row = 0; row < h; row++) {
    const uint16_t destY = y + row;
    if (destY >= DISPLAY_HEIGHT) break;
    const uint32_t destRowStart = destY * DISPLAY_WIDTH + x;
    const uint16_t srcOffset = row * imageWidthBytes;
    for (uint16_t col = 0; col < imageWidthBytes; col++) {
      if (x + col * 8 >= DISPLAY_WIDTH) break;
      uint8_t srcByte = fromProgmem ? pgm_read_byte(&imageData[srcOffset + col]) : imageData[srcOffset + col];
      uint32_t dstIdx = destRowStart + col * 8;
      for (int bit = 7; bit >= 0; bit--) {
        if (dstIdx < BUFFER_SIZE && !(srcByte & (1 << bit))) frameBuffer[dstIdx] = 3;
        dstIdx++;
      }
    }
  }
}

void HalDisplay::displayBuffer(RefreshMode mode, bool /*turnOffScreen*/) {
  switch (mode) {
    case FULL_REFRESH:
      pushFrame(MODE_GC16, true);  // flashing full refresh, clears ghosting
      break;
    case HALF_REFRESH:
      pushFrame(MODE_GL16, false);
      break;
    case FAST_REFRESH:
    default:
      pushFrame(MODE_DU, false);  // black/white only, ~260 ms
      break;
  }
}

void HalDisplay::refreshDisplay(RefreshMode mode, bool turnOffScreen) { displayBuffer(mode, turnOffScreen); }

void HalDisplay::deepSleep() {
  if (!ready) return;
  waitDisplayIdle();
  command(CMD_SLEEP);
  ready = false;
}

uint8_t* HalDisplay::getFrameBuffer() const { return frameBuffer; }

void HalDisplay::copyGrayscaleBuffers(const uint8_t* lsbBuffer, const uint8_t* msbBuffer) {
  copyGrayscaleLsbBuffers(lsbBuffer);
  copyGrayscaleMsbBuffers(msbBuffer);
}

static uint8_t* copyPlane(uint8_t*& dst, const uint8_t* src) {
  if (!src) return dst;
  if (!dst) dst = static_cast<uint8_t*>(heap_caps_malloc(HalDisplay::BUFFER_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (dst) memcpy(dst, src, HalDisplay::BUFFER_SIZE);
  return dst;
}

void HalDisplay::copyGrayscaleLsbBuffers(const uint8_t* lsbBuffer) { copyPlane(grayLsbBuffer, lsbBuffer); }

void HalDisplay::copyGrayscaleMsbBuffers(const uint8_t* msbBuffer) { copyPlane(grayMsbBuffer, msbBuffer); }

void HalDisplay::cleanupGrayscaleBuffers(const uint8_t* /*bwBuffer*/) {}

void HalDisplay::displayGrayBuffer(bool /*turnOffScreen*/) {
  if (!grayLsbBuffer || !grayMsbBuffer || !frameBuffer) return;
  // Same plane combination as the Paper S3 driver: two 1-bit planes -> 4 levels.
  for (uint32_t i = 0; i < BUFFER_SIZE; i++) {
    const uint8_t lsb = grayLsbBuffer[i] == 0 ? 1 : 0;
    const uint8_t msb = grayMsbBuffer[i] == 0 ? 1 : 0;
    frameBuffer[i] = 3 - ((msb << 1) | lsb);
  }
  pushFrame(MODE_GL16, false);
  freeGrayscaleBuffers();
}

#endif  // CROSSPOINT_M5PAPER
