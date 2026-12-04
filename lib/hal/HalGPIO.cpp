#include <HalGPIO.h>
#include <Logging.h>
#include <SPI.h>

// Touch zones in LOGICAL portrait coordinates (540 wide x 960 tall).
// The physical display is 960x540 landscape; GfxRenderer rotates to portrait.
// GT911 on M5PaperS3 reports in portrait: x[0-539], y[0-959].
static constexpr int16_t PORT_W = 540;
static constexpr int16_t PORT_H = 960;

static void getLogicalDimensions(uint8_t orientation, int16_t* outWidth, int16_t* outHeight) {
  switch (orientation) {
    case 1:  // LandscapeClockwise
    case 3:  // LandscapeCounterClockwise
      *outWidth = PORT_H;
      *outHeight = PORT_W;
      break;
    case 0:  // Portrait
    case 2:  // PortraitInverted
    default:
      *outWidth = PORT_W;
      *outHeight = PORT_H;
      break;
  }
}

void HalGPIO::transformTouchPoint(int16_t rawX, int16_t rawY, int16_t* outX, int16_t* outY) const {
  switch (touchOrientation) {
    case 1:  // LandscapeClockwise
      *outX = PORT_H - 1 - rawY;
      *outY = rawX;
      break;
    case 2:  // PortraitInverted
      *outX = PORT_W - 1 - rawX;
      *outY = PORT_H - 1 - rawY;
      break;
    case 3:  // LandscapeCounterClockwise
      *outX = rawY;
      *outY = PORT_W - 1 - rawX;
      break;
    case 0:  // Portrait
    default:
      *outX = rawX;
      *outY = rawY;
      break;
  }
}

// 3-zone vertical split: each zone is 1/3 of screen width (180px)
static constexpr int16_t ZONE_LEFT_END = PORT_W / 3;         // 180
static constexpr int16_t ZONE_RIGHT_START = PORT_W * 2 / 3;  // 360

#if CROSSPOINT_M5PAPER
// Original M5Paper pins
static constexpr int M5PAPER_MAIN_PWR = 2;  // hold high to stay on when running on battery
static constexpr int M5PAPER_EPD_PWR = 23;
static constexpr int M5PAPER_EPD_CS = 15;   // IT8951 shares the SD card's SPI bus
static constexpr int M5PAPER_WHEEL_UP = 37;
static constexpr int M5PAPER_WHEEL_PUSH = 38;
static constexpr int M5PAPER_WHEEL_DOWN = 39;
static constexpr unsigned long WHEEL_DEBOUNCE_MS = 20;
static constexpr unsigned long WHEEL_HOLD_SLEEP_MS = 1000;  // hold the wheel this long to sleep
#endif

void HalGPIO::begin() {
#if CROSSPOINT_M5PAPER
  pinMode(M5PAPER_MAIN_PWR, OUTPUT);
  digitalWrite(M5PAPER_MAIN_PWR, HIGH);
  pinMode(M5PAPER_EPD_PWR, OUTPUT);
  digitalWrite(M5PAPER_EPD_PWR, HIGH);
  // Deselect both devices on the shared bus before either driver starts
  pinMode(M5PAPER_EPD_CS, OUTPUT);
  digitalWrite(M5PAPER_EPD_CS, HIGH);
  pinMode(PAPERS3_SD_CS, OUTPUT);
  digitalWrite(PAPERS3_SD_CS, HIGH);
  pinMode(M5PAPER_WHEEL_UP, INPUT);  // external pull-ups, active low
  pinMode(M5PAPER_WHEEL_PUSH, INPUT);
  pinMode(M5PAPER_WHEEL_DOWN, INPUT);
  SPI.begin(PAPERS3_SD_SCK, PAPERS3_SD_MISO, PAPERS3_SD_MOSI, -1);
  // GT911 on I2C (SDA=21, SCL=22, INT=36)
  if (!touch.begin(21, 22, 36, 0x14)) {  // driver also tries 0x5D
    LOG_ERR("GPIO", "GT911 touch init failed");
  }
#else
  // Initialize SD card SPI bus with PaperS3 pins
  SPI.begin(PAPERS3_SD_SCK, PAPERS3_SD_MISO, PAPERS3_SD_MOSI, PAPERS3_SD_CS);
  // Initialize GT911 touch on I2C1 (SDA=41, SCL=42, INT=48)
  if (!touch.begin(41, 42, 48, 0x14)) {
    LOG_ERR("GPIO", "GT911 touch init failed");
  }
#endif
}

#if CROSSPOINT_M5PAPER
// Side wheel (debounced):
//   up / down  -> BTN_UP / BTN_DOWN while held
//   push       -> BTN_CONFIRM for one update when released (a short press)
//   push held  -> BTN_POWER once held WHEEL_HOLD_SLEEP_MS (no CONFIRM on release)
// Returns the button bits; sets wheelSelect when a short push was released.
static uint16_t readWheel(bool& wheelSelect) {
  static uint16_t stable = 0, last = 0;
  static unsigned long changedAt = 0;
  static bool pushHeld = false, pushLong = false;
  static unsigned long pushSince = 0;
  constexpr uint16_t PUSH = 1 << 15;  // internal bit, never reported

  uint16_t raw = 0;
  if (!digitalRead(M5PAPER_WHEEL_UP)) raw |= 1 << HalGPIO::BTN_UP;
  if (!digitalRead(M5PAPER_WHEEL_PUSH)) raw |= PUSH;
  if (!digitalRead(M5PAPER_WHEEL_DOWN)) raw |= 1 << HalGPIO::BTN_DOWN;
  if (raw != last) {
    last = raw;
    changedAt = millis();
  } else if (millis() - changedAt >= WHEEL_DEBOUNCE_MS) {
    stable = raw;
  }

  uint16_t out = stable & ~PUSH;
  const bool push = stable & PUSH;
  if (push && !pushHeld) {
    pushHeld = true;
    pushLong = false;
    pushSince = millis();
  }
  if (push && millis() - pushSince >= WHEEL_HOLD_SLEEP_MS) pushLong = true;
  if (push && pushLong) out |= 1 << HalGPIO::BTN_POWER;
  if (!push && pushHeld) {
    pushHeld = false;
    if (!pushLong) {
      out |= 1 << HalGPIO::BTN_CONFIRM;
      wheelSelect = true;
    }
  }
  return out;
}
#endif

int16_t HalGPIO::getLastTouchX() const {
#if CROSSPOINT_M5PAPER
  if (positionFromWheel) return -1;  // the wheel selects the highlighted item, not the last touch
#endif
  int16_t logicalX = 0;
  int16_t logicalY = 0;
  transformTouchPoint(lastTouchX, lastTouchY, &logicalX, &logicalY);
  return logicalX;
}

int16_t HalGPIO::getLastTouchY() const {
#if CROSSPOINT_M5PAPER
  if (positionFromWheel) return -1;
#endif
  int16_t logicalX = 0;
  int16_t logicalY = 0;
  transformTouchPoint(lastTouchX, lastTouchY, &logicalX, &logicalY);
  return logicalY;
}

int HalGPIO::touchZoneToButton(int16_t touchX, int16_t touchY) const {
  // GT911 on M5PaperS3 reports portrait coordinates directly: x[0-539], y[0-959].
  int16_t logicalX = 0;
  int16_t logicalY = 0;
  transformTouchPoint(touchX, touchY, &logicalX, &logicalY);

  int16_t logicalW = 0;
  int16_t logicalH = 0;
  getLogicalDimensions(touchOrientation, &logicalW, &logicalH);

  if (logicalX < 0 || logicalX >= logicalW || logicalY < 0 || logicalY >= logicalH) return -1;

  // Footer nav bar: bottom footerHeight pixels are split into 4 equal tap zones
  // mapping to Back / Confirm / Up / Down (matches drawButtonHints layout)
  if (footerHeight > 0 && logicalY >= logicalH - footerHeight) {
    const int16_t quarter = logicalW / 4;
    if (logicalX < quarter) return BTN_BACK;
    if (logicalX < quarter * 2) return BTN_CONFIRM;
    if (logicalX < quarter * 3) return BTN_UP;
    return BTN_DOWN;
  }

  // Simple 3-zone vertical split across the content area
  const int16_t zoneLeftEnd = logicalW / 3;
  const int16_t zoneRightStart = logicalW * 2 / 3;
  if (logicalX < zoneLeftEnd) return BTN_LEFT;
  if (logicalX >= zoneRightStart) return BTN_RIGHT;
  return BTN_CONFIRM;
}

void HalGPIO::update() {
  previousState = currentState;
  currentState = 0;

  // During cooldown (after activity transition), drain touch events but don't act on them
  if (millis() < cooldownUntil) {
    touch.update();  // Drain pending touch reports
    touchActive = false;
    sawMultiTouch = false;
    return;
  }

  bool touching = touch.update();
  uint8_t numPoints = touch.getNumPoints();

  if (touching) {
    lastTouchX = touch.getX();
    lastTouchY = touch.getY();

    // Track multi-touch: if we ever see 2+ fingers during this sequence, remember it
    if (numPoints >= 2) {
      sawMultiTouch = true;
    }

    // Record start position on initial touch-down
    if (!touchActive) {
      touchActive = true;
      touchStartX = lastTouchX;
      touchStartY = lastTouchY;
    }

    // While finger is down, report the zone button as pressed (for held-time detection)
    int btn = touchZoneToButton(lastTouchX, lastTouchY);
    if (btn >= 0 && btn < HALGPIO_NUM_BUTTONS) {
      currentState |= (1 << btn);
    }
  } else if (touchActive) {
    // Finger just lifted — classify the gesture
    lastHeldTime = millis() - pressStartTime;
    touchActive = false;

    if (footerHeight > 0) {
      // Footer active (non-reader): no gestures — all touches are plain taps.
      // 2-finger and swipe are disabled; the footer buttons provide Back/Prev/Next.
      int btn = touchZoneToButton(touchStartX, touchStartY);
      if (btn >= 0 && btn < HALGPIO_NUM_BUTTONS) {
        currentState |= (1 << btn);
      }
      LOG_DBG("TOUCH", "tap at (%d,%d) btn=%d (footer mode)", touchStartX, touchStartY, btn);
    } else if (sawMultiTouch) {
      // 2-finger tap → BACK (reader only)
      currentState |= (1 << BTN_BACK);
      currentState |= (1 << BTN_TWO_FINGER);
      LOG_DBG("TOUCH", "2-finger tap -> BACK");
    } else {
      // Single finger: check for swipe vs tap (reader only)
      int16_t startLogicalX = 0;
      int16_t startLogicalY = 0;
      int16_t lastLogicalX = 0;
      int16_t lastLogicalY = 0;
      transformTouchPoint(touchStartX, touchStartY, &startLogicalX, &startLogicalY);
      transformTouchPoint(lastTouchX, lastTouchY, &lastLogicalX, &lastLogicalY);
      int16_t deltaY = lastLogicalY - startLogicalY;

      if (deltaY < -SWIPE_THRESHOLD) {
        // Swiped up (finger moved upward)
        currentState |= (1 << BTN_SWIPE_UP);
        currentState |= (1 << BTN_UP);
        LOG_DBG("TOUCH", "swipe up dy=%d", deltaY);
      } else if (deltaY > SWIPE_THRESHOLD) {
        // Swiped down (finger moved downward)
        currentState |= (1 << BTN_SWIPE_DOWN);
        currentState |= (1 << BTN_DOWN);
        LOG_DBG("TOUCH", "swipe down dy=%d", deltaY);
      } else {
        // Tap — map to zone based on touch-down position
        int btn = touchZoneToButton(touchStartX, touchStartY);
        if (btn >= 0 && btn < HALGPIO_NUM_BUTTONS) {
          currentState |= (1 << btn);
        }
        LOG_DBG("TOUCH", "tap at (%d,%d) btn=%d", touchStartX, touchStartY, btn);
      }
    }

    sawMultiTouch = false;
  }

#if CROSSPOINT_M5PAPER
  {
    bool wheelSelect = false;
    currentState |= readWheel(wheelSelect);
    if (wheelSelect) positionFromWheel = true;
    if (touchActive) positionFromWheel = false;
  }
#endif

  // Track press timing
  uint16_t newPresses = currentState & ~previousState;
  if (newPresses) {
    pressStartTime = millis();
    for (uint8_t i = 0; i < HALGPIO_NUM_BUTTONS; i++) {
      if (newPresses & (1 << i)) {
        lastPressedButton = i;
        break;
      }
    }
  }
}

void HalGPIO::clearState() {
  previousState = 0;
  currentState = 0;
  pressStartTime = 0;
  lastHeldTime = 0;
  touchActive = false;
  sawMultiTouch = false;
  cooldownUntil = millis() + 200;  // Suppress input for 200ms after activity transition
}

bool HalGPIO::isPressed(uint8_t buttonIndex) const {
  if (buttonIndex >= HALGPIO_NUM_BUTTONS) return false;
  return currentState & (1 << buttonIndex);
}

bool HalGPIO::wasPressed(uint8_t buttonIndex) const {
  if (buttonIndex >= HALGPIO_NUM_BUTTONS) return false;
  // Rising edge: pressed now but not before
  return (currentState & (1 << buttonIndex)) && !(previousState & (1 << buttonIndex));
}

bool HalGPIO::wasAnyPressed() const { return (currentState & ~previousState) != 0; }

bool HalGPIO::wasReleased(uint8_t buttonIndex) const {
  if (buttonIndex >= HALGPIO_NUM_BUTTONS) return false;
  // Falling edge: not pressed now but was before
  return !(currentState & (1 << buttonIndex)) && (previousState & (1 << buttonIndex));
}

bool HalGPIO::wasAnyReleased() const { return (previousState & ~currentState) != 0; }

unsigned long HalGPIO::getHeldTime() const {
  if (currentState == 0) return lastHeldTime;
  return millis() - pressStartTime;
}

bool HalGPIO::isUsbConnected() const {
  // With ARDUINO_USB_CDC_ON_BOOT=1, Serial is USB CDC.
  // operator bool() returns true when a USB host has connected (DTR asserted).
  // Serial.begin() must be called before this for reliable results.
  return Serial;
}

HalGPIO::WakeupReason HalGPIO::getWakeupReason() const {
  const bool usbConnected = isUsbConnected();
  const auto wakeupCause = esp_sleep_get_wakeup_cause();
  const auto resetReason = esp_reset_reason();

  if (wakeupCause == ESP_SLEEP_WAKEUP_EXT0 || wakeupCause == ESP_SLEEP_WAKEUP_EXT1 ||
      wakeupCause == ESP_SLEEP_WAKEUP_GPIO) {
    return WakeupReason::PowerButton;
  }
  if (wakeupCause == ESP_SLEEP_WAKEUP_UNDEFINED && resetReason == ESP_RST_POWERON && !usbConnected) {
    return WakeupReason::PowerButton;
  }
  // ESP32-S3: After flash, esptool hard-resets via RTS → ESP_RST_POWERON (not ESP_RST_UNKNOWN like ESP32-C3).
  // On M5PaperS3, the PMIC handles charging independently, so any cold boot with USB connected
  // should proceed to boot normally (treat as AfterFlash).
  if (wakeupCause == ESP_SLEEP_WAKEUP_UNDEFINED && usbConnected &&
      (resetReason == ESP_RST_UNKNOWN || resetReason == ESP_RST_POWERON)) {
    return WakeupReason::AfterFlash;
  }
  return WakeupReason::Other;
}