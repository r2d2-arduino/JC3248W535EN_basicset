#include "test_helper.h"

// Headers needed by the implementations below
#include <cstdio>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "../fonts/LibreBodoni_Bold_24pt.h"

// esp_lcd_touch is used by test::touch, so its header is required here:
#include "esp_lcd_touch.h"
#include "../libs/jpeg_helper.h"

namespace test {

    void text(AXS15231B_QSPI_FB<16>& tft) {
        const char* text = "Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do eiusmod tempor incididunt ut labore et dolore magna aliqua. Ut enim ad minim veniam, quis nostrud exercitation ullamco laboris nisi ut aliquip ex ea commodo consequat. Duis aute irure dolor in reprehenderit in voluptate velit esse cillum dolore eu fugiat nulla pariatur. Excepteur sint occaecat cupidatat non proident, sunt in culpa qui officia deserunt mollit anim id est laborum.";
        tft.draw_text(text, 0, 0, tft.get_color(Colors::YELLOW), LibreBodoni_Bold_24pt);
    }

    // Primitives demo: everything is derived from the screen size, so it also
    // works after a rotation change. The caller pushes the result with show().
    void draw(AXS15231B_QSPI_FB<16>& tft) {
        uint16_t SCREEN_WIDTH  = tft.screen_width;
        uint16_t SCREEN_HEIGHT = tft.screen_height;

        tft.fill_screen(tft.get_color(Colors::BLACK));
        tft.draw_ellipse(SCREEN_WIDTH >> 1, SCREEN_HEIGHT >> 1,
                        (SCREEN_WIDTH >> 1) - 2, (SCREEN_WIDTH >> 1) - 2,
                        tft.get_color(Colors::BLUE), 2);
        tft.fill_ellipse(SCREEN_WIDTH >> 2, SCREEN_HEIGHT - (SCREEN_HEIGHT >> 2) + 16,
                        SCREEN_WIDTH >> 2, SCREEN_WIDTH >> 2,
                        tft.get_color(Colors::YELLOW));
        tft.draw_rect(10, 10, (SCREEN_WIDTH >> 1) - 20, SCREEN_HEIGHT >> 2,
                    tft.get_color(Colors::RED), 2);
        tft.fill_rect(10, (uint16_t)(SCREEN_HEIGHT / 3), (SCREEN_WIDTH >> 1) - 20, SCREEN_HEIGHT >> 2,
                    tft.get_color(Colors::MAGENTA));

        uint16_t line_steps = SCREEN_HEIGHT / 8;
        for (uint16_t y = 0; y <= line_steps; y++) {
            tft.draw_line(0, 0, SCREEN_WIDTH - 1, y * 8, tft.get_color(Colors::GREEN));
        }
    }

    // Touch demo: redraw only on a new press (edge detection), so the screen is
    // not refreshed on every poll while the finger stays down.
    void touch(AXS15231B_QSPI_FB<16>& tft) {
        bool has_toush = tft.init_touch();
        bool was_touched = false;

        while (has_toush) {
            esp_lcd_touch_read_data(tft.touch_handle);
            esp_lcd_touch_point_data_t points[1] = {};
            uint8_t touch_cnt = 0;
            esp_lcd_touch_get_data(tft.touch_handle, points, &touch_cnt, 1);

            bool is_touched = (touch_cnt > 0);
            char touch_str_buf[256];

            if (is_touched && !was_touched) {
                std::snprintf(touch_str_buf, sizeof(touch_str_buf), "X = %d  Y = %d", points[0].x, points[0].y);
                const char* touch_str = touch_str_buf;

                tft.fill_screen(tft.get_color(Colors::BLACK));
                tft.draw_text(touch_str, 10, 100, tft.get_color(Colors::YELLOW), LibreBodoni_Bold_24pt);
                tft.show();
            }
            was_touched = is_touched;
            vTaskDelay(pdMS_TO_TICKS(30));
        }
    }

    // JPEG slideshow: one shared file buffer is reused for every image, so the
    // PSRAM footprint stays constant regardless of the number of pictures.
    void gallery(AXS15231B_QSPI_FB<16>& tft, SDCARD& sd){
        if (!init_jpeg_display()) {
            ESP_LOGE("MAIN", "Critical error: failed to allocate the JPEG buffers");
            return;
        }

        std::vector<std::string> jpg_files = sd.get_file_list("/sdcard/PIC", ".jpg", true);
        ESP_LOGI("MAIN", "Found %u JPEG files", (unsigned)jpg_files.size());

        if (jpg_files.empty()) {
            ESP_LOGW("MAIN", "No JPG files in /sdcard/PIC");
            return;
        }

        // 5. Allocate ONE buffer for reading JPEG files (reused for every image)
        const size_t MAX_FILE_SIZE = 200 * 1024;  // 200 KB with headroom
        uint8_t *jpeg_file_buffer = (uint8_t *)heap_caps_malloc(
            MAX_FILE_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!jpeg_file_buffer) {
            ESP_LOGE("MAIN", "Failed to allocate the file read buffer");
            return;
        }

        // 6. Slideshow: show every image in turn
        for (const auto& filepath : jpg_files) {
            ESP_LOGI("MAIN", "=== Showing: %s ===", filepath.c_str());

            // Read the file into the buffer
            size_t file_size = 0;
            if (!sd.read_bin(filepath.c_str(), jpeg_file_buffer, MAX_FILE_SIZE, file_size)) {
                ESP_LOGE("MAIN", "Failed to read: %s", filepath.c_str());
                continue;
            }

            // Decode and display
            uint64_t start_time = esp_timer_get_time();
            show_jpeg_data(jpeg_file_buffer, file_size, tft);
            uint64_t elapsed_us = esp_timer_get_time() - start_time;

            ESP_LOGI("MAIN", "Total time (read + show): %.1f ms", elapsed_us / 1000.0f);

            // Pause between images
            vTaskDelay(pdMS_TO_TICKS(2000));
        }

        // Release the buffer
        heap_caps_free(jpeg_file_buffer);
    }

    // MJPEG playback: the whole file is loaded into PSRAM first, then scanned
    // frame by frame. Only the first file is played (break at the end of the loop).
    void videos(AXS15231B_QSPI_FB<16>& tft, SDCARD& sd){

        if (!init_jpeg_display()) {
            ESP_LOGE("MAIN", "Failed to allocate the JPEG buffer");
            return;
        }


        // Collect the list of MJPEG files
        std::vector<std::string> mjpeg_files = sd.get_file_list("/sdcard/MJPEG", ".MJP", true);

        if (mjpeg_files.empty()) {
            ESP_LOGW("MAIN", "No MJPEG files in /sdcard/MJPEG");
            return;
        }

        ESP_LOGI("MAIN", "Found %u MJPEG files", (unsigned)mjpeg_files.size());

        // Read buffer for the MJPEG stream (6 MB, the whole file must fit)
        const size_t MAX_MJPEG_SIZE = 6 * 1024 * 1024;
        uint8_t *mjpeg_buffer = (uint8_t *)heap_caps_malloc(
            MAX_MJPEG_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

        if (!mjpeg_buffer) {
            ESP_LOGE("MAIN", "Failed to allocate the MJPEG buffer");
            return;
        }

        for (const auto& filepath : mjpeg_files) {
            ESP_LOGI("MAIN", "=== Playing: %s ===", filepath.c_str());

            size_t file_size = 0;
            if (!sd.read_bin(filepath.c_str(), mjpeg_buffer, MAX_MJPEG_SIZE, file_size)) {
                ESP_LOGE("MAIN", "Failed to read: %s", filepath.c_str());
                continue;
            }

            ESP_LOGI("MAIN", "File size: %u bytes", (unsigned)file_size);

            // Play once at 10 FPS
            uint64_t start = esp_timer_get_time();
            size_t frames = play_mjpeg_data(mjpeg_buffer, file_size, tft, 10, 0, false);
            uint64_t elapsed_ms = (esp_timer_get_time() - start) / 1000;

            ESP_LOGI("MAIN", "Played %u frames in %llu ms (average %.1f ms/frame)",
                    (unsigned)frames, elapsed_ms,
                    frames > 0 ? (float)elapsed_ms / frames : 0.0f);
            break;
        }

        heap_caps_free(mjpeg_buffer);
    }

    void player_wav(AudioPlayer& player, SDCARD& sd){

        auto wav_files = sd.get_file_list("/sdcard/WAV", ".wav", true);
        if (wav_files.empty()) {
            ESP_LOGW("WAV", "No WAV files found in /sdcard/WAV");
            return;
        }

        ESP_LOGI("WAV", "Found %d WAV files", (int)wav_files.size());

        for (size_t i = 0; i < wav_files.size(); i++) {
            // Copy the path into a local buffer - protection against dangling pointers
            char path_buf[512];
            strncpy(path_buf, wav_files[i].c_str(), sizeof(path_buf) - 1);
            path_buf[sizeof(path_buf) - 1] = '\0';

            ESP_LOGI("WAV", "▶ [%zu/%zu] %s", i + 1, wav_files.size(), path_buf);

            //xTaskCreate(monitor_task, "mon", 3072, &player, 3, nullptr);

            esp_err_t ret = player.playWavFile(path_buf);
            if (ret != ESP_OK) {
                ESP_LOGE("WAV", "Play error: %s", esp_err_to_name(ret));
            } else {
                ESP_LOGI("WAV", "⏹ Finished: %s", path_buf);
            }

            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }

    void player_mp3(AudioPlayer& player, SDCARD& sd){

        auto mp3_files = sd.get_file_list("/sdcard/music", ".mp3", true);
        if (mp3_files.empty()) {
            ESP_LOGW("MP3", "No MP3 files found in /sdcard/music");
            return;
        }

        ESP_LOGI("MP3", "Found %d MP3 files", (int)mp3_files.size());

        for (size_t i = 0; i < mp3_files.size(); i++) {
            // Copy the path into a local buffer - protection against dangling pointers
            char path_buf[512];
            strncpy(path_buf, mp3_files[i].c_str(), sizeof(path_buf) - 1);
            path_buf[sizeof(path_buf) - 1] = '\0';

            ESP_LOGI("MP3", "▶ [%zu/%zu] %s", i + 1, mp3_files.size(), path_buf);

            //xTaskCreate(monitor_task, "mon", 3072, &player, 3, nullptr);

            esp_err_t ret = player.playMp3File(path_buf);
            if (ret != ESP_OK) {
                ESP_LOGE("MP3", "Play error: %s", esp_err_to_name(ret));
            } else {
                ESP_LOGI("MP3", "⏹ Finished: %s", path_buf);
            }

            vTaskDelay(pdMS_TO_TICKS(1000));
            break;
        }
    }
}
