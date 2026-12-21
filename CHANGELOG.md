# Change Log
All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](http://keepachangelog.com/)
and this project adheres to [Semantic Versioning](http://semver.org/).

## [Unreleased]
### Added
* Add `pico_fatfs_set_spi_pad()` and `pico_fatfs_set_sdio_pad()` to set drive strength, slew rate and Schmitt trigger of each signal before each initialization of SPI / SDIO, so that AUTO also switches them. The pads are not changed unless they are set
### Changed
* On Pico 2, the tests set SCK / CLK by these functions, so that AUTO also drives SCK with 8 mA and fast slew rate after switching to SPI

## [fatfs-R0.16p2-1.0.0] - 2026-12-20
### Added
* Add SDIO (4-bit SD bus by PIO + DMA) as optional CMake target `pico_fatfs_sdio`. CLK is connected through 22 ohm (see README)
* Add interface modes SPI / SDIO / AUTO (SDIO, then SPI if it fails) by `pico_fatfs_set_interface()`, and `pico_fatfs_get_active_interface()`
* Add `pico_fatfs_set_sdio_config()` (including upper limit of SD clock), `pico_fatfs_get_sdio_config()`, `pico_fatfs_get_sdio_clk_freq()` and `pico_fatfs_load_auto_default()`
* Add `pico_fatfs_set_spi_config()` (same as `pico_fatfs_set_config()`) and `pico_fatfs_get_spi_config()`
* Add CMake target `pico_fatfs_for_custom` for applications with customized FatFs
* Add tests/sdio_driver and tests/build_spi_only (build check without SDIO)
* Add `MMC_GET_CID` to `disk_ioctl()` of SPI and SDIO, and show the card ID (manufacturer, product name, revision and date) in the logs of the tests
* Add `pico_fatfs_set_sdio_fallback_enabled()` to make `f_mount()` fail instead of falling back to Default Speed when High Speed fails. The tests do not allow the fallback unless switched by `F`
* Add the interactive benchmark graph on GitHub Pages, with a page for each card and screenshots of it in the README, generated from the logs by `doc/benchmark/plot_benchmark.py`
### Changed
* Update FatFs from R0.15 to R0.16 with patch 2 (fixes CVE-2026-6682 and others) and the new `ffunicode.c` (smaller code for code page 932)
* tests/test_default and tests/test_variation1 support SPI, SPI PIO, SDIO and AUTO, selected at the prompt. The default CS for SPI of test_default is changed from GP5 to GP7 (switched by `c`). Upper limit of SD clock is switched by `s`
* The tests turn off the power of the card between the tests by optional P-channel MOSFET (GP8 for test_default, GP17 for test_variation1)
* The tests measure write and read 4 times each (previously 2 times), changed by `n1` - `n9` at the prompt, and abort the test by Ctrl-C
* On Pico 2, the tests drive SCK with 8 mA and fast slew rate for SPI and SPI PIO, as some cards failed to read at 37.5 MHz through 22 ohm
* The tests switch the size of each read/write among 512 (default), 4096 and 32768 bytes by `u`, and run SPI, SPI PIO and SDIO with 512 and 4096 bytes each, saving the logs, by `r`. The log file names end with the size
* Move `tf_card.c` and the files of `pio/spi/` to `spi/`. No change for applications linking the CMake targets
* SPI PIO claims its state machine and loads its program only once. `f_mount()` fails if they are not available
* SPI PIO sets GPIO base of PIO for GP32 and above (rp2350B, not tested)
* `pico_fatfs_reboot_spi()` does nothing and returns 0 if SPI is not initialized
* Update the benchmark test logs: SPI, SPI PIO and SDIO with 512 and 4096 bytes on Pico and Pico 2, 19 cards (previously 11). The static graphs in the README are replaced by the graph page
### Fixed
* The tests initialize UART only once, which fixes the broken output from the second test on

## [fatfs-R0.15-1.0.3] - 2026-08-26
### Added
* Add SPI PIO support for the case that pin assignment is not compliant with SPI function
* Send 32 cycles of CS low in pico_fatfs_reboot_spi()
* Add tests/build_docker.sh
### Changed
* Support pico-sdk 2.3.0
* Update the benchmark test logs

## [fatfs-R0.15-1.0.2] - 2025-04-20
### Added
* Add support pico-sdk 2.1.1
* Add support Raspberry Pi Pico 2 board
* Add GitHub Actions for build and release

## [fatfs-R0.15-1.0.1] - 2025-03-03
### Changed
* Support pico-sdk 2.0.0 (previously 1.5.1)

## [fatfs-R0.15-1.0.0] - 2024-03-03
* Initial release for FatFs R0.15

## [fatfs-R0.14b-1.0.0] - 2024-03-03
* Initial release for FatFs R0.14b