# test_variation1
Same as [test_default](../test_default/README.md) except for the pin assignment (Pimoroni Pico DV demo base board)

## Pin Assignment (for both SDIO and SPI)
### microSD card

| Pico Pin # | Pin Name | SDIO | SPI (SPI PIO) | microSD connector |
----|----|----|----|----
|  7 | GP5 | CLK | SCK | CLK (5) |
|  8 | GND | GND | GND | VSS (6) |
| 24 | GP18 | CMD | MOSI | CMD (3) |
| 25 | GP19 | DAT0 | MISO | DAT0 (7) |
| 26 | GP20 | DAT1 | - | DAT1 (8) |
| 27 | GP21 | DAT2 | - | DAT2 (1) |
| 29 | GP22 | DAT3 | CS | CD/DAT3 (2) |
| 36 | 3V3(OUT) | 3.3V | 3.3V | VDD (4) |

* Any other GND pin of Pico / Pico 2 can be used instead of pin 8.
* SPI always works by SPI PIO because the pins do not match SPI function.
* For a board wired for SPI only, do not select SDIO or AUTO: GP19 - GP22 are driven as outputs.

## Key at the prompt
Console is UART0 (GP0 / GP1, 115200 baud)

| Key | Function |
----|----
| `*` (any other key), `p` | start by SPI PIO |
| `d` | start by SDIO |
| `a` | start by AUTO (SDIO, then SPI PIO if SDIO fails) |

* Once the card is accessed by SPI, it stays in SPI mode until its power is turned off, and SDIO fails. Turn off the power of the board before testing SDIO again.
