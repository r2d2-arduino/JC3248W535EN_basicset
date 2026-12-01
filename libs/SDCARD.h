#pragma once
#include <cstring>
#include <sys/unistd.h>
#include <sys/stat.h>
#include <dirent.h>
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string>
#include <vector>

#define MOUNT_POINT "/sdcard"

// SD card slot pins on the JC3248W535 board
#define PIN_NUM_MISO 13
#define PIN_NUM_MOSI 11
#define PIN_NUM_CLK  12
#define PIN_NUM_CS   10

// SPI3_HOST is used so the card does not share a bus with the display (QSPI on SPI2_HOST)
#define SD_SPI_HOST  SPI3_HOST

/**
 * FAT-formatted SD card attached over SPI (sdspi host).
 *
 * mount() initializes the SPI bus and registers the card under MOUNT_POINT in
 * the VFS, after which the regular stdio calls work on "/sdcard/..." paths.
 * On top of that the class offers directory listing with an extension filter
 * and a few convenience helpers for text and binary files.
 *
 * The destructor unmounts the card and frees the SPI bus.
 */
class SDCARD {
public:
    /// Configures the sdspi host for SD_SPI_HOST; nothing is mounted yet.
    SDCARD();
    /// Unmounts the card and frees the SPI bus.
    ~SDCARD();
    /// Initializes the SPI bus and mounts the FAT filesystem. Repeated calls are a no-op.
    esp_err_t mount(void);
    /// Unmounts the filesystem and releases the SPI bus. Safe to call when not mounted.
    esp_err_t unmount(void);

    /// Logs every entry of a directory with its size (debug helper).
    void list_files(const char *path = MOUNT_POINT);

    /**
     * Collects the full paths of the files in a directory.
     *
     * @param path             directory to scan, e.g. "/sdcard/PIC"
     * @param extension_filter if not NULL, only files with this extension are kept
     *                         (case-insensitive, e.g. ".jpg"); NULL accepts everything
     * @param sort             sort the resulting list by name
     * @return list of full paths; empty when the directory cannot be opened
     */
    std::vector<std::string> get_file_list(const char *path,
                                            const char *extension_filter = nullptr,
                                            bool sort = true);

    /// Reads a whole text/binary file into a string.
    bool read_file(const char* path, std::string& out);
    /// Creates or truncates a file and writes the given data.
    bool write_file(const char* path, const std::string& data);
    /// Reads a text file line by line, stripping trailing CR/LF.
    bool read_lines(const char* path, std::vector<std::string>& lines);
    /// True when the path exists (stat succeeds).
    bool file_exists(const char* path);
    /// Reads up to buf_size bytes into buf and reports the actual count in out_size.
    bool read_bin(const char* path, uint8_t* buf, size_t buf_size, size_t& out_size);

private:
    sdmmc_card_t* _card = nullptr;
    sdmmc_host_t  _host;
    bool          _mounted = false;
    const char*   _mount_point = MOUNT_POINT;

    /// Case-insensitive check of the file extension; an empty filter accepts any name.
    static bool has_extension(const std::string& filename, const char* ext);
};
