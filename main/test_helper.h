#pragma once

// AXS15231B_QSPI_FB is a template class, so its header must be included here:
// otherwise the compiler cannot parse the signatures below.
#include "../libs/AXS15231B_QSPI_FB.h"
#include "../libs/sdcard.h"
#include "../libs/audio/AudioPlayer.h"

/// Demo routines exercising the display, the SD card and the audio player.
/// Each one is self-contained and can be called from app_main() instead of the others.
namespace test {
    /// Renders a long Lorem ipsum paragraph with a bitmap font (wrapping demo).
    void text(AXS15231B_QSPI_FB<16>& tft);
    /// Draws the primitives demo: ellipses, rectangles and a fan of lines.
    void draw(AXS15231B_QSPI_FB<16>& tft);
    /// Polls the touch controller and prints the coordinates of every new press.
    void touch(AXS15231B_QSPI_FB<16>& tft);
    /// JPEG slideshow over /sdcard/PIC, one image every two seconds.
    void gallery(AXS15231B_QSPI_FB<16>& tft, SDCARD& sd);
    /// Plays the first MJPEG file found in /sdcard/MJPEG at 10 FPS.
    void videos(AXS15231B_QSPI_FB<16>& tft, SDCARD& sd);
    /// Plays every WAV file in /sdcard/WAV in order.
    void player_wav(AudioPlayer& player, SDCARD& sd);
    /// Plays the first MP3 file found in /sdcard/music.
    void player_mp3(AudioPlayer& player, SDCARD& sd);
}
