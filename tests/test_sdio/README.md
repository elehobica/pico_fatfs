## Pin Assignment (for both SDIO and SPI)
### microSD card

| Pico Pin # | Pin Name | SDIO | SPI | microSD connector |
----|----|----|----|----
|  4 | GP2 | CLK | SPI0_SCK | CLK (5) |
|  5 | GP3 | CMD | SPI0_TX | CMD (3) |
|  6 | GP4 | DAT0 | SPI0_RX | DAT0 (7) |
|  7 | GP5 | DAT1 | - | DAT1 (8) |
|  9 | GP6 | DAT2 | - | DAT2 (1) |
| 10 | GP7 | DAT3 | GPIO (Out) CS | CD/DAT3 (2) |
|  8 | GND | GND | GND | VSS (6) |
| 36 | 3V3(OUT) | 3.3V | 3.3V | VDD (4) |

* For other boards, modify the configuration in `main.cpp`. Do not run it with the default on an SPI-only board: GP5 - GP7 are driven as outputs.

## Key at the prompt

| Key | Interface |
----|----
| `*` (any other key) | mode given in `main.cpp` (AUTO: SDIO, then SPI if SDIO fails) |
| `s` | SPI only |
| `p` | SPI PIO only |
| `d` | SDIO only |

* Once the card is accessed by SPI, it stays in SPI mode until its power is turned off, and SDIO fails. Turn off the power of the board before testing SDIO again.
