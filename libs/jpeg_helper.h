#pragma once
#include <cstdio>
#include <cstring>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "jpeg_decoder.h"
#include "AXS15231B_QSPI_FB.h"

// Headroom for a landscape 480x320 frame as well as the native 320x480 one
#define MAX_JPEG_SIZE (480 * 480 * 2)

/// Shared RGB565 output buffer for the JPEG decoder (PSRAM, 16-byte aligned).
static uint8_t *decoded_img_buffer = nullptr;

/**
 * Allocates the shared decode buffer once; every later call is a no-op.
 * Must be called before show_jpeg_data() / play_mjpeg_data().
 */
bool init_jpeg_display() {
    if (!decoded_img_buffer) {
        decoded_img_buffer = (uint8_t *)heap_caps_aligned_alloc(
            16, MAX_JPEG_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!decoded_img_buffer) {
            ESP_LOGE("JPEG", "Failed to allocate the image buffer");
            return false;
        }
        ESP_LOGI("JPEG", "JPEG buffer initialized");
    }
    return true;
}

/// Rotates an RGB565 image 90 degrees clockwise (src_w x src_h -> src_h x src_w).
static void rotate_rgb565_90_cw(const uint16_t* src, int src_w, int src_h, uint16_t* dst) {
    for (int dst_y = 0; dst_y < src_w; dst_y++) {
        const uint16_t* src_col = src + dst_y;
        uint16_t* dst_row = dst + dst_y * src_h;
        for (int dst_x = 0; dst_x < src_h; dst_x++) {
            dst_row[dst_x] = src_col[(src_h - 1 - dst_x) * src_w];
        }
    }
}

/**
 * Decodes ONE JPEG frame from memory and pushes it to the display.
 *
 * The decoded image is copied straight into the framebuffer when its size
 * matches the panel; a landscape frame is rotated on the fly. Anything else is
 * copied as-is with a warning, since no scaler is available here.
 *
 * @return true when the frame was decoded and shown.
 */
static bool decode_and_show_frame(const uint8_t* jpeg_data, size_t jpeg_size,
                                   AXS15231B_QSPI_FB<16>& tft) {
    if (!decoded_img_buffer) {
        ESP_LOGE("JPEG", "decoded_img_buffer is not initialized!");
        return false;
    }
    if (!jpeg_data || jpeg_size == 0) {
        ESP_LOGE("JPEG", "Empty input data");
        return false;
    }

    // Decoder setup: RGB565 output, byte-swapped for the QSPI panel, no downscaling.
    // The working buffer is left to the decoder itself.
    esp_jpeg_image_cfg_t cfg;
    esp_jpeg_image_output_t img;
    memset(&cfg, 0, sizeof(cfg));
    memset(&img, 0, sizeof(img));

    cfg.indata = (uint8_t*)jpeg_data;
    cfg.indata_size = (uint32_t)jpeg_size;
    cfg.outbuf = decoded_img_buffer;
    cfg.outbuf_size = MAX_JPEG_SIZE;
    cfg.out_format = JPEG_IMAGE_FORMAT_RGB565;
    cfg.out_scale = JPEG_IMAGE_SCALE_0;
    cfg.flags.swap_color_bytes = 1;
    cfg.advanced.working_buffer = NULL;
    cfg.advanced.working_buffer_size = 0;

    esp_err_t ret = esp_jpeg_decode(&cfg, &img);
    if (ret != ESP_OK) {
        ESP_LOGE("JPEG", "Frame decode error: %d (0x%x)", ret, ret);
        return false;
    }

    //ESP_LOGI("JPEG", "Frame decoded: %dx%d", img.width, img.height);

    uint16_t fb_w = tft.phys_width;
    uint16_t fb_h = tft.phys_height;
    uint16_t *fb = (uint16_t *)tft.get_framebuffer();

    // Three cases: exact match, transposed (needs a 90 degree turn), or a mismatch
    if (img.width == fb_w && img.height == fb_h) {
        memcpy(fb, decoded_img_buffer, img.output_len);
    } else if (img.width == fb_h && img.height == fb_w) {
        rotate_rgb565_90_cw((const uint16_t*)decoded_img_buffer, img.width, img.height, fb);
    } else {
        ESP_LOGW("JPEG", "Frame size %dx%d does not match the screen %dx%d",
                 img.width, img.height, fb_w, fb_h);
        size_t copy_size = img.output_len;
        if (copy_size > MAX_JPEG_SIZE) copy_size = MAX_JPEG_SIZE;
        memcpy(fb, decoded_img_buffer, copy_size);
    }

    tft.show();
    return true;
}

// ============================================================================
// SHOW A SINGLE JPEG IMAGE (already loaded into memory)
// ============================================================================
/// Decodes and displays one JPEG image held in a memory buffer.
bool show_jpeg_data(const uint8_t* jpeg_data, size_t jpeg_size,
                    AXS15231B_QSPI_FB<16>& tft) {
    return decode_and_show_frame(jpeg_data, jpeg_size, tft);
}

// ============================================================================
// PLAY AN MJPEG FILE (already loaded into memory)
// ============================================================================
/**
 * Plays a raw MJPEG stream by scanning it for JPEG frames.
 *
 * @param mjpeg_data pointer to the whole MJPEG file in memory
 * @param mjpeg_size file size in bytes
 * @param fps        target frame rate (0 = as fast as possible, no delays)
 * @param max_frames maximum number of frames to play (0 = all of them)
 * @param loop       restart from the beginning after the last frame
 * @return number of frames shown
 */
size_t play_mjpeg_data(const uint8_t* mjpeg_data, size_t mjpeg_size,
                       AXS15231B_QSPI_FB<16>& tft,
                       uint8_t fps = 10, size_t max_frames = 0, bool loop = false) {
    if (!mjpeg_data || mjpeg_size < 4) {
        ESP_LOGE("MJPEG", "Empty or too small input data");
        return 0;
    }

    // Frame pacing: the decode time is subtracted from the delay
    const uint32_t frame_delay_ms = (fps > 0) ? (1000 / fps) : 0;

    size_t frames_shown = 0;
    size_t iteration = 0;

    do {
        size_t pos = 0;
        bool first_frame = true;
        //uint64_t frame_start_time = 0;

        // Scan the buffer for JPEG frames
        while (pos + 4 < mjpeg_size) {
            // Look for the start of a frame: FF D8 (SOI)
            if (mjpeg_data[pos] != 0xFF || mjpeg_data[pos + 1] != 0xD8) {
                pos++;
                continue;
            }

            size_t frame_start = pos;

            // Look for the end of the frame: FF D9 (EOI).
            // FF D9 can also occur inside the entropy-coded data, so a candidate is
            // only accepted when it is followed by the next SOI or by the end of file.
            size_t frame_end = 0;
            for (size_t i = pos + 2; i + 1 < mjpeg_size; i++) {
                if (mjpeg_data[i] == 0xFF && mjpeg_data[i + 1] == 0xD9) {
                    frame_end = i + 2;  // including FF D9
                    // Confirm this is the real end of the frame:
                    // after FF D9 there must be FF D8 (next frame) or the end of the file
                    if (frame_end + 1 < mjpeg_size) {
                        if (mjpeg_data[frame_end] == 0xFF && mjpeg_data[frame_end + 1] == 0xD8) {
                            break;  // real EOI found
                        }
                        // Otherwise keep searching
                    } else {
                        break;  // end of file
                    }
                }
            }

            if (frame_end == 0 || frame_end <= frame_start) {
                pos++;
                continue;
            }

            size_t frame_size = frame_end - frame_start;

            // Log the first frame only
            if (first_frame) {
                ESP_LOGI("MJPEG", "First frame: %u bytes", (unsigned)frame_size);
                first_frame = false;
                //frame_start_time = esp_timer_get_time();
            }

            // Decode and show the frame
            uint64_t t0 = esp_timer_get_time();
            bool ok = decode_and_show_frame(mjpeg_data + frame_start, frame_size, tft);
            //uint64_t decode_time = esp_timer_get_time() - t0;

            if (ok) {
                frames_shown++;

                // Sleep for the remainder of the frame period to hold the requested FPS
                if (frame_delay_ms > 0) {
                    uint32_t elapsed_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
                    if (elapsed_ms < frame_delay_ms) {
                        vTaskDelay(pdMS_TO_TICKS(frame_delay_ms - elapsed_ms));
                    }
                }
            }

            // Frame limit reached
            if (max_frames > 0 && frames_shown >= max_frames) {
                return frames_shown;
            }

            // Move on to the next frame
            pos = frame_end;
        }

        iteration++;
    } while (loop);

    ESP_LOGI("MJPEG", "Frames played: %u", (unsigned)frames_shown);
    return frames_shown;
}
