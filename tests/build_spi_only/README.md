# build_spi_only
Build check of an application which links `pico_fatfs` only, without `pico_fatfs_sdio`. CI only builds it and does not release the binaries.

* To test SPI on the board, use [test_default](../test_default/README.md).
* It also runs as SPI / SPI PIO benchmark with [SPI Pin Assignment](../../README.md#spi-pin-assignment) (CS is GP5).
