#pragma once
#include <cstdio>
#include "AudioDecoder.h"
#include "minimp3.h"      // declarations only; the implementation lives in Mp3Decoder.cpp

/**
 * MP3 (Layer III) decoder built on minimp3.
 *
 * A leading ID3v2 tag is skipped, the first valid frame is probed to learn the
 * sample rate and the channel count, and the duration is taken from the Xing/Info
 * header when present (VBR) or estimated from the bitrate otherwise (CBR).
 *
 * read() keeps a 16 KB sliding input buffer and refills it from the file, so the
 * whole track never has to fit in RAM. Output is 16-bit stereo PCM.
 */
class Mp3Decoder : public AudioDecoder {
public:
    Mp3Decoder() = default;
    ~Mp3Decoder() override { close(); }

    esp_err_t open(const char* path) override;
    int  read(int16_t* out, size_t max_frames) override;
    void close() override;

private:
    static constexpr size_t IN_BUF_SIZE = 16 * 1024;   // input buffer (minimp3 recommendation)

    FILE*      f_      = nullptr;
    mp3dec_t*  dec_    = nullptr;   // ~6.7 KB, heap-allocated instead of on the stack
    uint8_t*   in_     = nullptr;
    size_t     in_pos_ = 0;         // start of the not-yet-consumed data
    size_t     in_len_ = 0;         // end of the valid data
    bool       eof_    = false;
};
