#pragma once
#include <atomic>
#include <cstdint>
#include "esp_err.h"
#include "driver/i2s_std.h"
#include "AudioDecoder.h"

// I2S pins of the JC3248W535 board (bit clock, word select, serial data)
#define AUDIO_I2S_BCK_IO  42
#define AUDIO_I2S_LRCK_IO 2
#define AUDIO_I2S_DO_IO   41

/**
 * Blocking audio player: file -> decoder (WAV/MP3) -> 16-bit stereo PCM -> volume -> I2S.
 *
 * The play*() calls run the whole playback loop in the calling task and return
 * once the track has finished, stop() was called, or an error occurred. The I2S
 * channel is created on demand and re-created only when the sample rate changes;
 * between tracks it stays enabled and outputs silence (auto_clear).
 *
 * stop(), pause(), resume() and setVolume() are safe to call from another task:
 * the state is held in atomics and the playback loop polls the request flags.
 * Only one track can play at a time; a second play*() call returns
 * ESP_ERR_INVALID_STATE.
 */
class AudioPlayer {
public:
    enum class State : uint8_t { Idle, Playing, Paused };

    AudioPlayer() = default;
    /// Disables and deletes the I2S channel, if one was created.
    ~AudioPlayer();

    /// Creates the I2S channel at 44100 Hz so pin/driver problems surface early.
    esp_err_t init();

    // Blocking: return when the track has finished, stop() was called, or an error occurred.
    esp_err_t playFile(const char* filepath);      // the format is chosen by the file extension
    esp_err_t playWavFile(const char* filepath);
    esp_err_t playMp3File(const char* filepath);

    // May be called from another task
    void stop();
    void pause();
    void resume();
    void setVolume(int percent);                   // 0..100

    State    getState()      const { return state_.load(); }
    /// Track length in ms; may be an estimate for MP3 until playback finishes.
    uint32_t getDurationMs() const { return duration_ms_.load(); }
    /// Playback position in ms, derived from the frames actually written to I2S.
    uint32_t getPositionMs() const { return position_ms_.load(); }

private:
    /// Creates and enables a 16-bit stereo I2S TX channel at the given sample rate.
    esp_err_t initI2S(uint32_t sample_rate);
    /// Re-creates the channel only when the sample rate differs from the current one.
    esp_err_t ensureFormat(uint32_t sample_rate);
    /// Format-independent playback loop shared by all play*() entry points.
    esp_err_t playDecoder(AudioDecoder& decoder, const char* filepath);

    i2s_chan_handle_t i2s_tx_chan_ = nullptr;
    uint32_t          current_sample_rate_ = 0;

    std::atomic<uint16_t> volume_q8_{256};         // 256 = 100%
    std::atomic<uint32_t> duration_ms_{0};
    std::atomic<uint32_t> position_ms_{0};
    std::atomic<State>    state_{State::Idle};
    std::atomic<bool>     stop_req_{false};
    std::atomic<bool>     pause_req_{false};
};
