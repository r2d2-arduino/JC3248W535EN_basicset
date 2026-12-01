# Audio subsystem

File playback over I2S for the JC3248W535EN board. The pipeline is deliberately
simple and fully blocking:

```
file on SD card -> decoder (WAV / MP3) -> 16-bit stereo PCM -> volume -> I2S DMA -> amplifier
```

Every decoder normalizes its source to the same output format, so the player
loop (`AudioPlayer::playDecoder`) knows nothing about file formats.

## Files

| File | Role |
|---|---|
| `AudioDecoder.h` | Decoder interface (`open` / `read` / `close`), `AudioInfo`, mono→stereo helper |
| `WavDecoder.*` | Uncompressed PCM WAV (RIFF chunk parser) |
| `Mp3Decoder.*` | MPEG Layer III via vendored minimp3, streaming input buffer |
| `AudioPlayer.*` | I2S channel management, playback loop, volume, state machine |
| `minimp3.h` | Third-party MP3 decoder, public domain (CC0), implementation in `Mp3Decoder.cpp` |

## Decoder contract

`AudioDecoder` guarantees:

- output is **always** 16-bit, **stereo**, interleaved PCM (`L R L R ...`);
  mono sources are expanded in place by the decoder;
- the sample rate is `info().sample_rate` and stays fixed while a file is open;
- `read(out, max_frames)` returns the number of stereo frames written, `0` at
  end of file, `<0` on error;
- `max_frames` must be at least `AUDIO_MIN_READ_FRAMES` (1152), because one MP3
  frame can produce up to 1152 samples per channel.

`AudioInfo` reports `sample_rate`, `channels` (as stored in the file) and
`duration_ms` (`0` when unknown).

## Supported formats

**WAV** (`WavDecoder`)
- PCM 16-bit, 1 or 2 channels, any sample rate; `WAVE_FORMAT_EXTENSIBLE`
  (0xFFFE) is accepted when the payload is 16-bit PCM.
- The RIFF header is parsed chunk by chunk, so `LIST` and other extra chunks are
  skipped; chunks are treated as padded to an even size.
- The `data` size from the header is clamped to the bytes actually present in
  the file (streamed recordings often carry a wrong size).

**MP3** (`Mp3Decoder`)
- MPEG Layer III, mono or stereo, decoded by minimp3.
- A leading ID3v2 tag (including its optional footer) is skipped.
- The first valid frame is probed at `open()` to learn rate/channels; the buffer
  is then rewound so that frame is decoded normally by `read()`.
- Duration comes from the Xing/Info frame count when present (VBR and many CBR
  files), otherwise it is estimated from the bitrate (exact for CBR). After a
  natural end of file the player corrects it with the real played position.
- Input is streamed through a 16 KB sliding buffer, so track size is not limited
  by RAM.

## Usage

```cpp
#include "libs/audio/AudioPlayer.h"

AudioPlayer player;

player.setVolume(50);                          // 0..100, quadratic curve
player.init();                                 // optional: early I2S/pin check
player.playFile("/sdcard/music/track.mp3");    // blocks until the track ends
```

`playFile()` picks the decoder by extension (`.wav` / `.mp3`, case-insensitive);
`playWavFile()` and `playMp3File()` force a specific one.

The play calls **block the calling task** for the whole track. Run them in a
dedicated task if the application must stay responsive — see `audio_task()` in
`main/main.cpp` (32 KB stack). Only one track can play at a time; a second
`play*()` call returns `ESP_ERR_INVALID_STATE`.

### Control from another task

```cpp
player.pause();     // I2S keeps running and outputs silence
player.resume();
player.stop();      // play*() returns ESP_OK after the loop exits
player.setVolume(20);

player.getState();        // Idle / Playing / Paused
player.getPositionMs();   // derived from frames written to I2S
player.getDurationMs();   // may be an estimate for MP3 until EOF
```

The request flags and the state are atomics, polled by the playback loop, so
these calls are safe from any task (including the one that only monitors
progress, like `monitor_task()` in `main/main.cpp`).

## I2S configuration

- I2S0, master, TX only; pins BCK 42, LRCK 2, DOUT 41 (`AudioPlayer.h`).
- Philips standard mode, 16-bit data in 32-bit slots, both slots enabled.
- DMA ring: 8 descriptors x 240 frames; `auto_clear` makes the DMA output
  silence on underrun, while paused, and between tracks.
- The channel is created on demand and **re-created only when the sample rate
  changes**; between tracks it stays enabled, so the next track starts instantly.
- At a natural end of file the player waits for the DMA tail
  (`8 * 240` frames) to drain before returning, otherwise a following rate
  change would cut the last samples.

## Memory layout

| Allocation | Size | Memory |
|---|---|---|
| PCM staging buffer (`AudioPlayer`) | 2048 stereo frames = 8 KB | internal RAM |
| minimp3 decoder state (`Mp3Decoder`) | ~6.7 KB | internal RAM |
| MP3 sliding input buffer | 16 KB | internal RAM |
| WAV decoding | none (reads straight into the PCM buffer) | — |

Internal RAM is used because the I2S DMA reads the staging buffer on every
transfer and the MP3 decoder touches its state on every frame.

## Limitations

- No seeking, no playlist management, no mixing: one blocking track at a time.
- No resampling: the I2S clock is switched to the file's sample rate instead.
- WAV must be 16-bit PCM; float, 24-bit and compressed WAV payloads are rejected.
- MP3 duration is an estimate for CBR files without a Xing/Info header until
  playback finishes.
- Volume is applied in software (Q8 multiply, quadratic percent curve); there is
  no hardware codec control in this subsystem.
