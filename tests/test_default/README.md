# test_default
Test and benchmark by SPI, SPI PIO, SDIO and AUTO, selected at the prompt

## Circuit Diagram
![Circuit Diagram](../../doc/Pico_FatFs_AUTO_Schematic.png)

* [Card Power Switch](#card-power-switch) (optional) is not shown in the diagram.

## Pin Assignment (for both SDIO and SPI)
### microSD card

| Pico Pin # | Pin Name | SDIO | SPI | microSD connector |
----|----|----|----|----
|  3 | GND | GND | GND | VSS (6) |
|  4 | GP2 | CLK | SPI0_SCK | CLK (5) via 22 ohm |
|  5 | GP3 | CMD | SPI0_TX | CMD (3) |
|  6 | GP4 | DAT0 | SPI0_RX | DAT0 (7) |
|  7 | GP5 | DAT1 | - | DAT1 (8) |
|  9 | GP6 | DAT2 | - | DAT2 (1) |
| 10 | GP7 | DAT3 | GPIO (Out) CS | CD/DAT3 (2) |
| 11 | GP8 | Power switch (optional) | Power switch (optional) | - |
| 36 | 3V3(OUT) | 3.3V | 3.3V | VDD (4) (via power switch if used) |

* Any other GND pin of Pico / Pico 2 can be used instead of pin 3.
* CLK is connected through a series (damping) resistor of 22 ohm placed near GP2, for both Pico and Pico 2 (see [SDIO Pin Assignment](../../README.md#sdio-pin-assignment)).
* On Pico 2, the test drives SCK with 8 mA and fast slew rate for SPI and SPI PIO, as some cards failed to read at 37.5 MHz through 22 ohm with the defaults (4 mA, slow), and CLK with the defaults for SDIO, as SDIO needs them. They are given by `pico_fatfs_set_spi_pad()` and `pico_fatfs_set_sdio_pad()`, so AUTO also uses the ones for SPI after switching from SDIO. The setting is shown in the log.
* For a board wired for SPI only ([SPI Pin Assignment](../../README.md#spi-pin-assignment)), CS is GP5. Type `c` to switch CS to GP5 before starting SPI or SPI PIO. Do not select SDIO or AUTO on such a board: GP5 - GP7 are driven as outputs.
* For other boards, modify the configuration in `main.cpp`.

## Card Power Switch
This is optional, and only for the tests. The library does not control the power of the card.

Once the card is accessed by SPI, it stays in SPI mode until its power is turned off, and SDIO fails. Some cards also show illegally high performance from the second test due to internal cache. To avoid them, the power of the card is turned off between the tests by a high side switch with P-channel MOSFET.

| P-channel MOSFET | Connected to |
----|----
| Source | 3V3(OUT) (pin 36) |
| Drain | VDD (4) of microSD connector |
| Gate | GP8 (pin 11), and 10 Kohm pullup to 3V3(OUT) |

* Low: ON, High: OFF. The card is OFF until the test starts, and at least for 2 sec between the tests.
* Use a MOSFET specified for gate drive of 2.5V or lower, and for 200 mA or more.
* Use 10 Kohm or lower for the pullup of the gate. GPIO is pulled down internally after reset, and a higher resistance may turn on the MOSFET.
* Do not supply the card directly from GPIO, whose output current is not enough.
* External pullup resistors of the signals, if any, need to be connected to VDD of the card, not to 3V3(OUT).
* Without the switch (VDD connected directly to 3V3(OUT)), the tests still work, but turn off the power of the board before SDIO if the card has been accessed by SPI.

## Key at the prompt
Console is UART0 (GP0 / GP1, 115200 baud)

| Key | Function |
----|----
| `*` (any other key) | start by SPI (SPI PIO if the pins do not match SPI function) |
| `p` | start by SPI PIO |
| `d` | start by SDIO |
| `a` | start by AUTO (SDIO, then SPI if SDIO fails). CS is always GP7 |
| `c` | switch CS pin for SPI and SPI PIO between GP7 (default) and GP5, kept until reset |
| `s` | switch upper limit of SD clock for SDIO and AUTO one step down, from no limit down to 25 MHz: 41.67 (default), 31.25, 25 MHz for rp2040, 50 (default), 37.5, 30, 25 MHz for rp2350. Kept until reset |
| `F` | allow / not allow (default) the fallback to Default Speed when the calibration fails at High Speed for SDIO and AUTO. Not allowed, `f_mount()` fails, so that the benchmark does not run at a clock other than intended. Kept until reset |
| `u` | switch size of each read/write: 512 (default), 4096, 32768 bytes. The larger ones are passed to the driver as multiple sectors at once. The log file name ends with the size, e.g. `benchmark_pico2_SDIO_512.log`. Kept until reset |
| `n1` - `n9` | number of write and read passes (default 4), kept until reset |
| `r` | run SPI, SPI PIO and SDIO with 512 and 4096 bytes each (6 tests), saving each log without asking. SPI is skipped if its pins are not available for SPI. Needs the power switch of the card, because the card stays in SPI mode until its power is turned off. Ctrl-C cancels the rest |
| Ctrl-C | abort the test in progress. The file is closed and the card is unmounted (and turned off by the power switch), then the prompt appears again |
