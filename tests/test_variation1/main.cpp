#include "../common/benchmark.h"

int main()
{
    // pin assignments for Pimoroni Pico DV demo base board, for both SPI and SDIO:
    //   SPI:  SCK GP5, MOSI GP18, MISO GP19, CS GP22 (SPI PIO because the pins do not match SPI function)
    //   SDIO: CLK GP5, CMD GP18, DAT0 - DAT3 GP19 - GP22 (pio0)
    // modify below if customized configuration is needed
    const pico_fatfs_spi_config_t spi_config = {
        spi0,  // if unmatched SPI pin assignments with spi0/spi1 or explicitly designated as NULL, SPI PIO will be configured
        CLK_SLOW_DEFAULT,
        CLK_FAST_DEFAULT,
        19,    // MISO (SPIx_RX)
        22,    // CS
         5,    // SCK  (SPIx_SCK)
        18,    // MOSI (SPIx_TX)
        true   // use internal pullup
    };
    const pico_fatfs_sdio_config_t sdio_config = {
        SDIO_DEFAULT_PIO,
        SDIO_CLK_FAST_DEFAULT,  // upper limit of SD clock (switched by 's' at the prompt)
         5,    // CLK
        18,    // CMD
        19,    // DAT0 (DAT0 - DAT3: GP19 - GP22)
        true,  // use High Speed if the card supports it
        true   // use internal pullup
    };
    const uint pin_power_n = 17;  // gate of P-channel MOSFET for the power of the card (Low: ON, High: OFF)

    while (true) {
        benchmark(spi_config, sdio_config, spi_config.pin_cs, pin_power_n);  // no alternative CS pin
    }

    return 0;
}
