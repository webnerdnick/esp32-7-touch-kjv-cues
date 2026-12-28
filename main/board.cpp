#include "board.h"

#include <cinttypes>
#include <mutex>

#include "driver/gpio.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_psram.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "board";

namespace {

constexpr gpio_num_t kSda = GPIO_NUM_8;
constexpr gpio_num_t kScl = GPIO_NUM_9;
constexpr gpio_num_t kTouchInt = GPIO_NUM_4;
constexpr gpio_num_t kSdMosi = GPIO_NUM_11;
constexpr gpio_num_t kSdSck = GPIO_NUM_12;
constexpr gpio_num_t kSdMiso = GPIO_NUM_13;

// The CH422G has no register addresses: each function is its own I2C
// "address". 0x24 sets the mode, 0x38 writes the eight EXIO outputs.
constexpr uint8_t kCh422Mode = 0x24;
constexpr uint8_t kCh422Out = 0x38;
constexpr uint8_t kModeOutputs = 0x01;  // EXIO0-7 as push-pull outputs

constexpr uint8_t kTouchReset = 1 << 1;
constexpr uint8_t kBacklight = 1 << 2;
constexpr uint8_t kLcdReset = 1 << 3;
constexpr uint8_t kSdCs = 1 << 4;
constexpr uint8_t kCanSelect = 1 << 5;  // high = CAN transceiver, low = USB port

i2c_master_bus_handle_t g_bus;
i2c_master_dev_handle_t g_mode_dev;
i2c_master_dev_handle_t g_out_dev;
std::mutex g_exp_mu;
uint8_t g_out = 0;  // last value written to the outputs

bool write_out(uint8_t value)
{
    std::lock_guard<std::mutex> lock(g_exp_mu);
    const esp_err_t err = i2c_master_transmit(g_out_dev, &value, 1, 100);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "CH422G write failed: %s", esp_err_to_name(err));
        return false;
    }
    g_out = value;
    return true;
}

void set_bits(uint8_t bits, bool on)
{
    uint8_t v;
    {
        std::lock_guard<std::mutex> lock(g_exp_mu);
        v = on ? (g_out | bits) : (g_out & ~bits);
    }
    write_out(v);
}

i2c_master_dev_handle_t add_device(uint8_t addr)
{
    i2c_device_config_t cfg = {};
    cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    cfg.device_address = addr;
    cfg.scl_speed_hz = 400000;
    i2c_master_dev_handle_t dev = nullptr;
    ESP_ERROR_CHECK(i2c_master_bus_add_device(g_bus, &cfg, &dev));
    return dev;
}

sdmmc_card_t *g_card;
bool g_spi_ready;

}  // namespace

void board_log_system_info()
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    ESP_LOGI(TAG, "chip: ESP32-S3 rev %d, %d cores", chip.revision, chip.cores);
    uint32_t flash_size = 0;
    esp_flash_get_size(nullptr, &flash_size);
    ESP_LOGI(TAG, "flash: %" PRIu32 " MB, psram: %u KB", flash_size / (1024 * 1024),
             (unsigned)(esp_psram_get_size() / 1024));
    esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, nullptr);
    for (; it; it = esp_partition_next(it)) {
        const esp_partition_t *p = esp_partition_get(it);
        ESP_LOGI(TAG, "partition %-9s @0x%06" PRIx32 " %" PRIu32 " KB", p->label, p->address, p->size / 1024);
    }
    esp_partition_iterator_release(it);
}

void board_init()
{
    i2c_master_bus_config_t bus_cfg = {};
    bus_cfg.i2c_port = I2C_NUM_0;
    bus_cfg.sda_io_num = kSda;
    bus_cfg.scl_io_num = kScl;
    bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_cfg.glitch_ignore_cnt = 7;
    bus_cfg.flags.enable_internal_pullup = true;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &g_bus));

    g_mode_dev = add_device(kCh422Mode);
    g_out_dev = add_device(kCh422Out);
    const uint8_t mode = kModeOutputs;
    if (i2c_master_transmit(g_mode_dev, &mode, 1, 100) != ESP_OK) {
        ESP_LOGE(TAG, "CH422G not answering: no backlight or touch");
        return;
    }

    // GT911 address select: INT held low through the end of reset picks
    // 0x5D. Touch in reset, LCD out of reset, backlight off.
    gpio_config_t io = {};
    io.pin_bit_mask = 1ULL << kTouchInt;
    io.mode = GPIO_MODE_OUTPUT;
    gpio_config(&io);
    gpio_set_level(kTouchInt, 0);
    write_out(kLcdReset);
    vTaskDelay(pdMS_TO_TICKS(20));
    write_out(kLcdReset | kTouchReset);  // SD selected (CS low), USB port on
    vTaskDelay(pdMS_TO_TICKS(60));
    gpio_set_direction(kTouchInt, GPIO_MODE_INPUT);
    vTaskDelay(pdMS_TO_TICKS(50));

    int found = 0;
    for (uint8_t addr = 0x08; addr < 0x78; addr++) {
        if (i2c_master_probe(g_bus, addr, 20) == ESP_OK) {
            ESP_LOGI(TAG, "i2c 0x%02X", addr);
            found++;
        }
    }
    ESP_LOGI(TAG, "i2c scan: %d device(s) (CH422G answers on 0x20-0x3F, GT911 on 0x5D)", found);
}

i2c_master_bus_handle_t board_i2c()
{
    return g_bus;
}

void board_backlight(bool on)
{
    set_bits(kBacklight, on);
}

bool board_sd_mount()
{
    if (g_card) return true;
    set_bits(kSdCs, false);  // selected for good
    if (!g_spi_ready) {
        spi_bus_config_t bus = {};
        bus.mosi_io_num = kSdMosi;
        bus.miso_io_num = kSdMiso;
        bus.sclk_io_num = kSdSck;
        bus.quadwp_io_num = -1;
        bus.quadhd_io_num = -1;
        bus.max_transfer_sz = 4096;
        const esp_err_t err = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "SPI bus: %s", esp_err_to_name(err));
            return false;
        }
        g_spi_ready = true;
    }
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI2_HOST;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.gpio_cs = SDSPI_SLOT_NO_CS;
    slot.host_id = SPI2_HOST;
    esp_vfs_fat_sdmmc_mount_config_t mount = {};
    mount.format_if_mount_failed = false;
    mount.max_files = 4;
    mount.allocation_unit_size = 16 * 1024;
    const esp_err_t err = esp_vfs_fat_sdspi_mount(kSdMountPoint, &host, &slot, &mount, &g_card);
    if (err != ESP_OK) {
        g_card = nullptr;
        return false;
    }
    return true;
}

void board_sd_unmount()
{
    if (!g_card) return;
    esp_vfs_fat_sdcard_unmount(kSdMountPoint, g_card);
    g_card = nullptr;
}

sdmmc_card_t *board_sd_card()
{
    return g_card;
}
