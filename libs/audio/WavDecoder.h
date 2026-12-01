#pragma once
#include <cstdio>
#include "AudioDecoder.h"

/**
 * Decoder for uncompressed PCM WAV files (16 bit, 1 or 2 channels).
 *
 * The RIFF header is parsed chunk by chunk, so LIST and other extra chunks are
 * skipped. Only the "data" chunk is streamed afterwards; mono files are expanded
 * to stereo on the fly to satisfy the AudioDecoder contract.
 */
class WavDecoder : public AudioDecoder {
public:
    WavDecoder() = default;
    ~WavDecoder() override { close(); }

    esp_err_t open(const char* path) override;
    int  read(int16_t* out, size_t max_frames) override;
    void close() override;

private:
    FILE*    f_           = nullptr;
    uint32_t left_        = 0;   // bytes of audio data still to be read
    uint8_t  frame_bytes_ = 4;   // bytes per frame in the file (channels * 2)
};
