# JC3248W535EN basic set

Bare-metal ESP-IDF (C++) project for the **JC3248W535EN** board (ESP32-S3-WROOM-1):
a 3.5" 320x480 AXS15231B QSPI display with capacitive touch, a microSD slot and
an I2S audio amplifier. No Arduino core is involved — everything is written
directly against the ESP-IDF drivers, with small reusable C++ wrappers in `libs/`.

The project is a set of self-contained demos (graphics, touch, JPEG slideshow,
MJPEG playback, WAV/MP3 audio) that also serve as usage examples for the wrappers.

## Features

- **Framebuffer graphics** (`libs/GFX_FB.h`): RGB565, RGB888 and 4 bpp packed
  formats; pixels, lines, rectangles, ellipses, bitmap-font text and image blits;
  software rotation (0/90/180/270) on top of the panel's hardware rotation.
- **QSPI panel driver** (`libs/AXS15231B_QSPI.*`): SPI2 in quad mode at 40 MHz,
  full-screen refresh in 60-row DMA strips with two transfers in flight.
- **Capacitive touch** (AXS15231B over I2C), axis mapping follows the rotation.
- **SD card over SPI** (`libs/SDCARD.*`): FAT filesystem mounted at `/sdcard`,
  directory listing with a case-insensitive extension filter, text/binary helpers.
- **JPEG / MJPEG** (`libs/jpeg_helper.h`): decode with `esp_jpeg` straight into
  the framebuffer, landscape frames rotated on the fly, MJPEG played from a
  memory buffer at a requested FPS.
- **Audio** (`libs/audio/`): WAV and MP3 playback over I2S with volume control
  and pause/resume/stop from another task. See [libs/audio/README.md](libs/audio/README.md).

## Hardware

| Function | Peripheral | Pins (GPIO) |
|---|---|---|
| LCD QSPI | SPI2 | CS 45, PCLK 47, D0 21, D1 48, D2 40, D3 39 |
| LCD backlight | GPIO | 1 (plain on/off) |
| Touch | I2C0 | SDA 4, SCL 8, INT 3 (INT not used, polling) |
| SD card | SPI3 | MISO 13, MOSI 11, CLK 12, CS 10 |
| Audio | I2S0 | BCK 42, LRCK 2, DOUT 41 |

Panel: 320x480, RGB565 by default. The SD card uses SPI3 so it never shares a bus
with the display. Board schematics are in [`docs/`](docs/).

## Repository layout

```
.
├── main/                  application entry point and demo routines
│   ├── main.cpp           app_main(): picks and runs one demo
│   └── test_helper.*      text / draw / touch / gallery / videos / audio demos
├── libs/                  reusable C++ wrappers over ESP-IDF drivers
│   ├── AXS15231B_QSPI.*   QSPI panel driver + touch controller
│   ├── AXS15231B_QSPI_FB.h  panel driver combined with a framebuffer
│   ├── GFX_FB.h           generic CPU framebuffer drawing API
│   ├── Rotation.h         orientation enum
│   ├── jpeg_helper.h      JPEG / MJPEG decode-and-show helpers
│   ├── SDCARD.*           SD card over SPI + FAT file helpers
│   └── audio/             WAV / MP3 playback pipeline (own README)
├── fonts/                 bitmap fonts generated with FreeType + font structs
├── images/                sample RGB565 bitmaps as C arrays
├── docs/                  board schematics (JC3248W535 V1.0)
├── sdkconfig.defaults     board-specific Kconfig settings
└── CMakeLists.txt
```

`backup/` holds local scratch copies of older revisions and is git-ignored.

## Requirements

- **ESP-IDF v5.5.x** (developed and tested with v5.5.5), target `esp32s3`.
- Managed components, fetched automatically by the IDF component manager
  (see `main/idf_component.yml` and `dependencies.lock`):
  - `espressif/esp_lcd_axs15231b` ^2.1.1 (pulls in `espressif/esp_lcd_touch`)
  - `espressif/esp_jpeg` >=1.0.0
- A FAT-formatted microSD card for the storage/audio demos.

## Build and flash

```bash
idf.py set-target esp32s3      # once, on a fresh clone
idf.py build
idf.py -p <PORT> flash monitor
```

`sdkconfig` itself is git-ignored; on a fresh clone it is generated from
[`sdkconfig.defaults`](sdkconfig.defaults), which carries the board settings
(16 MB flash QIO 80 MHz, Octal PSRAM 80 MHz, CPU 240 MHz). If you already have a
local `sdkconfig`, it is left untouched.

## Running the demos

`app_main()` in `main/main.cpp` runs one demo at a time; the alternatives are
kept as commented-out lines next to it:

```cpp
//test::text(tft);        // wrapped bitmap-font text
test::draw(tft);          // graphics primitives (active by default)
//tft.draw_image(0, 0, 320, 480, mount320x480);   // built-in bitmap

//test::gallery(tft, sd); // JPEG slideshow from /sdcard/PIC
//test::videos(tft, sd);  // MJPEG playback from /sdcard/MJPEG

//xTaskCreate(audio_task, "audio_task", 1024 * 32, NULL, 5, NULL);  // MP3 demo
```

`test::touch(tft)` polls the touch controller and prints coordinates;
`test::player_wav()` / `test::player_mp3()` play files from the card.
Uncomment the call you need and rebuild — no other configuration is required.

### SD card layout

| Directory | Content | Used by |
|---|---|---|
| `/sdcard/PIC` | `*.jpg`, 320x480 or 480x320 | `test::gallery` |
| `/sdcard/MJPEG` | `*.MJP`, raw concatenated JPEG frames | `test::videos` |
| `/sdcard/WAV` | `*.wav`, PCM 16-bit, mono or stereo | `test::player_wav` |
| `/sdcard/music` | `*.mp3`, MPEG Layer III | `test::player_mp3`, `audio_task` |

Paths are defined in `main/test_helper.cpp`; adjust them there if your card uses
a different layout.

## Performance

Reference timings measured on this board (ESP32-S3 @ 240 MHz, RGB565
framebuffer in PSRAM, 60-row strips at 40 MHz), kept as a comment at the end of
`main/main.cpp`:

| Operation | Time |
|---|---|
| Full-screen `show()` | 21.6 ms |
| `test::text` | 10.0 ms |
| `test::draw` | 19.6 ms |
| `draw_image` 320x480 | 24.8 ms |

## Third-party code

- `libs/audio/minimp3.h` — vendored [minimp3](https://github.com/lieff/minimp3)
  decoder, public domain (CC0).
- Espressif managed components (`esp_lcd_axs15231b`, `esp_lcd_touch`, `esp_jpeg`,
  `cmake_utilities`) are downloaded into `managed_components/` (git-ignored) and
  keep their own licenses.
- Bitmap fonts in `fonts/` were generated with FreeType from Libre Bodoni Bold.
