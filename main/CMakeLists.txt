idf_component_register( SRCS  "main.cpp" "test_helper.cpp" 
                              "../libs/AXS15231B_QSPI.cpp" 
                              "../libs/SDCARD.cpp" 
                              "../libs/audio/AudioPlayer.cpp" 
                              "../libs/audio/Mp3Decoder.cpp" 
                              "../libs/audio/WavDecoder.cpp"
                       INCLUDE_DIRS "."
                       REQUIRES esp_lcd_axs15231b driver esp_lcd esp_timer esp_jpeg
                            fatfs vfs sdmmc esp_driver_sdspi esp_driver_spi )
