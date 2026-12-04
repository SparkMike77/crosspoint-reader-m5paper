#include "HalTouch.h"

#if CROSSPOINT_M5PAPER
// GT911 identity check logged at boot on the M5Paper
#include <lgfx/v1/platforms/common.hpp>
#endif

bool HalTouch::begin(int sda, int scl, int intPin, uint8_t addr) {
  if (_initialized) {
    return true;
  }

  auto cfg = touch.config();
  cfg.pin_sda = sda;
  cfg.pin_scl = scl;
  cfg.pin_int = intPin;
  cfg.i2c_port = 1;
  cfg.i2c_addr = addr;
  cfg.freq = 400000;
  cfg.x_min = 0;
  cfg.x_max = 539;
  cfg.y_min = 0;
  cfg.y_max = 959;
  cfg.offset_rotation = 1;
  cfg.bus_shared = false;
  touch.config(cfg);

  _initialized = touch.init();
  if (Serial) {
    Serial.printf("[%lu] HalTouch: GT911 touch %s\n", millis(), _initialized ? "OK" : "FAIL");
  }
#if CROSSPOINT_M5PAPER
  if (_initialized && Serial) {
    const auto used = touch.config();
    uint8_t reg[2] = {0x81, 0x40};
    uint8_t id[11] = {0};
    const bool ok = lgfx::i2c::transactionWriteRead(used.i2c_port, used.i2c_addr, reg, 2, id, 11, used.freq).has_value();
    Serial.printf("[%lu] HalTouch: GT911 addr=0x%02X id_read=%d id='%c%c%c%c' fw=0x%02X%02X range=%ux%u int=%d\n", millis(),
                  used.i2c_addr, ok, id[0], id[1], id[2], id[3], id[5], id[4], id[6] | (id[7] << 8),
                  id[8] | (id[9] << 8), digitalRead(intPin));
  }
#endif
  return _initialized;
}

bool HalTouch::update() {
  _touched = false;
  _numPoints = 0;

  if (!_initialized) return false;

  lgfx::touch_point_t points[5];
  _numPoints = touch.getTouchRaw(points, 5);

  if (_numPoints > 0) {
    _x = points[0].x;
    _y = points[0].y;
    _touched = true;
  }


  return _touched;
}
