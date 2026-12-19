// Build check of an application which links pico_fatfs only (without pico_fatfs_sdio)

#include "../common/benchmark.h"

#if PICO_FATFS_SDIO
#error "pico_fatfs_sdio must not be linked"
#endif

int main()
{
    const pico_fatfs_spi_config_t config = {
        spi0,
        CLK_SLOW_DEFAULT,
        CLK_FAST_DEFAULT,
        PIN_SPI0_MISO_DEFAULT,
        PIN_SPI0_CS_DEFAULT,
        PIN_SPI0_SCK_DEFAULT,
        PIN_SPI0_MOSI_DEFAULT,
        true   // use internal pullup
    };

    while (true) {
        benchmark(config);
    }

    return 0;
}
