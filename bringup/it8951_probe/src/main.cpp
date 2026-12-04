// IT8951 probe for the original M5Paper.
// Step 1: talk to the IT8951 directly over SPI and read its device info
//         (panel size, framebuffer address, firmware + LUT version strings).
// Step 2: release the bus, start M5Unified, report the detected board and
//         draw a test screen through M5GFX.
#include <Arduino.h>
#include <SPI.h>
#include <M5Unified.h>

// M5Paper pins (M5EPD library)
static constexpr int PIN_MAIN_PWR = 2;   // hold main power on
static constexpr int PIN_EXT_PWR = 5;
static constexpr int PIN_EPD_PWR = 23;   // IT8951 power enable
static constexpr int PIN_SCK = 14;
static constexpr int PIN_MOSI = 12;
static constexpr int PIN_MISO = 13;
static constexpr int PIN_CS = 15;
static constexpr int PIN_BUSY = 27;      // HRDY: high = ready
static constexpr int PIN_SD_CS = 4;      // SD card shares this SPI bus

static SPISettings itSpi(10000000, MSBFIRST, SPI_MODE0);

static bool waitReady(uint32_t timeoutMs = 3000) {
  uint32_t t0 = millis();
  while (!digitalRead(PIN_BUSY)) {
    if (millis() - t0 > timeoutMs) return false;
    delay(1);
  }
  return true;
}

static bool writeCmd(uint16_t cmd) {
  if (!waitReady()) return false;
  SPI.beginTransaction(itSpi);
  digitalWrite(PIN_CS, LOW);
  SPI.transfer16(0x6000);  // command preamble
  if (!waitReady()) { digitalWrite(PIN_CS, HIGH); SPI.endTransaction(); return false; }
  SPI.transfer16(cmd);
  digitalWrite(PIN_CS, HIGH);
  SPI.endTransaction();
  return true;
}

static bool readWords(uint16_t* buf, size_t n) {
  if (!waitReady()) return false;
  SPI.beginTransaction(itSpi);
  digitalWrite(PIN_CS, LOW);
  SPI.transfer16(0x1000);  // read preamble
  if (!waitReady()) { digitalWrite(PIN_CS, HIGH); SPI.endTransaction(); return false; }
  SPI.transfer16(0);       // dummy
  if (!waitReady()) { digitalWrite(PIN_CS, HIGH); SPI.endTransaction(); return false; }
  for (size_t i = 0; i < n; i++) buf[i] = SPI.transfer16(0);
  digitalWrite(PIN_CS, HIGH);
  SPI.endTransaction();
  return true;
}

static void wordsToStr(const uint16_t* w, size_t n, char* out) {
  size_t k = 0;
  for (size_t i = 0; i < n; i++) {
    char hi = w[i] >> 8, lo = w[i] & 0xFF;
    if (hi) out[k++] = hi;
    if (lo) out[k++] = lo;
  }
  out[k] = 0;
}

static String probeResult;

static void probeIT8951() {
  pinMode(PIN_MAIN_PWR, OUTPUT); digitalWrite(PIN_MAIN_PWR, HIGH);
  pinMode(PIN_EXT_PWR, OUTPUT);  digitalWrite(PIN_EXT_PWR, HIGH);
  pinMode(PIN_EPD_PWR, OUTPUT);  digitalWrite(PIN_EPD_PWR, HIGH);
  pinMode(PIN_SD_CS, OUTPUT);    digitalWrite(PIN_SD_CS, HIGH);
  pinMode(PIN_CS, OUTPUT);       digitalWrite(PIN_CS, HIGH);
  pinMode(PIN_BUSY, INPUT);
  delay(1000);  // IT8951 boot

  SPI.begin(PIN_SCK, PIN_MISO, PIN_MOSI, -1);

  Serial.printf("PROBE busy pin after power-up: %d\n", digitalRead(PIN_BUSY));
  uint16_t info[20] = {0};
  if (!writeCmd(0x0302) || !readWords(info, 20)) {
    probeResult = "IT8951: NO RESPONSE (busy timeout)";
    Serial.println("PROBE " + probeResult);
    SPI.end();
    return;
  }
  char fw[17], lut[17];
  wordsToStr(&info[4], 8, fw);
  wordsToStr(&info[12], 8, lut);
  uint32_t addr = info[2] | ((uint32_t)info[3] << 16);
  Serial.printf("PROBE IT8951 panel=%ux%u imgbuf=0x%06lX fw='%s' lut='%s'\n", info[0], info[1],
                (unsigned long)addr, fw, lut);
  probeResult = String("IT8951 ") + info[0] + "x" + info[1] + " fw=" + fw + " lut=" + lut;
  SPI.end();
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\nPROBE start");
  Serial.printf("PROBE chip=%s rev=%d psram=%u bytes flash=%u bytes\n", ESP.getChipModel(), ESP.getChipRevision(),
                ESP.getPsramSize(), ESP.getFlashChipSize());

  probeIT8951();

  auto cfg = M5.config();
  M5.begin(cfg);
  Serial.printf("PROBE M5Unified board=%d (M5Paper=%d) display=%dx%d\n", (int)M5.getBoard(),
                (int)m5::board_t::board_M5Paper, M5.Display.width(), M5.Display.height());

  M5.Display.setRotation(1);
  M5.Display.setEpdMode(epd_mode_t::epd_quality);
  M5.Display.fillScreen(TFT_WHITE);
  M5.Display.setTextColor(TFT_BLACK, TFT_WHITE);
  M5.Display.setTextSize(3);
  M5.Display.setCursor(20, 20);
  M5.Display.println("CrossPoint M5Paper bring-up");
  M5.Display.setTextSize(2);
  M5.Display.println();
  M5.Display.println(probeResult);
  M5.Display.printf("Board id %d, display %dx%d\n", (int)M5.getBoard(), M5.Display.width(), M5.Display.height());
  for (int i = 0; i < 16; i++) {
    uint8_t g = 255 - i * 17;
    M5.Display.fillRect(20 + i * 56, 300, 56, 120, M5.Display.color888(g, g, g));
  }
  M5.Display.display();
  Serial.println("PROBE done");
}

void loop() {
  M5.update();
  if (M5.BtnA.wasPressed() || M5.BtnB.wasPressed() || M5.BtnC.wasPressed())
    Serial.printf("PROBE button A=%d B=%d C=%d\n", M5.BtnA.isPressed(), M5.BtnB.isPressed(), M5.BtnC.isPressed());
  auto t = M5.Touch.getDetail();
  if (t.wasPressed()) Serial.printf("PROBE touch %d,%d\n", t.x, t.y);
  delay(10);
}
