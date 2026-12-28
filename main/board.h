#pragma once

// Waveshare ESP32-S3-Touch-LCD-7: I2C bus, the CH422G I/O expander and the
// microSD card.
//
// The CH422G (on the I2C bus) drives the lines the RGB panel left no GPIOs
// for:
//   EXIO1 touch reset   EXIO2 backlight   EXIO3 LCD reset
//   EXIO4 microSD CS    EXIO5 USB (low) / CAN (high) on GPIO19/20

#include <cstdint>

#include "driver/i2c_master.h"
#include "sdmmc_cmd.h"

constexpr int kScreenW = 800;
constexpr int kScreenH = 480;

void board_log_system_info();

// I2C up, expander set, LCD out of reset, the GT911 touch reset so it
// answers at 0x5D, USB on the native port. Backlight stays off until
// board_backlight(true).
void board_init();
i2c_master_bus_handle_t board_i2c();

// Backlight on/off (it's not dimmable on this board).
void board_backlight(bool on);

// microSD over SPI (GPIO11/12/13); its chip select is held low through the
// expander, since nothing else shares the bus.
constexpr const char *kSdMountPoint = "/sdcard";
bool board_sd_mount();
void board_sd_unmount();
sdmmc_card_t *board_sd_card();  // null when not mounted
