#include "AudioPlayer.h"
#include "WavDecoder.h"
#include "Mp3Decoder.h"

#include <cstring>
#include <strings.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char* TAG = "AudioPlayer";

// DMA ring: 8 descriptors x 240 frames. Also defines the tail that has to drain
// before the channel may be re-created at another sample rate.
static constexpr uint32_t DMA_DESC_NUM   = 8;
static constexpr uint32_t DMA_FRAME_NUM  = 240;
static constexpr size_t   PCM_BUF_FRAMES = 2048;   // 8 KB stereo; must be >= AUDIO_MIN_READ_FRAMES

/// Case-insensitive check of the file extension, used to pick a decoder.
static bool hasExtension(const char* path, const char* ext) {
    const char* dot = strrchr(path, '.');
    return dot && strcasecmp(dot, ext) == 0;
}

AudioPlayer::~AudioPlayer() {
    if (i2s_tx_chan_) {
        i2s_channel_disable(i2s_tx_chan_);
        i2s_del_channel(i2s_tx_chan_);
        i2s_tx_chan_ = nullptr;
    }
}

// Always 16 bit stereo: the decoders normalize every source to this format.
// Samples are 16 bit wide but are transmitted in 32-bit slots, both slots enabled.
esp_err_t AudioPlayer::initI2S(uint32_t sample_rate) {
    ESP_LOGI(TAG, "Initializing I2S: %lu Hz, 16 bit, stereo", (unsigned long)sample_rate);

    // TX-only channel in master mode; auto_clear makes DMA play silence on underrun
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num  = DMA_DESC_NUM;
    chan_cfg.dma_frame_num = DMA_FRAME_NUM;
    chan_cfg.auto_clear    = true;     // play silence when data runs out

    esp_err_t ret = i2s_new_channel(&chan_cfg, &i2s_tx_chan_, nullptr);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "i2s_new_channel failed: %s", esp_err_to_name(ret));
        i2s_tx_chan_ = nullptr;
        return ret;
    }

    // Philips (standard) mode, both slots, 16-bit data inside 32-bit slots
    i2s_std_config_t std_cfg = {};
    std_cfg.clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate);
    std_cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
    std_cfg.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_32BIT;
    std_cfg.slot_cfg.slot_mask      = I2S_STD_SLOT_BOTH;

    std_cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
    std_cfg.gpio_cfg.bclk = (gpio_num_t)AUDIO_I2S_BCK_IO;
    std_cfg.gpio_cfg.ws   = (gpio_num_t)AUDIO_I2S_LRCK_IO;
    std_cfg.gpio_cfg.dout = (gpio_num_t)AUDIO_I2S_DO_IO;
    std_cfg.gpio_cfg.din  = I2S_GPIO_UNUSED;

    ret = i2s_channel_init_std_mode(i2s_tx_chan_, &std_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "i2s_channel_init_std_mode failed: %s", esp_err_to_name(ret));
        i2s_del_channel(i2s_tx_chan_);
        i2s_tx_chan_ = nullptr;
        return ret;
    }

    // Enable right away: an idle channel then outputs silence instead of stale data
    ret = i2s_channel_enable(i2s_tx_chan_);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "i2s_channel_enable failed: %s", esp_err_to_name(ret));
        i2s_del_channel(i2s_tx_chan_);
        i2s_tx_chan_ = nullptr;
        return ret;
    }

    current_sample_rate_ = sample_rate;
    return ESP_OK;
}

// Re-creates the channel only when the sample rate changes
esp_err_t AudioPlayer::ensureFormat(uint32_t sample_rate) {
    if (i2s_tx_chan_ && current_sample_rate_ == sample_rate) return ESP_OK;

    if (i2s_tx_chan_) {
        i2s_channel_disable(i2s_tx_chan_);
        i2s_del_channel(i2s_tx_chan_);
        i2s_tx_chan_ = nullptr;
    }
    return initI2S(sample_rate);
}

esp_err_t AudioPlayer::init() {
    return ensureFormat(44100);    // check pins/driver up front; the actual rate is set at play time
}

esp_err_t AudioPlayer::playFile(const char* filepath) {
    if (!filepath || filepath[0] == '\0') {
        ESP_LOGE(TAG, "Invalid filepath");
        return ESP_ERR_INVALID_ARG;
    }
    if (hasExtension(filepath, ".wav")) return playWavFile(filepath);
    if (hasExtension(filepath, ".mp3")) return playMp3File(filepath);

    ESP_LOGE(TAG, "Unsupported file type: %s", filepath);
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t AudioPlayer::playWavFile(const char* filepath) {
    WavDecoder decoder;      // small object, its buffers are heap-allocated
    return playDecoder(decoder, filepath);
}

esp_err_t AudioPlayer::playMp3File(const char* filepath) {
    Mp3Decoder decoder;
    return playDecoder(decoder, filepath);
}

// Shared playback loop: knows nothing about file formats, only the AudioDecoder contract.
esp_err_t AudioPlayer::playDecoder(AudioDecoder& decoder, const char* filepath) {
    if (!filepath || filepath[0] == '\0') return ESP_ERR_INVALID_ARG;
    if (state_.load() != State::Idle) {
        ESP_LOGW(TAG, "Already playing");
        return ESP_ERR_INVALID_STATE;
    }

    // Open the source and match the I2S clock to its sample rate
    esp_err_t ret = decoder.open(filepath);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Open failed: %s (%s)", filepath, esp_err_to_name(ret));
        return ret;
    }

    const AudioInfo& info = decoder.info();
    ESP_LOGI(TAG, "%s | %lu Hz, %u ch, %lu ms", filepath,
             (unsigned long)info.sample_rate, (unsigned)info.channels, (unsigned long)info.duration_ms);

    ret = ensureFormat(info.sample_rate);
    if (ret != ESP_OK) {
        decoder.close();
        return ret;
    }

    // The PCM staging buffer lives in internal RAM: DMA reads it on every transfer
    int16_t* pcm = (int16_t*)heap_caps_malloc(PCM_BUF_FRAMES * 2 * sizeof(int16_t),
                                              MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!pcm) {
        ESP_LOGE(TAG, "Failed to allocate PCM buffer");
        decoder.close();
        return ESP_ERR_NO_MEM;
    }

    duration_ms_ = info.duration_ms;
    position_ms_ = 0;
    stop_req_    = false;
    pause_req_   = false;
    state_       = State::Playing;

    ESP_LOGI(TAG, "Playback start");

    uint64_t frames_played = 0;
    bool     finished      = false;     // true = reached the end of the file naturally

    // Decode -> apply volume -> write to DMA, until EOF, stop() or an error
    while (!stop_req_) {
        if (pause_req_) {
            // DMA plays silence in the meantime thanks to auto_clear
            state_ = State::Paused;
            while (pause_req_ && !stop_req_) vTaskDelay(pdMS_TO_TICKS(20));
            state_ = State::Playing;
            continue;
        }

        int frames = decoder.read(pcm, PCM_BUF_FRAMES);
        if (frames == 0) { finished = true; break; }
        if (frames < 0)  { ESP_LOGE(TAG, "Decoder error"); ret = ESP_FAIL; break; }

        // Volume in Q8 (16 bit), applied identically to both channels
        const int32_t v = volume_q8_.load();
        if (v != 256) {
            const size_t n = (size_t)frames * 2;
            for (size_t i = 0; i < n; i++) {
                pcm[i] = (int16_t)(((int32_t)pcm[i] * v) >> 8);
            }
        }

        // Blocks while the DMA ring is full, which paces the loop to real time
        size_t bytes_written = 0;
        esp_err_t werr = i2s_channel_write(i2s_tx_chan_, pcm, (size_t)frames * 4,
                                           &bytes_written, portMAX_DELAY);
        if (werr != ESP_OK) {
            ESP_LOGE(TAG, "i2s_channel_write failed: %s", esp_err_to_name(werr));
            ret = werr;
            break;
        }

        frames_played += bytes_written / 4;
        position_ms_ = (uint32_t)(frames_played * 1000 / info.sample_rate);
    }

    if (finished) {
        // An MP3 duration may be an estimate: correct it with the real end position
        duration_ms_ = position_ms_.load();
        // Let the tail left in DMA play out (a sample rate change would cut it off)
        vTaskDelay(pdMS_TO_TICKS(DMA_DESC_NUM * DMA_FRAME_NUM * 1000 / info.sample_rate + 10));
    }

    heap_caps_free(pcm);
    decoder.close();
    state_ = State::Idle;
    ESP_LOGI(TAG, "Playback %s (%llu frames)", finished ? "finished" : "stopped",
             (unsigned long long)frames_played);
    return ret;
}

// The I2S channel is not disabled: it stays enabled and plays silence (auto_clear),
// so the next track starts without re-creating it.
void AudioPlayer::stop() {
    pause_req_ = false;
    stop_req_  = true;
}

void AudioPlayer::pause() {
    pause_req_ = true;
}

void AudioPlayer::resume() {
    pause_req_ = false;
}

void AudioPlayer::setVolume(int percent) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    // Quadratic curve: perceived loudness changes more evenly than with a linear one
    volume_q8_ = (uint16_t)((percent * percent * 256) / 10000);
}
