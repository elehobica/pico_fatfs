# test_default
Test and benchmark by SPI, SPI PIO, SDIO and AUTO, selected at the prompt

## Circuit Diagram
![Circuit Diagram](../../doc/Pico_FatFs_AUTO_Schematic.png)

## Pin Assignment (for both SDIO and SPI)
### microSD card

| Pico Pin # | Pin Name | SDIO | SPI | microSD connector |
----|----|----|----|----
|  3 | GND | GND | GND | VSS (6) |
|  4 | GP2 | CLK | SPI0_SCK | CLK (5) |
|  5 | GP3 | CMD | SPI0_TX | CMD (3) |
|  6 | GP4 | DAT0 | SPI0_RX | DAT0 (7) |
|  7 | GP5 | DAT1 | - | DAT1 (8) |
|  9 | GP6 | DAT2 | - | DAT2 (1) |
| 10 | GP7 | DAT3 | GPIO (Out) CS | CD/DAT3 (2) |
| 36 | 3V3(OUT) | 3.3V | 3.3V | VDD (4) |

* Any other GND pin of Pico / Pico 2 can be used instead of pin 3.
* For a board wired for SPI only ([SPI Pin Assignment](../../README.md#spi-pin-assignment)), CS is GP5. Type `c` to switch CS to GP5 before starting SPI or SPI PIO. Do not select SDIO or AUTO on such a board: GP5 - GP7 are driven as outputs.
* For other boards, modify the configuration in `main.cpp`.

## Key at the prompt
Console is UART0 (GP0 / GP1, 115200 baud)

| Key | Function |
----|----
| `*` (any other key) | start by SPI (SPI PIO if the pins do not match SPI function) |
| `p` | start by SPI PIO |
| `d` | start by SDIO |
| `a` | start by AUTO (SDIO, then SPI if SDIO fails). CS is always GP7 |
| `c` | switch CS pin for SPI and SPI PIO between GP7 (default) and GP5, kept until reset |

* Once the card is accessed by SPI, it stays in SPI mode until its power is turned off, and SDIO fails. Turn off the power of the board before testing SDIO again.
