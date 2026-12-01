#include "SDCARD.h"
#include "esp_log.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <fstream>
#include <sstream>
#include <algorithm>  // std::sort
#include <cctype>     // std::tolower

static const char *TAG = "SDCARD";

SDCARD::SDCARD() {
    _host = SDSPI_HOST_DEFAULT();
    _host.slot = SD_SPI_HOST;
    //_host.max_freq_khz = 30 * 1000;
}

SDCARD::~SDCARD() {
    unmount();
}

// Mount sequence: SPI bus -> sdspi device -> FAT filesystem registered in the VFS.
// On any failure the bus is released again so a retry starts from a clean state.
esp_err_t SDCARD::mount(void) {
    if (_mounted) {
        ESP_LOGW(TAG, "SD card already mounted");
        return ESP_OK;
    }

    esp_err_t ret;

    // No auto-format: a card with an unknown filesystem must not be wiped
    esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 5,
        .allocation_unit_size = 16 * 1024
    };

    ESP_LOGI(TAG, "Initializing SD card on JC3248W535");

    // Dedicated SPI bus for the card (the display owns SPI2 in quad mode)
    spi_bus_config_t bus_cfg = {
        .mosi_io_num = PIN_NUM_MOSI,
        .miso_io_num = PIN_NUM_MISO,
        .sclk_io_num = PIN_NUM_CLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4000,
    };

    ret = spi_bus_initialize((spi_host_device_t)_host.slot, &bus_cfg, SDSPI_DEFAULT_DMA);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize the SPI bus");
        return ret;
    }

    vTaskDelay(pdMS_TO_TICKS(100));

    sdspi_device_config_t slot_config = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_config.gpio_cs = (gpio_num_t) PIN_NUM_CS;
    slot_config.host_id = (spi_host_device_t) _host.slot;

    // Card identification plus FAT mount under _mount_point
    ESP_LOGI(TAG, "Mounting the filesystem...");
    ret = esp_vfs_fat_sdspi_mount(_mount_point, &_host, &slot_config, &mount_config, &_card);


    //vTaskDelay(pdMS_TO_TICKS(300));   // helps with unstable cards

    if (ret != ESP_OK) {
        if (ret == ESP_FAIL) {
            ESP_LOGE(TAG, "Failed to mount the filesystem. The card may not be FAT-formatted. "
                          "Try .format_if_mount_failed = true (warning: this erases the card).");
        } else {
            ESP_LOGE(TAG, "Card init error (%s). Check the wiring and the pull-up resistors.",
                     esp_err_to_name(ret));
        }
        spi_bus_free((spi_host_device_t) _host.slot);
        return ret;
    }

    ESP_LOGI(TAG, "Filesystem mounted successfully!");
    sdmmc_card_print_info(stdout, _card);
    _mounted = true;
    return ESP_OK;
}

esp_err_t SDCARD::unmount(void) {
    if (!_mounted) {
        return ESP_OK;
    }

    esp_err_t ret = esp_vfs_fat_sdcard_unmount(_mount_point, _card);
    if (ret == ESP_OK) {
        spi_bus_free((spi_host_device_t)_host.slot);
        _mounted = false;
        _card = nullptr;
        ESP_LOGI(TAG, "SD card unmounted");
    } else {
        ESP_LOGE(TAG, "Unmount error: %s", esp_err_to_name(ret));
    }
    return ret;
}

void SDCARD::list_files(const char *path) {
    DIR *dir = opendir(path);
    if (!dir) {
        ESP_LOGE(TAG, "Failed to open directory %s", path);
        return;
    }

    struct dirent *entry;
    ESP_LOGI(TAG, "Files in %s:", path);
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }

        char full_path[512];
        snprintf(full_path, sizeof(full_path), "%s/%s", path, entry->d_name);
        struct stat st;
        if (stat(full_path, &st) == 0) {
            ESP_LOGI(TAG, "  %s (%ld bytes)", entry->d_name, st.st_size);
        } else {
            ESP_LOGI(TAG, "  %s", entry->d_name);
        }
    }
    closedir(dir);
    ESP_LOGI(TAG, "--- End of list ---");
}



bool SDCARD::read_file(const char* path, std::string& out) {
    FILE* f = fopen(path, "rb");
    if (!f) {
        ESP_LOGE(TAG, "Failed to open file: %s", path);
        return false;
    }

    // Determine the size, then read the whole file in one go
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    out.resize(size);
    size_t read = fread(&out[0], 1, size, f);
    fclose(f);

    if (read != (size_t)size) {
        ESP_LOGE(TAG, "Read %u of %ld bytes", (unsigned)read, size);
        return false;
    }

    ESP_LOGI(TAG, "Read %ld bytes from %s", size, path);
    return true;
}

bool SDCARD::write_file(const char* path, const std::string& data) {
    FILE* f = fopen(path, "wb");
    if (!f) {
        ESP_LOGE(TAG, "Failed to create file: %s", path);
        return false;
    }

    size_t written = fwrite(data.data(), 1, data.size(), f);
    fclose(f);

    if (written != data.size()) {
        ESP_LOGE(TAG, "Wrote %u of %u bytes", (unsigned)written, (unsigned)data.size());
        return false;
    }

    ESP_LOGI(TAG, "Wrote %u bytes to %s", (unsigned)written, path);
    return true;
}

bool SDCARD::read_lines(const char* path, std::vector<std::string>& lines) {
    FILE* f = fopen(path, "r");
    if (!f) return false;

    char buf[256];
    while (fgets(buf, sizeof(buf), f)) {
        // Strip trailing \n and \r
        size_t len = strlen(buf);
        while (len > 0 && (buf[len-1] == '\n' || buf[len-1] == '\r')) {
            buf[--len] = '\0';
        }
        lines.emplace_back(buf);
    }
    fclose(f);
    return true;
}

bool SDCARD::file_exists(const char* path) {
    struct stat st;
    return stat(path, &st) == 0;
}

bool SDCARD::read_bin(const char* path, uint8_t* buf, size_t buf_size, size_t& out_size) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;

    out_size = fread(buf, 1, buf_size, f);
    fclose(f);
    return true;
}

// Helper: case-insensitive file extension check
bool SDCARD::has_extension(const std::string& filename, const char* ext) {
    if (!ext || ext[0] == '\0') return true;  // An empty filter accepts everything

    size_t ext_len = strlen(ext);
    if (filename.size() < ext_len) return false;

    // Compare the last ext_len characters in lower case
    for (size_t i = 0; i < ext_len; i++) {
        char c1 = std::tolower(filename[filename.size() - ext_len + i]);
        char c2 = std::tolower(ext[i]);
        if (c1 != c2) return false;
    }
    return true;
}

// Directory scan: skip "." / "..", apply the extension filter, build full paths.
// The result is sorted by name so that a slideshow or playlist has a stable order.
std::vector<std::string> SDCARD::get_file_list(const char *path,
                                                const char *extension_filter,
                                                bool sort) {
    std::vector<std::string> result;

    DIR *dir = opendir(path);
    if (!dir) {
        ESP_LOGE("SDCARD", "Failed to open directory %s", path);
        return result;
    }

    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        // Skip "." and ".."
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }

        std::string name = entry->d_name;

        // Apply the extension filter
        if (!has_extension(name, extension_filter)) {
            continue;
        }

        // Build the full path
        char full_path[512];
        snprintf(full_path, sizeof(full_path), "%s/%s", path, name.c_str());
        result.emplace_back(full_path);
    }

    closedir(dir);

    // Sort by file name
    if (sort) {
        std::sort(result.begin(), result.end());
    }

    ESP_LOGI("SDCARD", "Found %u files in %s", (unsigned)result.size(), path);
    return result;
}
