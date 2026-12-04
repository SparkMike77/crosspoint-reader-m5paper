# Porting to the original M5Paper (ESP32)

This fork retargets the M5Paper S3 port to the **original M5Paper**: ESP32-D0WDQ6-V3,
16 MB flash, 8 MB PSRAM (4 MB directly mapped), IT8951 e-paper controller, GT911 touch,
3-way side wheel, microSD.

## Status

The app boots and runs on a real M5Paper (env `m5paper`). Display, SD card, touch (alignment
checked against known screen positions), side wheel, battery reading, and opening and reading
an EPUB all work.

Known gaps:
- **OpenDyslexic is loaded from flash into PSRAM** (`OPENDYSLEXIC_FROM_PARTITION`). With every
  font built in, read-only data is 4.14 MB, and the ESP32 maps at most 4 MB of flash as data
  (boot crash in `esp_mmu_map_init`). `scripts/m5paper_fonts.py` packs the OpenDyslexic headers
  into `fonts.bin`, which a normal upload writes to the `fonts` partition
  (`partitions_m5paper.csv`, 0xC90000). `src/PartitionFonts.cpp` copies it into PSRAM at boot
  (~0.8 MB, ~120 ms). An OTA update does not rewrite the partition. If it is missing,
  OpenDyslexic falls back to Bookerly.
- Confirmed by use: power on/off on battery, Wi-Fi, sleep screens (dark, cover; wheel-hold
  sleep and wheel wake on USB, full power-off on battery). Untested: OTA.
- The GT911 comes up at 0x14 or 0x5D depending on boot timing. The driver tries both.

## Verified on hardware

`bringup/it8951_probe/` is a standalone PlatformIO sketch. It talks to the IT8951 directly,
then draws through M5Unified/M5GFX. Its output on a real M5Paper:

```
PROBE chip=ESP32-D0WDQ6-V3 rev=301 psram=4194304 bytes flash=16777216 bytes
PROBE IT8951 panel=960x540 imgbuf=0x1236E0 fw='m5stack_v.0.1' lut='8M14T'
PROBE M5Unified board=7 (M5Paper=7) display=540x960
```

- The IT8951 is present and answers on SPI, with a 960x540 panel, the same resolution as the Paper S3.
- M5Unified auto-detects the board as `board_M5Paper` and M5GFX drives the IT8951.
- 4 MB of PSRAM is usable. That is enough for the 518 KB 8bpp framebuffer plus the two gray planes.

The S3 port's README lists its display as "(IT8951)". That is wrong: the Paper S3 has no
controller and is driven directly over a parallel bus by `EPD_Painter`, which is ESP32-S3 only
(see `PORTING_PLAN.md`). Only the original M5Paper has an IT8951.

## What carries over unchanged

- All of `src/activities`, `src/components`, the network features, and every non-HAL `lib/`.
  The S3 port already adapted these for 960x540 and touch.
- The touch UI built under `CROSSPOINT_PAPERS3` (88 guarded spots), because the M5Paper has the same GT911.
- `HalTouch`: same M5GFX `Touch_GT911` driver, with different pins.

## What changes

| Area | Paper S3 (now) | M5Paper (needed) |
|---|---|---|
| Build | `esp32-s3-devkitm-1`, OPI PSRAM, USB CDC | `esp32dev`, quad PSRAM + `-mfix-esp32-psram-cache-issue`, UART via CH9102 |
| HalDisplay | `EPD_Painter` paints an 8bpp buffer (0 white..3 black) | Pack to 4bpp and push through the IT8951 (M5GFX `Panel_IT8951`, or direct). Map FULL/HALF/FAST to GC16/GL16/DU. Partial-area updates are possible |
| SPI bus | SD has its own bus (CS 47) | **SD (CS 4) and the IT8951 (CS 15) share SCK 14 / MOSI 12 / MISO 13**, so the two need a shared lock |
| Touch | SDA 41, SCL 42, INT 48 | SDA 21, SCL 22, INT 36 |
| Input | Touch + power button | Touch + side wheel: up / down → page back / forward, short push → Confirm (on release), hold 1 s → sleep |
| Power | GPIO 44 power-off pulse, battery ADC GPIO 3 | GPIO 2 main-power hold (low = off), GPIO 5 ext power, GPIO 23 EPD power, battery ADC GPIO 35 |
| HalSystem | Xtensa panic handler | Same architecture, so it should carry over |
| OTA | Pulls Paper S3 release binaries | Must point at this repo's releases |

## Build notes

Use PlatformIO's own `~/.platformio/penv/Scripts/pio.exe`. A `pio` installed into a different
Python fails in the espressif32 builder with a `littlefs` import error.
