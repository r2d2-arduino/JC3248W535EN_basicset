#include <cstdio>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_log.h"

#include "../images/mount320x480_16b.h"
#include "../libs/AXS15231B_QSPI_FB.h"
#include "../libs/SDCARD.h"


#include "test_helper.h"

static const char* TAG = "MAIN";

/// Optional background task: logs the playback position once per second.
/// Pass a pointer to the AudioPlayer as the task argument.
static void monitor_task(void* arg) {
    auto* p = (AudioPlayer*)arg;
    while (true) {
        uint32_t pos = p->getPositionMs() / 1000;
        uint32_t dur = p->getDurationMs() / 1000;
        ESP_LOGI("MON", "%02lu:%02lu / %02lu:%02lu",
                 (unsigned long)(pos / 60), (unsigned long)(pos % 60),
                 (unsigned long)(dur / 60), (unsigned long)(dur % 60));
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

/// Player instance shared by app_main() and audio_task().
AudioPlayer player;


/// Demo task: plays one MP3 track and deletes itself afterwards.
void audio_task(void* pvParameters) {

    player.setVolume(20);
    player.init();
    player.playMp3File("/sdcard/music/24KGOL~1.MP3");

    vTaskDelete(NULL); // Delete the task once the track is over
}

// Entry point: bring up the display, run one of the demos, then mount the SD card.
// The demo calls below are mutually exclusive - uncomment the one you want to run.
extern "C" void app_main(void) {

    // Display: RGB565 framebuffer, 180 degree orientation
    AXS15231B_QSPI_FB<16> tft( Rotation::DEGREE_180 );

    tft.fill_screen( tft.get_color(Colors::BLACK) );

    // Measure the drawing time only; the transfer is timed separately by show()
    uint64_t start_time = esp_timer_get_time();

    //test::text(tft);
    test::draw(tft);
    //tft.draw_image(0, 0, 320, 480, mount320x480);


    uint64_t elapsed_us = esp_timer_get_time() - start_time;
    float elapsed_ms = elapsed_us / 1000.0f;

    tft.show();
    printf("Draw screen time: %.1f ms (%llu us)\n", elapsed_ms, elapsed_us);

    vTaskDelay(pdMS_TO_TICKS(3000));

    // Storage: the demos below read their media from the card
    SDCARD sd;
    if (sd.mount() != ESP_OK) {
        ESP_LOGE("MAIN", "Failed to mount the SD card");
        return;
    }

    //sd.list_files("/sdcard/PIC");
    //sd.list_files("/sdcard/music");

    //test::gallery(tft, sd);
    //test::videos(tft, sd);

    //xTaskCreate(audio_task, "audio_task", 1024 * 32, NULL, 5, NULL);

    /*AudioPlayer player;
    player.setVolume(50);

    //test::player_wav(player, sd);
    //test::player_mp3(player, sd);

    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }*/

    ESP_LOGI(TAG, " === END === ");

}


// *** S3 FB 16 320x480 *** //
// show 21.6 ( 60 rows, 40 MHz )
// text 10.0
// draw 19.6
// imag 24.8
