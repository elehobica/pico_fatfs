#include "../common/benchmark.h"

int main()
{
    // default for a board wired for both SPI and SDIO:
    //   SPI:  SCK GP2, MOSI GP3, MISO GP4, CS GP7 (spi0)
    //   SDIO: CLK GP2, CMD GP3, DAT0 - DAT3 GP4 - GP7 (pio0)
    pico_fatfs_load_auto_default();
    pico_fatfs_spi_config_t spi_config;
    pico_fatfs_get_spi_config(&spi_config);
    pico_fatfs_sdio_config_t sdio_config;
    pico_fatfs_get_sdio_config(&sdio_config);

    // upper limit of SD clock: no limit (41.67 MHz for rp2040, 50 MHz for rp2350) with 22 ohm on CLK (see README.md).
    // Lower it for another circuit if needed, e.g. 31250 * KHZ. Switched by 's' at the prompt
    sdio_config.clk_fast = SDIO_CLK_FAST_DEFAULT;

    // modify below if customized configuration is needed
    //spi_config.pin_cs = 5;
    //sdio_config.pin_dat0 = 8;
    //sdio_config.pio = pio1;
    //sdio_config.high_speed = false;
    const uint pin_cs_alt = PIN_SPI0_CS_DEFAULT;  // GP5: CS of a board wired for SPI only, switched by 'c' at the prompt
    const uint pin_power_n = 8;  // gate of P-channel MOSFET for the power of the card (Low: ON, High: OFF)

    while (true) {
        benchmark(spi_config, sdio_config, pin_cs_alt, pin_power_n);
    }

    return 0;
}
