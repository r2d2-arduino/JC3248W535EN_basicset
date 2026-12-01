#pragma once

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "Rotation.h"

extern "C" {
#include "esp_lcd_axs15231b.h"
}
#include "esp_lcd_touch.h"

/* --- JC3248W535 pin map --- */
#define LCD_HOST        SPI2_HOST
#define LCD_PIN_CS      45
#define LCD_PIN_PCLK    47
#define LCD_PIN_DATA0   21
#define LCD_PIN_DATA1   48
#define LCD_PIN_DATA2   40
#define LCD_PIN_DATA3   39
#define LCD_PIN_RST     -1
#define LCD_PIN_BL      1

/* Native panel resolution (portrait) */
#define LCD_H_RES       320
#define LCD_V_RES       480

/* Number of rows sent per DMA transfer, and the QSPI pixel clock */
#define STRIP_LINES  60
#define PCLK_MHZ     40

/* I2C pins of the AXS15231B touch controller */
#define TOUCH_SDA   4
#define TOUCH_SCL   8
#define TOUCH_INT   3

/**
 * QSPI driver for the AXS15231B 320x480 panel of the JC3248W535 board.
 *
 * The constructor brings up the backlight, the SPI2 bus in quad mode, the panel
 * IO and the panel itself. The optional I2C touch controller is initialized
 * separately by init_touch(). Pixel data is pushed by the framebuffer subclass
 * AXS15231B_QSPI_FB; this class only owns the hardware handles.
 *
 * The panel and IO handles are static: there is one physical display, shared by
 * every instance of the driver.
 */
class AXS15231B_QSPI {
protected:
    /// Writes the MADCTL (0x36) register: row/column order, swap, BGR and refresh direction.
    void memory_access_control(uint8_t my, uint8_t mx, uint8_t mv, uint8_t ml, uint8_t bgr_val, uint8_t mh);

public:
    inline static esp_lcd_panel_handle_t panel_handle = NULL;
    /// Counting semaphore given by the transfer-done ISR, one token per completed strip.
    inline static SemaphoreHandle_t trans_done_sem = NULL;
    static constexpr const char *TAG = "AXS_LCD";

    // MADCTL (0x36) bits
    static constexpr uint8_t MADCTL_MY  = 0x80;
    static constexpr uint8_t MADCTL_MX  = 0x40;
    static constexpr uint8_t MADCTL_MV  = 0x20;
    static constexpr uint8_t MADCTL_BGR = 0x08;

    inline static esp_lcd_panel_io_handle_t io_handle = NULL;
    esp_lcd_touch_handle_t touch_handle = NULL;

    /// Requested orientation; 90/270 degrees are completed in software by GFX_FB.
    Rotation rotation = Rotation::DEGREE_0;

    /// Panel IO callback running in ISR context: releases one semaphore token per finished transfer.
    static bool on_color_trans_done(esp_lcd_panel_io_handle_t io,
            esp_lcd_panel_io_event_data_t *edata, void *user_ctx)
    {
        BaseType_t task_woken = pdFALSE;
        if (trans_done_sem) {
            xSemaphoreGiveFromISR(trans_done_sem, &task_woken);
        }
        return task_woken == pdTRUE;
    };

    /// Initializes backlight, QSPI bus, panel IO and the panel. bits_per_pixel: 16 (RGB565) or >= 18 (RGB888).
    AXS15231B_QSPI( uint8_t bits_per_pixel = 16);

    /// Brings up the I2C touch controller, applying the current rotation to its axis mapping.
    bool init_touch();
    /// Applies the hardware part of the rotation (0 or 180 degrees) through MADCTL.
    bool set_rotation(Rotation rot);


    /// FreeRTOS task polling the touch controller and logging every detected point.
    static void touch_task(void *arg);
};
