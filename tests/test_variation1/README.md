# test_variation1
Same as [test_default](../test_default/README.md) except for the pin assignment (Pimoroni Pico DV demo base board)

## Pin Assignment (for both SDIO and SPI)
### microSD card

| Pico Pin # | Pin Name | SDIO | SPI (SPI PIO) | microSD connector |
----|----|----|----|----
|  7 | GP5 | CLK | SCK | CLK (5) |
|  8 | GND | GND | GND | VSS (6) |
| 22 | GP17 | Power switch (optional) | Power switch (optional) | - |
| 24 | GP18 | CMD | MOSI | CMD (3) |
| 25 | GP19 | DAT0 | MISO | DAT0 (7) |
| 26 | GP20 | DAT1 | - | DAT1 (8) |
| 27 | GP21 | DAT2 | - | DAT2 (1) |
| 29 | GP22 | DAT3 | CS | CD/DAT3 (2) |
| 36 | 3V3(OUT) | 3.3V | 3.3V | VDD (4) (via power switch if used) |

* Any other GND pin of Pico / Pico 2 can be used instead of pin 8.
* SPI always works by SPI PIO because the pins do not match SPI function.
* The drive strength of SCK / CLK on Pico 2 is set as in [test_default](../test_default/README.md#pin-assignment-for-both-sdio-and-spi).
* For a board wired for SPI only, do not select SDIO or AUTO: GP19 - GP22 are driven as outputs.

## Card Power Switch
This is optional. Same as [Card Power Switch](../test_default/README.md#card-power-switch) of test_default except that the gate is connected to GP17 (pin 22).

## Key at the prompt
Console is UART0 (GP0 / GP1, 115200 baud)

| Key | Function |
----|----
| `*` (any other key), `p` | start by SPI PIO |
| `d` | start by SDIO |
| `a` | start by AUTO (SDIO, then SPI PIO if SDIO fails) |
| `s` | switch upper limit of SD clock for SDIO and AUTO one step down, from no limit (default) down to 25 MHz: 41.67, 31.25, 25 MHz for rp2040, 50, 37.5, 30, 25 MHz for rp2350. Kept until reset |
| `F` | allow / not allow (default) the fallback to Default Speed when the calibration fails at High Speed for SDIO and AUTO. Not allowed, `f_mount()` fails, so that the benchmark does not run at a clock other than intended. Kept until reset |
| `u` | switch size of each read/write: 512 (default), 4096, 32768 bytes. The larger ones are passed to the driver as multiple sectors at once. The log file name ends with the size, e.g. `benchmark_pico2_SDIO_512.log`. Kept until reset |
| `n1` - `n9` | number of write and read passes (default 4), kept until reset |
| `r` | run SPI, SPI PIO and SDIO with 512 and 4096 bytes each (6 tests), saving each log without asking. SPI is skipped if its pins are not available for SPI. Needs the power switch of the card, because the card stays in SPI mode until its power is turned off. Ctrl-C cancels the rest |
| Ctrl-C | abort the test in progress. The file is closed and the card is unmounted (and turned off by the power switch), then the prompt appears again |
