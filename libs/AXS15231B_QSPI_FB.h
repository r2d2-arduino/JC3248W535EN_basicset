#pragma once
#include "AXS15231B_QSPI.h"

// The QSPI DMA engine expects big-endian RGB565 words in the framebuffer.
#define LCD_BUFFER_SWAP_BYTES 1
#include "GFX_FB.h"

/**
 * AXS15231B driver with a CPU framebuffer.
 *
 * Combines the QSPI hardware driver (AXS15231B_QSPI) with the generic drawing
 * API (GFX_FB). Drawing happens in RAM; show() pushes the whole framebuffer to
 * the panel in strips of STRIP_LINES rows.
 *
 * Rotation is split in two halves: the panel handles 0/180 degrees through
 * MADCTL, while GFX_FB remaps coordinates in software for 90/270 degrees. The
 * buffer itself always stays in the native 320x480 layout.
 *
 * BITS_PER_PIXEL is 16 (RGB565) or >= 18 (RGB888).
 */
template <uint8_t BITS_PER_PIXEL>
class AXS15231B_QSPI_FB : public AXS15231B_QSPI, public GFX_FB<BITS_PER_PIXEL> {
public:
    /// Initializes the panel and the framebuffer, then applies the requested orientation.
    AXS15231B_QSPI_FB(Rotation rotation = Rotation::DEGREE_0)
        : AXS15231B_QSPI(BITS_PER_PIXEL),
          GFX_FB<BITS_PER_PIXEL>(LCD_H_RES, LCD_V_RES)
    {
        set_rotation(rotation);
    }

    /// Sets both the hardware orientation (0/180) and the software one (90/270).
    bool set_rotation(Rotation rot) {
        // 1. Hardware part: MADCTL gives either 0 or 180 degrees
        bool res = AXS15231B_QSPI::set_rotation(rot);

        if (res) {
            // 2. Software part: add the 90 degree turn for the landscape orientations
            this->set_soft_rotation(rot == Rotation::DEGREE_90 || rot == Rotation::DEGREE_270);
        }
        return res;
    }

    /**
     * Transfers the framebuffer to the panel, strip by strip.
     *
     * Two strips are kept in flight: the counting semaphore released by the
     * transfer-done ISR is used to throttle the loop, so the CPU never overwrites
     * a row that DMA is still reading. Blocks until the last strip is sent.
     *
     * @return ESP_OK, ESP_ERR_INVALID_STATE (no buffer/panel) or ESP_ERR_TIMEOUT.
     */
    esp_err_t show(void) {
        if (!this->buffer || !this->panel_handle) return ESP_ERR_INVALID_STATE;

        // Drop stale tokens left over from a previous transfer
        while (xSemaphoreTake(this->trans_done_sem, 0) == pdTRUE) {}

        int pending = 0;

        // IMPORTANT: the QSPI driver always consumes the buffer in its physical
        // layout (320x480), regardless of the logical rotation used for drawing.
        uint16_t width  = this->phys_width;
        uint16_t height = this->phys_height;
        uint8_t bytes_pp = (BITS_PER_PIXEL == 16) ? 2 : 3;

        // Walk the panel in STRIP_LINES-row bands, queueing each one for DMA
        for (int y = 0; y < height; y += STRIP_LINES) {
            int y_end = (y + STRIP_LINES > height) ? height : y + STRIP_LINES;
            const uint8_t *src = this->buffer + (size_t)y * width * bytes_pp;

            esp_err_t err = esp_lcd_panel_draw_bitmap(this->panel_handle, 0, y, width, y_end, src);
            if (err != ESP_OK) return err;

            // Throttle: with two transfers queued, wait for one to complete
            pending++;
            if (pending >= 2) {
                if (xSemaphoreTake(this->trans_done_sem, pdMS_TO_TICKS(500)) != pdTRUE) {
                    return ESP_ERR_TIMEOUT;
                }
                pending--;
            }
        }

        // Drain the transfers still in flight before returning
        while (pending > 0) {
            if (xSemaphoreTake(this->trans_done_sem, pdMS_TO_TICKS(500)) != pdTRUE) return ESP_ERR_TIMEOUT;
            pending--;
        }
        return ESP_OK;
    }

    /// Direct access to the framebuffer, e.g. for memcpy() of a decoded image.
    uint8_t* get_framebuffer() {
        return this->buffer;
    }
};
