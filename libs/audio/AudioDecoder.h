#pragma once
#include <cstddef>
#include <cstdint>
#include "esp_err.h"

/// Source properties known after a successful open().
struct AudioInfo {
    uint32_t sample_rate = 0;   // Hz
    uint8_t  channels    = 0;   // channels in the source file (1 or 2)
    uint32_t duration_ms = 0;   // 0 = unknown
};

/// Minimum output buffer size (in stereo frames) accepted by read().
/// A single MP3 frame yields up to 1152 frames, so a smaller buffer is rejected.
constexpr size_t AUDIO_MIN_READ_FRAMES = 1152;

/**
 * Common decoder contract used by AudioPlayer.
 *
 * The output is ALWAYS 16-bit stereo interleaved PCM (L R L R ...); mono sources
 * are expanded to stereo by the decoder itself. The sample rate is reported by
 * info().sample_rate and never changes while a file is open.
 *
 * Lifecycle: open() -> repeated read() until it returns 0 -> close().
 */
class AudioDecoder {
public:
    virtual ~AudioDecoder() = default;

    /// Opens the file and parses its header, filling info_.
    virtual esp_err_t open(const char* path) = 0;

    /**
     * Writes up to max_frames stereo frames into out (buffer: max_frames * 2 int16).
     * @return >0 number of frames written, 0 end of file, <0 error.
     */
    virtual int read(int16_t* out, size_t max_frames) = 0;

    /// Releases the file handle and every buffer owned by the decoder.
    virtual void close() = 0;

    /// Source properties, valid after open().
    const AudioInfo& info() const { return info_; }

protected:
    AudioInfo info_;
};

/// Expands mono to stereo in place, walking backwards so the source is not overwritten.
inline void monoToStereoInPlace(int16_t* buf, size_t frames) {
    for (size_t i = frames; i-- > 0;) {
        const int16_t s = buf[i];
        buf[2 * i]     = s;
        buf[2 * i + 1] = s;
    }
}
