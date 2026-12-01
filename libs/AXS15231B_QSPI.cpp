#include "AXS15231B_QSPI.h"
#include <stdio.h>
#include "esp_rom_sys.h"
#include "esp_lcd_touch.h" // Touch controller driver
#include "driver/i2c_master.h"      // I2C master bus

// Brings the panel up in four stages: backlight, QSPI bus, panel IO, panel init.
// The vendor register table below is the sequence supplied by the board vendor;
// it must be sent as-is before any pixel data is accepted.
AXS15231B_QSPI::AXS15231B_QSPI( uint8_t bits_per_pixel ){
    ESP_LOGI(TAG, "=== AXS15231B display init ===");

    uint8_t bytes_pp = (bits_per_pixel >= 18) ? 3 : 2;

    /* 1. Backlight: plain GPIO, always full brightness */
    gpio_set_direction((gpio_num_t)LCD_PIN_BL, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t)LCD_PIN_BL, 1);

    /* 2. Transfer tracking: up to 4 strips may be in flight */
    //trans_done_sem = xSemaphoreCreateBinary();
    trans_done_sem = xSemaphoreCreateCounting(4, 0);

    /* 3. QSPI bus: four data lines, no DC pin, DMA sized for one strip */
    ESP_LOGI(TAG, "Initializing QSPI bus");
    spi_bus_config_t buscfg = {};
    buscfg.sclk_io_num     = LCD_PIN_PCLK;
    buscfg.data0_io_num    = LCD_PIN_DATA0;
    buscfg.data1_io_num    = LCD_PIN_DATA1;
    buscfg.data2_io_num    = LCD_PIN_DATA2;
    buscfg.data3_io_num    = LCD_PIN_DATA3;
    buscfg.data4_io_num    = -1;
    buscfg.data5_io_num    = -1;
    buscfg.data6_io_num    = -1;
    buscfg.data7_io_num    = -1;
    buscfg.max_transfer_sz = LCD_V_RES * STRIP_LINES * bytes_pp; // STRIP_LINES rows
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &buscfg, SPI_DMA_CH_AUTO));

    /* 4. Panel IO: 32-bit command phase, quad mode, ISR signals completed strips */
    ESP_LOGI(TAG, "Creating panel IO");
    esp_lcd_panel_io_spi_config_t io_config = {};
    io_config.cs_gpio_num       = LCD_PIN_CS;
    io_config.dc_gpio_num       = -1;           // not used in QSPI mode
    io_config.spi_mode          = 3;
    io_config.pclk_hz           = PCLK_MHZ * 1000 * 1000;
    io_config.trans_queue_depth = 2;
    io_config.lcd_cmd_bits      = 32;           // QSPI: the command phase is 32 bits wide
    io_config.lcd_param_bits    = 8;
    io_config.flags.quad_mode   = true;
    io_config.on_color_trans_done = on_color_trans_done;
    io_config.user_ctx          = NULL;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST,
                                             &io_config, &io_handle));

    /* 5. AXS15231B panel: vendor-specific power/gamma/timing registers */
    ESP_LOGI(TAG, "Creating AXS15231B panel");
    static const axs15231b_lcd_init_cmd_t lcd_init_cmds[] = {
        {0xBB, (uint8_t []){0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5A, 0xA5}, 8, 0},
        {0xA0, (uint8_t []){0xC0, 0x10, 0x00, 0x02, 0x00, 0x00, 0x04, 0x3F, 0x20, 0x05, 0x3F, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00}, 17, 0},
        {0xA2, (uint8_t []){0x30, 0x3C, 0x24, 0x14, 0xD0, 0x20, 0xFF, 0xE0, 0x40, 0x19, 0x80, 0x80, 0x80, 0x20, 0xf9, 0x10, 0x02, 0xff, 0xff, 0xF0, 0x90, 0x01, 0x32, 0xA0, 0x91, 0xE0, 0x20, 0x7F, 0xFF, 0x00, 0x5A}, 31, 0},
        {0xD0, (uint8_t []){0xE0, 0x40, 0x51, 0x24, 0x08, 0x05, 0x10, 0x01, 0x20, 0x15, 0x42, 0xC2, 0x22, 0x22, 0xAA, 0x03, 0x10, 0x12, 0x60, 0x14, 0x1E, 0x51, 0x15, 0x00, 0x8A, 0x20, 0x00, 0x03, 0x3A, 0x12}, 30, 0},
        {0xA3, (uint8_t []){0xA0, 0x06, 0xAa, 0x00, 0x08, 0x02, 0x0A, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x55, 0x55}, 22, 0},
        {0xC1, (uint8_t []){0x31, 0x04, 0x02, 0x02, 0x71, 0x05, 0x24, 0x55, 0x02, 0x00, 0x41, 0x00, 0x53, 0xFF, 0xFF, 0xFF, 0x4F, 0x52, 0x00, 0x4F, 0x52, 0x00, 0x45, 0x3B, 0x0B, 0x02, 0x0d, 0x00, 0xFF, 0x40}, 30, 0},
        {0xC3, (uint8_t []){0x00, 0x00, 0x00, 0x50, 0x03, 0x00, 0x00, 0x00, 0x01, 0x80, 0x01}, 11, 0},
        {0xC4, (uint8_t []){0x00, 0x24, 0x33, 0x80, 0x00, 0xea, 0x64, 0x32, 0xC8, 0x64, 0xC8, 0x32, 0x90, 0x90, 0x11, 0x06, 0xDC, 0xFA, 0x00, 0x00, 0x80, 0xFE, 0x10, 0x10, 0x00, 0x0A, 0x0A, 0x44, 0x50}, 29, 0},
        {0xC5, (uint8_t []){0x18, 0x00, 0x00, 0x03, 0xFE, 0x3A, 0x4A, 0x20, 0x30, 0x10, 0x88, 0xDE, 0x0D, 0x08, 0x0F, 0x0F, 0x01, 0x3A, 0x4A, 0x20, 0x10, 0x10, 0x00}, 23, 0},
        {0xC6, (uint8_t []){0x05, 0x0A, 0x05, 0x0A, 0x00, 0xE0, 0x2E, 0x0B, 0x12, 0x22, 0x12, 0x22, 0x01, 0x03, 0x00, 0x3F, 0x6A, 0x18, 0xC8, 0x22}, 20, 0},
        {0xC7, (uint8_t []){0x50, 0x32, 0x28, 0x00, 0xa2, 0x80, 0x8f, 0x00, 0x80, 0xff, 0x07, 0x11, 0x9c, 0x67, 0xff, 0x24, 0x0c, 0x0d, 0x0e, 0x0f}, 20, 0},
        {0xC9, (uint8_t []){0x33, 0x44, 0x44, 0x01}, 4, 0},
        {0xCF, (uint8_t []){0x2C, 0x1E, 0x88, 0x58, 0x13, 0x18, 0x56, 0x18, 0x1E, 0x68, 0x88, 0x00, 0x65, 0x09, 0x22, 0xC4, 0x0C, 0x77, 0x22, 0x44, 0xAA, 0x55, 0x08, 0x08, 0x12, 0xA0, 0x08}, 27, 0},
        {0xD5, (uint8_t []){0x40, 0x8E, 0x8D, 0x01, 0x35, 0x04, 0x92, 0x74, 0x04, 0x92, 0x74, 0x04, 0x08, 0x6A, 0x04, 0x46, 0x03, 0x03, 0x03, 0x03, 0x82, 0x01, 0x03, 0x00, 0xE0, 0x51, 0xA1, 0x00, 0x00, 0x00}, 30, 0},
        {0xD6, (uint8_t []){0x10, 0x32, 0x54, 0x76, 0x98, 0xBA, 0xDC, 0xFE, 0x93, 0x00, 0x01, 0x83, 0x07, 0x07, 0x00, 0x07, 0x07, 0x00, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x00, 0x84, 0x00, 0x20, 0x01, 0x00}, 30, 0},
        {0xD7, (uint8_t []){0x03, 0x01, 0x0b, 0x09, 0x0f, 0x0d, 0x1E, 0x1F, 0x18, 0x1d, 0x1f, 0x19, 0x40, 0x8E, 0x04, 0x00, 0x20, 0xA0, 0x1F}, 19, 0},
        {0xD8, (uint8_t []){0x02, 0x00, 0x0a, 0x08, 0x0e, 0x0c, 0x1E, 0x1F, 0x18, 0x1d, 0x1f, 0x19}, 12, 0},
        {0xD9, (uint8_t []){0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F}, 12, 0},
        {0xDD, (uint8_t []){0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F}, 12, 0},
        {0xDF, (uint8_t []){0x44, 0x73, 0x4B, 0x69, 0x00, 0x0A, 0x02, 0x90}, 8,  0},
        {0xE0, (uint8_t []){0x3B, 0x28, 0x10, 0x16, 0x0c, 0x06, 0x11, 0x28, 0x5c, 0x21, 0x0D, 0x35, 0x13, 0x2C, 0x33, 0x28, 0x0D}, 17, 0},
        {0xE1, (uint8_t []){0x37, 0x28, 0x10, 0x16, 0x0b, 0x06, 0x11, 0x28, 0x5C, 0x21, 0x0D, 0x35, 0x14, 0x2C, 0x33, 0x28, 0x0F}, 17, 0},
        {0xE2, (uint8_t []){0x3B, 0x07, 0x12, 0x18, 0x0E, 0x0D, 0x17, 0x35, 0x44, 0x32, 0x0C, 0x14, 0x14, 0x36, 0x3A, 0x2F, 0x0D}, 17, 0},
        {0xE3, (uint8_t []){0x37, 0x07, 0x12, 0x18, 0x0E, 0x0D, 0x17, 0x35, 0x44, 0x32, 0x0C, 0x14, 0x14, 0x36, 0x32, 0x2F, 0x0F}, 17, 0},
        {0xE4, (uint8_t []){0x3B, 0x07, 0x12, 0x18, 0x0E, 0x0D, 0x17, 0x39, 0x44, 0x2E, 0x0C, 0x14, 0x14, 0x36, 0x3A, 0x2F, 0x0D}, 17, 0},
        {0xE5, (uint8_t []){0x37, 0x07, 0x12, 0x18, 0x0E, 0x0D, 0x17, 0x39, 0x44, 0x2E, 0x0C, 0x14, 0x14, 0x36, 0x3A, 0x2F, 0x0F}, 17, 0},
        {0xA4, (uint8_t []){0x85, 0x85, 0x95, 0x82, 0xAF, 0xAA, 0xAA, 0x80, 0x10, 0x30, 0x40, 0x40, 0x20, 0xFF, 0x60, 0x30}, 16, 0},
        {0xA4, (uint8_t []){0x85, 0x85, 0x95, 0x85}, 4, 0},
        {0xBB, (uint8_t []){0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, 8, 0},
        {0x13, (uint8_t []){0x00}, 0, 0},        // Normal Display Mode ON
        {0x11, (uint8_t []){0x00}, 0, 120},      // Sleep Out
        //{0x2C, (uint8_t []){0x00, 0x00, 0x00, 0x00}, 4, 0},
        // Do NOT append 0x22 at the end!
    };

    // ...

    axs15231b_vendor_config_t vendor_config = {};
    vendor_config.init_cmds      = lcd_init_cmds;
    vendor_config.init_cmds_size = sizeof(lcd_init_cmds) / sizeof(axs15231b_lcd_init_cmd_t);
    vendor_config.flags.use_qspi_interface = 1;

    esp_lcd_panel_dev_config_t panel_config = {};
    panel_config.reset_gpio_num = LCD_PIN_RST;
    panel_config.rgb_ele_order  = LCD_RGB_ELEMENT_ORDER_RGB;   // switch to BGR if the colors look wrong
    panel_config.bits_per_pixel = bits_per_pixel;
    panel_config.vendor_config  = &vendor_config;
    ESP_ERROR_CHECK(esp_lcd_new_panel_axs15231b(io_handle, &panel_config, &panel_handle));

    /* 6. Reset, run the init sequence, then switch the display on */
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_handle));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel_handle));


    // Alternative way to set the pixel format: send 0x3A with the QSPI command encoding
    /*uint8_t colmod = (bits_per_pixel >= 18) ? 0x66 : 0x55;
    esp_lcd_panel_io_tx_param(io_handle, (0x02 << 24) | (0x3A << 8), &colmod, 1);

    esp_lcd_panel_io_tx_param(io_handle, (0x02 << 24) | (0x11 << 8), NULL, 0); // Sleep Out

    vTaskDelay(pdMS_TO_TICKS(120));*/

    //ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_handle, true));
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io_handle, (0x02 << 24) | (0x29 << 8), NULL, 0)); // DISPON

    ESP_LOGI(TAG, "Display initialized");
}

// The touch controller sits on its own I2C bus and reports coordinates in the
// native panel orientation, so the axis mapping has to follow set_rotation().
bool AXS15231B_QSPI::init_touch() {
    ESP_LOGI(TAG, "=== AXS15231B touch init ===");

    // 1. I2C master bus (external pull-ups are fitted on the board)
    i2c_master_bus_config_t i2c_bus_conf = {};
    i2c_bus_conf.clk_source = I2C_CLK_SRC_DEFAULT;
    i2c_bus_conf.i2c_port = I2C_NUM_0; // pick a free port
    i2c_bus_conf.sda_io_num = (gpio_num_t)TOUCH_SDA; // GPIO 4
    i2c_bus_conf.scl_io_num = (gpio_num_t)TOUCH_SCL; // GPIO 8
    i2c_bus_conf.glitch_ignore_cnt = 7;
    i2c_bus_conf.flags.enable_internal_pullup = false;

    i2c_master_bus_handle_t i2c_bus_handle = NULL;
    ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_conf, &i2c_bus_handle));

    // 2. Panel IO layer for the touch controller (I2C, 400 kHz)
    esp_lcd_panel_io_i2c_config_t io_config = ESP_LCD_TOUCH_IO_I2C_AXS15231B_CONFIG_EX(400000);


    esp_lcd_panel_io_handle_t touch_io_handle = NULL;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(i2c_bus_handle, &io_config, &touch_io_handle));

    // 3. Touch configuration: report range plus the axis mapping for the current rotation
    esp_lcd_touch_config_t tp_cfg = {};
    tp_cfg.x_max = LCD_H_RES;
    tp_cfg.y_max = LCD_V_RES;
    //tp_cfg.rst_gpio_num = -1; // set the reset pin if it is wired
    //tp_cfg.int_gpio_num = TOUCH_INT; // GPIO 3, enable for interrupt-driven reads
    tp_cfg.levels.reset = 0;
    tp_cfg.levels.interrupt = 0;

    switch (rotation) {
        case Rotation::DEGREE_90:
            tp_cfg.flags.swap_xy  = 1;
            tp_cfg.flags.mirror_x = 1;
            tp_cfg.flags.mirror_y = 0;
            break;
        case Rotation::DEGREE_180:
            tp_cfg.flags.swap_xy  = 0;
            tp_cfg.flags.mirror_x = 1;
            tp_cfg.flags.mirror_y = 1;
            break;
        case Rotation::DEGREE_270:
            tp_cfg.flags.swap_xy  = 1;
            tp_cfg.flags.mirror_x = 0;
            tp_cfg.flags.mirror_y = 1;
            break;
        default: // DEGREE_0
            tp_cfg.flags.swap_xy  = 0;
            tp_cfg.flags.mirror_x = 0;
            tp_cfg.flags.mirror_y = 0;
            break;
    }

    // 4. Create the touch handle used by esp_lcd_touch_read_data()/get_data()
    ESP_ERROR_CHECK(esp_lcd_touch_new_i2c_axs15231b(touch_io_handle, &tp_cfg, &touch_handle));

    ESP_LOGI(TAG, "Touch controller initialized");
    return true;
}

bool AXS15231B_QSPI::set_rotation(Rotation rot) {
    this->rotation = rot;

    // MADCTL can only flip both axes at once, so hardware covers 0 and 180 degrees;
    // the 90/270 cases are completed in software by GFX_FB::set_rotation().
    uint8_t madctl = 0x00;
    if (rot == Rotation::DEGREE_180 || rot == Rotation::DEGREE_270) {
        madctl = MADCTL_MX | MADCTL_MY;
    }

    esp_err_t err = esp_lcd_panel_io_tx_param(io_handle, (0x02 << 24) | (0x36 << 8), &madctl, 1);

    return err == ESP_OK;
}


// Simple polling loop: read the controller every 50 ms and log the first point.
void AXS15231B_QSPI::touch_task(void *arg) {
    // Recover the driver instance passed to xTaskCreate()
    AXS15231B_QSPI *self = static_cast<AXS15231B_QSPI*>(arg);

    while (1) {
        esp_lcd_touch_read_data(self->touch_handle);

        esp_lcd_touch_point_data_t points[1] =  {};//{0};
        uint8_t touch_cnt = 0;
        esp_lcd_touch_get_data(self->touch_handle, points, &touch_cnt, 1);

        if (touch_cnt > 0) {
            ESP_LOGI(TAG, "Touch: X=%d, Y=%d", points[0].x, points[0].y);
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
