# SDIO driver

SD card driver in 4-bit SD bus mode with PIO and DMA for rp2040 / rp2350, used by pico_fatfs through the CMake target `pico_fatfs_sdio`.
See [README.md](../README.md) for the usage from FatFs. This document describes the design of the driver.

| File | Contents |
----|----
| `sdio_card.c`, `sdio_card.h` | card driver, independent of FatFs |
| `sdio.pio` | PIO programs |
| `sdio_crc.h` | CRC7 / CRC16 (no pico-sdk dependency, tested on host by `tests/sdio_driver/crc_host_test.c`) |
| `sdio_diskio.c` | FatFs disk I/O on the driver and the SDIO part of the API in `tf_card.h` |

## Features
* One card, 4-bit bus only, SDSC (Ver 1.x / 2.0), SDHC and SDXC
* Multiple block read and write (blocking). Data buffers must be aligned to 4 bytes
* CRC check of command responses, read data (CRC16 of each DAT line) and write CRC status
* Default Speed (up to 25 MHz) and High Speed (up to 50 MHz), limited lower by `clk_fast` of the configuration. Pico / Pico 2 support 3.3V I/O only, while UHS-I and later bus modes of SDIO require 1.8V I/O, so they are not supported

## Clock
* One SD clock is 2 PIO cycles. The clock divider is the smallest multiple of 0.5 which does not exceed the maximum clock

| | Default Speed | High Speed |
----|----|----
| 125 MHz (rp2040) | 2.5: 25 MHz | 1.5: 41.67 MHz |
| 150 MHz (rp2350) | 3: 25 MHz | 1.5: 50 MHz |

* With a fraction of 0.5, the period of the SD clock is constant and only the duty is uneven
* `sdio_init()` switches the card to High Speed by CMD6 if the card has command class 10 (switch), and stays at Default Speed if it is not supported or failed
* `clk_fast` of the configuration lowers the maximum clock above. If it is 25 MHz or less, High Speed is not used

## PIO and DMA
* `sdio_clk` toggles CLK and IRQ flag 7 every PIO cycle. `sdio_cmd_dat` (CMD and DAT state machines) syncs to the flag by `wait 0 irq 7` and then runs 2 instruction loops per bit, in lockstep with the clock. All state machines use the same clock divider
* `sdio_cmd_dat` is driven by 16-bit tokens: `jmp <state>`, or `jmp inline` followed by any instruction (`out exec`)
* Commands are sent by DMA. The token stream must not run dry in the middle of a command, because a stalled `out` stretches a bit while the clock keeps running, and the card ignores the command by CRC error
* Write: TX DMA follows a chain of control blocks for each block (start bit, data, CRC16, end of busy). RX DMA collects the CRC status of each block
* Read: RX DMA follows a chain of control blocks (data, CRC). CRC16 is checked by the CPU after the transfer
* CRC16 of the 4 DAT lines is calculated at once as CRC64 of the whole bit stream by x^64 + x^48 + x^20 + 1

## Resources
* 3 state machines and 30 of 32 instructions of one PIO, IRQ flag 7 of that PIO, 5 DMA channels and 6 pins
* Claimed by the first `sdio_init()` and released by `sdio_deinit()`. If any of them is not available, `sdio_init()` releases the others and returns `SDIO_ERR_RESOURCE`

## Rx timing
The sampling phase of CMD / DAT input is selected from 4 settings (index = delay * 2 + bypass; the order of their sampling times depends on the clock divider):

| Index | delay | bypass |
----|----|----
| 0 | 0 | 0 |
| 1 | 0 | 1 |
| 2 | 1 | 0 |
| 3 | 1 | 1 |

* delay: half an SD clock of delay after the sync to the clock. bypass: bypass of the input synchronizers (2 system clocks earlier)
* Delay 0 without bypass is used during the initialization (400 KHz), and index 2 is the default after raising the clock
* `sdio_calibrate_rx_timing()` reads LBA 0 and the first partition 4 times with each setting. A setting passes if all reads have no error. The passing setting farthest from the failing ones in sampling phase is selected: the phase of each setting within one SD clock is computed from the clock divider (delay: one PIO cycle later, bypass: 2 system clocks earlier), so its order differs from the order of the indexes. If two or more settings are equally far (e.g. two settings of the same phase at an even divider), the lowest index (delay 0 first, then bypass 0) is selected. This is an empirical rule: in the ties seen on rp2350 at 50 / 37.5 / 30 MHz (one card on a breadboard), the other setting failed now and then (about once in 2000 blocks at 50 MHz), too rarely to be found by more reads in the calibration. If all settings pass, the center of the longest run of passing settings is selected
* Each setting starts with CMD13 (and CMD12 if the card is still sending data) with that setting, so that a failure with the previous setting does not fail it. A setting whose CMD13 response cannot be received fails without reads
* `f_mount()` does the calibration with the staging buffer as work area. If no setting passes at High Speed, the card is initialized again at Default Speed, unless the fallback is disabled by `pico_fatfs_set_sdio_fallback_enabled(false)`, in which case `f_mount()` fails
* The calibration checks only reads, not writes

## Error recovery
* After an error of read or write, DMA is aborted, the card state is checked by CMD13 and CMD12 is sent if needed, so that the card accepts the next command
* If the response of the CMD13 cannot be received (e.g. wrong rx timing), CMD12 is sent without knowing the state. When the card has already finished the transfer (single block read), the CMD12 is an illegal command, which the card reports in the response of the next command. Another CMD13 after the CMD12 takes that report, so that it does not fail the next read or write
* The driver does not retry. `sdio_diskio.c` retries a failed read or write 2 times
* If a read or write still fails, the next `disk_initialize()` initializes and calibrates the card again, so that `f_mount()` retried by the application does not reuse the state it failed with. Without a failure, `disk_initialize()` keeps the current clock and rx timing

## License
`sdio.pio` and the structure of `sdio_card.c` are based on pico_sd_card of [pico-extras](https://github.com/raspberrypi/pico-extras) (Copyright (c) 2020 Raspberry Pi (Trading) Ltd., BSD-3-Clause). See [LICENSE](../LICENSE).
