#pragma once

#include "tf_card.h"

int benchmark(pico_fatfs_spi_config_t config);

#if PICO_FATFS_SDIO
// for SPI, SPI PIO, SDIO and AUTO, selected at the prompt
// pin_cs_alt: CS pin used for SPI instead of spi_config.pin_cs when switched by 'c' at the prompt (not for AUTO)
//   the same pin as spi_config.pin_cs disables 'c'
// pin_power_n: gate of P-channel MOSFET to switch the power of the card (Low: ON, High: OFF), OFF between the tests
int benchmark(const pico_fatfs_spi_config_t& spi_config, const pico_fatfs_sdio_config_t& sdio_config, uint pin_cs_alt, uint pin_power_n);
#endif
