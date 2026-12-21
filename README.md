# FatFs library for Raspberry Pi Pico / Pico 2 with SPI and SDIO
![Scene](doc/Pico_FatFs_Test_Scene.jpg)

[![Build](https://github.com/elehobica/pico_fatfs/actions/workflows/build-binaries.yml/badge.svg)](https://github.com/elehobica/pico_fatfs/actions/workflows/build-binaries.yml)

## Overview
FatFs library on Raspberry Pi Pico / Pico 2.
This library supports:
* FatFs R0.16 with patch 2 and the new ffunicode.c ([http://elm-chan.org/fsw/ff/00index_e.html](http://elm-chan.org/fsw/ff/00index_e.html))
* Applicable for two types of SPI master functions
  * SPI function applied for compliant pin assignment with native SPI interface of Raspberry Pi Pico series
  * Otherwise, SPI PIO function applied for more flexible pin assignment
* SDIO (4-bit SD bus by PIO + DMA) as an option, with fallback to SPI if needed
  * Up to High Speed (50 MHz). Pico / Pico 2 support 3.3V I/O only, while UHS-I and later bus modes of SDIO require 1.8V I/O, so they are not supported. UHS-I cards work in High Speed
* SD, SDHC, SDXC card types
* FAT16, FAT32, exFAT format types
* Test projects for write / read speed [benchmark](#benchmark)

## Supported Board
* Raspberry Pi Pico / Pico W
* Raspberry Pi Pico 2 / Pico 2W

## Interface Selection
Choose the interface by the wiring between Pico and microSD card.

| Wiring | CMake targets to link | Call before `f_mount()` | Interface used | Section |
----|----|----|----|----
| SPI only | `pico_fatfs` | (not needed) | SPI or SPI PIO | [SPI](#spi) |
| SDIO only | `pico_fatfs`, `pico_fatfs_sdio` | `pico_fatfs_set_interface(PICO_FATFS_IF_SDIO)` | SDIO | [SDIO](#sdio) |
| Both (recommended for new boards) | `pico_fatfs`, `pico_fatfs_sdio` | `pico_fatfs_load_auto_default()` | SDIO, then SPI or SPI PIO if SDIO fails | [SPI and SDIO (AUTO)](#spi-and-sdio-auto) |

```
add_subdirectory(pico_fatfs)
target_link_libraries(${PROJECT_NAME}
    pico_fatfs
    pico_fatfs_sdio  # only if SDIO is used
)
```
* `pico_fatfs_sdio` adds SDIO to `pico_fatfs`. SPI is still available and used by default unless the function in the table is called.
* API for SDIO is available only when `pico_fatfs_sdio` is linked, otherwise the build fails.
* `pico_fatfs_get_active_interface()` returns the interface actually used after `f_mount()` (`PICO_FATFS_ACTIVE_NONE`, `_SPI`, `_SPI_PIO` or `_SDIO`).
* To use customized FatFs source code or configuration, see [Use your own FatFs](#use-your-own-fatfs).

### Wiring Note
* Wire length between Pico and SD card is very sensitive. Short wiring as possible is desired, otherwise errors such as Mount error, Preallocation error and Write fail will occur.

## SPI
### SPI Circuit Diagram
![SPI Circuit Diagram](doc/Pico_FatFs_SPI_Schematic.png)

### SPI Pin Assignment
Default pin assignment

| Pico Pin # | Pin Name | Function | microSD connector | microSD SPI board |
----|----|----|----|----
|  3 | GND | GND | VSS (6) | GND |
|  4 | GP2 | SPI0_SCK | CLK (5) | CLK |
|  5 | GP3 | SPI0_TX | CMD (3) | MOSI |
|  6 | GP4 | SPI0_RX | DAT0 (7) | MISO |
|  7 | GP5 | GPIO (Out) | CD/DAT3 (2) | CS |
| 36 | 3V3(OUT) | 3.3V | VDD (4) | 3V3 |

* Any other GND pin of Pico / Pico 2 can be used instead of pin 3.
* Pin configuration by user is available. See [SPI Configuration](#spi-configuration).
* For SPI function configuration, the pin assignment needs to satisfy the below constraints, otherwise SPI PIO function will be configured implicitly even though `spi0` or `spi1` is designated.

| SPI role | Pico pin category | GPx for SPI0 | GPx for SPI1 |
----|----|----|----
|  MISO | SPIx_RX | 0, 4, 16, 20, (32, 36) | 8, 12, 24, 28, (40, 44)|
|  SCK | SPIx_SCK | 2, 6, 18, 22, (34, 38) | 10, 14, 26, (30, 42, 46) |
|  MOSI | SPIx_TX | 3, 7, 19, 23, (35, 39) | 11, 15, 27, (31, 43, 47) |

(): rp2350 only

### SPI Configuration
Configure function, clock and pin assignment by `pico_fatfs_set_spi_config()` with `pico_fatfs_spi_config_t`

```
  pico_fatfs_spi_config_t config = {
      spi0,                   // spi_inst (spi0, spi1 or NULL)
      CLK_SLOW_DEFAULT,       // clk_slow
      CLK_FAST_DEFAULT,       // clk_fast
      PIN_SPI0_MISO_DEFAULT,  // pin_miso (SPIx_RX)
      PIN_SPI0_CS_DEFAULT,    // pin_cs
      PIN_SPI0_SCK_DEFAULT,   // pin_sck  (SPIx_SCK)
      PIN_SPI0_MOSI_DEFAULT,  // pin_mosi (SPIx_TX)
      true                    // pullup
  };
  bool spi_configured = pico_fatfs_set_spi_config(&config);
```
* `pico_fatfs_set_config()` is the same function, kept for compatibility.

#### SPI function or SPI PIO function
* Choose `spi0`, `spi1` for SPI function or `NULL` explicitly for SPI PIO function
* Note that SPI PIO function could be implicitly configured for the case of incompliant pin assignment for SPI function.
* The return value of `pico_fatfs_set_spi_config()` indicates finally configured function (true: SPI, false SPI PIO).

#### SCK frequency configuration
* By default, `clk_slow` as `100 * KHZ` and `clk_fast` as `50 * MHZ` are used for the configuration.
* For SPI function, the actual SPI clock frequency is set to clk_peri / 2N, which is determined by spi_set_baudrate() in ['pico-sdk/src/rp2_common/hardware_spi/spi.c'](https://github.com/raspberrypi/pico-sdk/blob/2062372d203b372849d573f252cf7c6dc2800c0a/src/rp2_common/hardware_spi/spi.c#L41).
  * For rp2040, 125 MHz / 4 is applied. SCK frequency is 31.25 MHz.
  * For rp2350, 150 MHz / 4 is applied. SCK frequency is 37.50 MHz.
* For SPI PIO function, the maximum SCK frequency is limited up to the system frequency divided by 6.
  * For rp2040, SCK freq <= 125 MHz / 6 is applied. SCK frequency is 20.83 MHz.
  * For rp2350, SCK freq <= 150 MHz / 6 is applied. SCK frequency is 25.00 MHz.
* The actual operating SCK frequency is available by `pico_fatfs_get_clk_fast_freq()` after `f_mount()`.

#### SPI pad configuration
* The library does not change the pads (drive strength, slew rate and Schmitt trigger) of the pins by default, because the suitable ones depend on the board.
* To set them, call `pico_fatfs_set_spi_pad()` for each signal (`PICO_FATFS_SPI_SCK`, `_MOSI`, `_MISO` or `_CS`) before `f_mount()`. They are set to the pins each time before SPI is initialized, also when AUTO switches from SDIO to SPI. `NULL` stops setting the pad of the signal.

```
  const pico_fatfs_pad_t sck_pad = {
      GPIO_DRIVE_STRENGTH_8MA,  // drive (default of the SDK: 4 mA)
      GPIO_SLEW_RATE_FAST,      // slew (default of the SDK: slow)
      true                      // schmitt (default of the SDK: true)
  };
  pico_fatfs_set_spi_pad(PICO_FATFS_SPI_SCK, &sck_pad);
```
* Pulls are set by `pullup` of the configuration as above.

#### SPI pullup
* Set `true` to use internal pullup for MISO and MOSI (recommended), otherwise, set `false` when external pullup resistors (10 Kohm to 3.3V) are attached for MISO and MOSI.

#### SPI PIO configuration
* Configure PIO and state machine by `pico_fatfs_config_spi_pio()` for the case of SPI PIO function.
* Default is PIO0 (`SPI_PIO_DEFAULT_PIO`) and state machine 0 (`SPI_PIO_DEFAULT_SM`).
* Only effective when SPI PIO function configured. No impact when SPI function is configured.

```
  bool spi_configured = pico_fatfs_set_spi_config(&config);
  if (!spi_configured) {
      pico_fatfs_config_spi_pio(pio0, 0);  // PIO, sm
  }
```

## SDIO
SDIO accesses the card by 4-bit SD bus with PIO and DMA. Link `pico_fatfs_sdio` to use it. See [sdio/README.md](sdio/README.md) for the design of the driver.

### SDIO Circuit Diagram
![SDIO Circuit Diagram](doc/Pico_FatFs_SDIO_Schematic.png)

### SDIO Pin Assignment
Default pin assignment

| Pico Pin # | Pin Name | Function | microSD connector |
----|----|----|----
|  3 | GND | GND | VSS (6) |
|  4 | GP2 | CLK | CLK (5) via 22 ohm |
|  5 | GP3 | CMD | CMD (3) |
|  6 | GP4 | DAT0 | DAT0 (7) |
|  7 | GP5 | DAT1 | DAT1 (8) |
|  9 | GP6 | DAT2 | DAT2 (1) |
| 10 | GP7 | DAT3 | CD/DAT3 (2) |
| 36 | 3V3(OUT) | 3.3V | VDD (4) |

* Any other GND pin of Pico / Pico 2 can be used instead of pin 3.
* DAT0 to DAT3 need to be 4 consecutive pins in this order. CLK and CMD can be any other pins.
* All 6 pins need to be within GP0 - GP31 or GP16 - GP47 (rp2350B).
* CLK is connected through a series (damping) resistor of 22 ohm placed near the pin of Pico / Pico 2, for both Pico and Pico 2. Without it, the card may count an extra clock where DAT0 to DAT3 change together, and High Speed fails with CRC errors. This was seen on a breadboard: with Pico 2 at 37.5 MHz, where 22 ohm made 50, 37.5 and 30 MHz work, and with Pico at 41.67 MHz, where High Speed fell back to Default Speed (25 MHz) without the resistor and worked with it.

### SDIO Configuration
Select SDIO by `pico_fatfs_set_interface()`. Configure PIO, pin assignment and options by `pico_fatfs_set_sdio_config()` with `pico_fatfs_sdio_config_t` if the default is not suitable.

```
  pico_fatfs_sdio_config_t config = {
      SDIO_DEFAULT_PIO,       // pio (pio0)
      SDIO_CLK_FAST_DEFAULT,  // clk_fast (50 MHz: no limit)
      PIN_SDIO_CLK_DEFAULT,   // pin_clk
      PIN_SDIO_CMD_DEFAULT,   // pin_cmd
      PIN_SDIO_DAT0_DEFAULT,  // pin_dat0 (DAT0 to DAT3: pin_dat0 to pin_dat0 + 3)
      true,                   // high_speed
      true                    // pullup
  };
  bool valid = pico_fatfs_set_sdio_config(&config);  // false if pin assignment is invalid
  pico_fatfs_set_interface(PICO_FATFS_IF_SDIO);
```

#### SDIO clock
* High Speed (up to 50 MHz) is used if the card supports it and `high_speed` is `true`, otherwise Default Speed (up to 25 MHz). Pico / Pico 2 support 3.3V I/O only, while UHS-I and later bus modes of SDIO require 1.8V I/O, so they are not supported.
  * For rp2040 (125 MHz), 41.67 MHz for High Speed and 25 MHz for Default Speed
  * For rp2350 (150 MHz), 50 MHz for High Speed and 25 MHz for Default Speed
* Timing to receive data is calibrated at `f_mount()`. If it fails at High Speed, Default Speed is used. `pico_fatfs_set_sdio_fallback_enabled(false)` disables this fallback, so that `f_mount()` fails instead (e.g. for a benchmark at the intended clock).
* After a read or write has failed, `f_mount()` initializes and calibrates the card again, so retrying `f_mount()` as in the example above can recover.
* `clk_fast` limits the clock (`SDIO_CLK_FAST_DEFAULT` = 50 MHz: no limit). Lower it if errors occur in another circuit (e.g. longer wires) even with the resistor on CLK, e.g. `31250 * KHZ`. The actual clock is the highest one not exceeding it: system clock / 3, / 4, / 5 and so on (31.25 MHz for rp2040, 30 MHz for rp2350 by `31250 * KHZ`). High Speed is not used if it is 25 MHz or less.
* The actual operating clock is available by `pico_fatfs_get_sdio_clk_freq()` after `f_mount()`.

#### SDIO pad configuration
* The library does not change the pads of the pins by default. To set them, call `pico_fatfs_set_sdio_pad()` for each signal (`PICO_FATFS_SDIO_CLK`, `_CMD`, or `_DAT` for DAT0 to DAT3 together) with `pico_fatfs_pad_t` before `f_mount()`, in the same way as [SPI pad configuration](#spi-pad-configuration). They are set to the pins each time before SDIO is initialized, also in AUTO.

#### SDIO pullup
* CMD and DAT0 to DAT3 need pullup. Set `true` to use internal pullup, otherwise, set `false` when external pullup resistors are attached.

### SDIO Resources
* PIO: 3 state machines, 30 of 32 instructions and IRQ flag 7 of one PIO. The default is PIO0, shared with SPI PIO as they are not used at the same time. Other programs hardly fit in the same PIO.
* DMA: 5 channels
* RAM: about 9 KB, including staging buffer of 4 KB (8 blocks) for data not aligned to 4 bytes. Define `PICO_FATFS_SDIO_STAGE_BLOCKS` to change the number of blocks (1 or more). With a smaller buffer, writing unaligned data becomes slower.
* Flash: about 11 KB
* PIO and DMA are claimed at `f_mount()`. If they are not available, SDIO fails without panic.

## SPI and SDIO (AUTO)
A board wired for both works by SDIO normally, and by SPI if SDIO is not available. Link `pico_fatfs_sdio` to use it.

### AUTO Circuit Diagram
![AUTO Circuit Diagram](doc/Pico_FatFs_AUTO_Schematic.png)

### AUTO Pin Assignment
Pin assignment by `pico_fatfs_load_auto_default()`. Note that CS is GP7, different from the default of SPI only.

| Pico Pin # | Pin Name | SDIO | SPI | microSD connector |
----|----|----|----|----
|  3 | GND | GND | GND | VSS (6) |
|  4 | GP2 | CLK | SPI0_SCK | CLK (5) via 22 ohm |
|  5 | GP3 | CMD | SPI0_TX | CMD (3) |
|  6 | GP4 | DAT0 | SPI0_RX | DAT0 (7) |
|  7 | GP5 | DAT1 | - | DAT1 (8) |
|  9 | GP6 | DAT2 | - | DAT2 (1) |
| 10 | GP7 | DAT3 | GPIO (Out) CS | CD/DAT3 (2) |
| 36 | 3V3(OUT) | 3.3V | 3.3V | VDD (4) |

* Any other GND pin of Pico / Pico 2 can be used instead of pin 3.
* CLK / SCK is connected through 22 ohm as in [SDIO Pin Assignment](#sdio-pin-assignment).

### AUTO Usage
`pico_fatfs_load_auto_default()` sets `PICO_FATFS_IF_AUTO` and the above pin assignment at once.

```
  pico_fatfs_load_auto_default();
  for (int i = 0; i < 5; i++) {
      fr = f_mount(&fs, "", 1);
      if (fr == FR_OK) { break; }
      pico_fatfs_reboot_spi();
  }
```

To change some items, get the configuration, modify it and set it again before `f_mount()`.

```
  pico_fatfs_sdio_config_t sdio_config;
  pico_fatfs_get_sdio_config(&sdio_config);
  sdio_config.pio = pio1;
  pico_fatfs_set_sdio_config(&sdio_config);
```
* SPI has `pico_fatfs_get_spi_config()` and `pico_fatfs_set_spi_config()` in the same way.

### AUTO Conditions
* `pico_fatfs_load_auto_default()` or `pico_fatfs_set_sdio_config()` needs to be called, otherwise `f_mount()` fails.
* Do not use it on a board wired only for SPI with the default pins, because the pins for SDIO are driven even if they are used for other purposes.
* Once the card is accessed by SPI, it stays in SPI mode until its power is turned off. SDIO fails and SPI is used until then, even after reset of Pico.
* SPI and SDIO share pins (e.g. SCK and CLK), but may need different pads (e.g. on Pico 2 through 22 ohm, see [Condition](#condition) of the benchmark). Set each by `pico_fatfs_set_spi_pad()` and `pico_fatfs_set_sdio_pad()`: AUTO switches them between SDIO and SPI.

## Serial (CP2102 module)
Console of the test projects

| Pico Pin # | Pin Name | Function | CP2102 module |
----|----|----|----
|  1 | GP0 | UART0_TX | RXD |
|  2 | GP1 | UART0_RX | TXD |
|  3 | GND | GND | GND |

## FatFs Customization
### Override functions
User can also override following functions as they are defined with _weak_ attribute.
* `DWORD get_fattime()` in [diskio_dispatch.c](diskio_dispatch.c)

### Use your own FatFs
To modify the source code of FatFs or its configuration (`ffconf.h`), link `pico_fatfs_for_custom` instead of `pico_fatfs`, and provide FatFs in your project.

```
target_sources(${PROJECT_NAME} PRIVATE
    my_fatfs/ff.c
    my_fatfs/ffsystem.c
    my_fatfs/ffunicode.c
)
target_include_directories(${PROJECT_NAME} PRIVATE
    my_fatfs  # ff.h, diskio.h, ffconf.h
)
target_link_libraries(${PROJECT_NAME}
    pico_fatfs_for_custom
    pico_fatfs_sdio  # only if SDIO is used
)
```
* `pico_fatfs_for_custom` is `pico_fatfs` without FatFs itself. Do not link both.
* Everything else is the same as `pico_fatfs`.

## How to build with docker image
* Builds the firmware inside [pico-sdk-dev-docker:sdk-2.3.0](https://hub.docker.com/r/elehobica/pico-sdk-dev-docker) (same image used by CI). Requires Docker; no local Pico SDK setup is needed.
* `tests/build_docker.sh` drives the container build. The test project to build is taken from the current directory, so run it from inside the test folder you want to build (`tests/xxxx`).
```
$ git clone -b main https://github.com/elehobica/pico_fatfs.git
$ cd pico_fatfs/tests/xxxx
$ ../build_docker.sh           # build both targets (default)
$ ../build_docker.sh pico      # build only Pico    -> build/pico_fatfs_xxxx.uf2
$ ../build_docker.sh pico2     # build only Pico 2  -> build2/pico_fatfs_xxxx.uf2
```
* Outputs: `build/pico_fatfs_xxxx.uf2` (Pico), `build2/pico_fatfs_xxxx.uf2` (Pico 2)
* Download "*.uf2" on RPI-RP2 or RP2350 drive

## How to build in local
* See ["Getting started with Raspberry Pi Pico"](https://datasheets.raspberrypi.org/pico/getting-started-with-pico.pdf)
* Put "pico-sdk", "pico-examples" and "pico-extras" on the same level with this project folder.
* Set environmental variables for PICO_SDK_PATH, PICO_EXTRAS_PATH and PICO_EXAMPLES_PATH
* Confirmed with Pico SDK 2.3.0
```
> git clone -b 2.3.0 https://github.com/raspberrypi/pico-sdk.git
> cd pico-sdk
> git submodule update -i
> cd ..
> git clone -b sdk-2.3.0 https://github.com/raspberrypi/pico-examples.git
>
> git clone -b sdk-2.3.0 https://github.com/raspberrypi/pico-extras.git
> 
> git clone -b main https://github.com/elehobica/pico_fatfs.git
```
### Windows
* Build is confirmed in Developer Command Prompt for VS 2022 and Visual Studio Code on Windows environment
* Confirmed with cmake-3.27.2-windows-x86_64 and gcc-arm-none-eabi-10.3-2021.10-win32
* Launch "Developer Command Prompt for VS 2022"
```
> cd pico_fatfs\tests\xxxx
> mkdir build && cd build
> cmake -G "NMake Makefiles" ..  ; (for Raspberry Pi Pico 1 series)
> cmake -G "NMake Makefiles" -DPICO_PLATFORM=rp2350 -DPICO_BOARD=pico2 ..  ; (for Raspberry Pi Pico 2)
> nmake
```
* Put "*.uf2" on RPI-RP2 or RP2350 drive
### Linux
* Build is confirmed with [pico-sdk-dev-docker:sdk-2.3.0]( https://hub.docker.com/r/elehobica/pico-sdk-dev-docker)
* Confirmed with cmake-3.22.1 and arm-none-eabi-gcc (15:10.3-2021.07-4) 10.3.1
```
$ cd pico_fatfs/tests/xxxx
$ mkdir build && cd build
$ cmake ..  # (for Raspberry Pi Pico 1 series)
$ cmake -DPICO_PLATFORM=rp2350 -DPICO_BOARD=pico2 ..  # (for Raspberry Pi Pico 2)
$ make -j4
```
* Download "*.uf2" on RPI-RP2 or RP2350 drive

## Benchmark
* Interactive graph of all the results: https://elehobica.github.io/pico_fatfs/ (select the operation, speed or latency, access size, board, interface and cards)
* Write and read speed of 4096 bytes per call on Pico (click for the graph page):

<a href="https://elehobica.github.io/pico_fatfs/#op=write&metric=speed&size=4096&board=pico&if=SPI,SPI_PIO,SDIO"><img src="https://elehobica.github.io/pico_fatfs/digest_write.png" width="400" /></a> <a href="https://elehobica.github.io/pico_fatfs/#op=read&metric=speed&size=4096&board=pico&if=SPI,SPI_PIO,SDIO"><img src="https://elehobica.github.io/pico_fatfs/digest_read.png" width="400" /></a>

* Click a card in the graph for its own page: card information, results of each board, interface and size, and the passes of each log

### Condition
* Board: Raspberry Pi Pico / Pico 2
* Interface function: SPI / SPI PIO / SDIO
* Wiring: [AUTO Circuit Diagram](#auto-circuit-diagram) for all the interface functions, so that SCK of SPI also goes through 22 ohm. On Pico 2, the tests drive SCK with 8 mA and fast slew rate for SPI and SPI PIO (4 mA and slow slew rate for SDIO), as some cards failed to read by SPI at 37.5 MHz with the defaults (4 mA, slow)
* Clock frequency: clk_fast = 50 MHz for SPI, SPI PIO and SDIO (See logs for actual operating frequency)
* Writing and reading a 5 MB file by `f_write()` / `f_read()` of 512 or 4096 bytes each, 4 passes
* The power of the card is turned off by the [Card Power Switch](tests/test_default/README.md#card-power-switch) only between the tests of different conditions (board, interface and size), and kept on during the 4 passes of a test. Some cards are much slower in the first pass than in the later ones, and the results show it as it is
* The speed in KB/s (1 KB = 1000 bytes) of each pass, and the latency in microseconds of a single call (the first call is excluded to ignore the time required for the initialization)

### SD cards (microsd)
* Click the number or the image for the page of the card (results and logs in detail)

| # | Image | Vendor | Name | Capacity | P/N | Standard | Format |
----|----|----|----|----|----|---|-----
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=1">1</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=1"><img src="doc/microsd/memorex_2g.jpg" width="60" /></a> | Memorex | - | 2GB | - | microSD | FAT16 |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=2">2</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=2"><img src="doc/microsd/sandisk_16g.jpg" width="60" /></a> | SanDisk | - | 16GB | - | microSDHC C4 | FAT32 |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=3">3</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=3"><img src="doc/microsd/samsung_evo_plus_32g.jpg" width="60" /></a> | Samsung | EVO Plus | 32GB | MB-MC32GA | microSDHC UHS-I U1 | FAT32 |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=4">4</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=4"><img src="doc/microsd/sandisk_ultra_128g.jpg" width="60" /></a> | SanDisk | Ultra | 128GB | SDSQUNR-128G | microSDXC UHS-I C10 | exFAT |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=5">5</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=5"><img src="doc/microsd/kioxia_exceria_64g.png" width="60" /></a> | Kioxia | Exceria | 64GB | LMEX1L064GG4 | microSDXC UHS-I U1 | exFAT |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=6">6</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=6"><img src="doc/microsd/sandisk_ultra_64g.jpg" width="60" /></a> | SanDisk | Ultra | 64GB | SDSQUAC-64G-GN6MN | microSDXC UHS-I A1 U1 | exFAT |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=7">7</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=7"><img src="doc/microsd/sandisk_ultra_go_128g.png" width="60" /></a> | SanDisk | Ultra GO | 128GB | SDSQUGN-128G-GN6MN | microSDXC UHS-I A1 V10 | exFAT |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=8">8</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=8"><img src="doc/microsd/kioxia_exceria_g2_256g.jpg" width="60" /></a> | Kioxia  | Exceria G2 | 256GB | LMEX2L256GG2 | microSDXC UHS-I U3 V30 | exFAT |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=9">9</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=9"><img src="doc/microsd/kioxia_exceria_plus_64g.png" width="60" /></a> | Kioxia | Exceria PLUS | 64GB | LMPL1M064GG2 | microSDXC UHS-I U3 V30 | exFAT |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=10">10</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=10"><img src="doc/microsd/sandisk_high_endurance_64g.jpg" width="60" /></a> | SanDisk | High Endurance | 64GB | SDSQQNR-064G | microSDXC UHS-I U3 V30 | exFAT |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=11">11</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=11"><img src="doc/microsd/kioxia_exceria_g3_256g.png" width="60" /></a> | Kioxia | Exceria G3 | 256GB | LMEX3L256GG4 | microSDXC UHS-I A2 U3 V30 | exFAT |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=12">12</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=12"><img src="doc/microsd/kioxia_exceria_plus_g3_64g.png" width="60" /></a> | Kioxia | Exceria PLUS G3 | 64GB | LMPL3M064GG2 | microSDXC UHS-I A2 U3 V30 | exFAT |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=13">13</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=13"><img src="doc/microsd/samsung_evo_plus_256g.jpg" width="60" /></a> | Samsung | EVO Plus | 256GB | MB-MC256KA | microSDXC UHS-I A2 U3 V30 | exFAT |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=14">14</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=14"><img src="doc/microsd/samsung_t7_128g.png" width="60" /></a> | Samsung | T7 | 128GB | MB-MB128T | microSDXC UHS-I A2 U3 V30 | exFAT |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=15">15</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=15"><img src="doc/microsd/samsung_pro_plus_256g.jpg" width="60" /></a> | Samsung | PRO Plus | 256GB | MB-MD256SA | microSDXC UHS-I A2 U3 V30 | exFAT |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=16">16</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=16"><img src="doc/microsd/samsung_t9_128g.png" width="60" /></a> | Samsung | T9 | 128GB | MB-MH128T | microSDXC UHS-I A2 U3 V30 | exFAT |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=17">17</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=17"><img src="doc/microsd/sandisk_extreme_128g.jpg" width="60" /></a> | SanDisk | Extreme | 128GB | SDSQXAA-128G-GN6MN | microSDXC UHS-I A2 U3 V30 | exFAT |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=18">18</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=18"><img src="doc/microsd/sandisk_extreme_go_128g.png" width="60" /></a> | SanDisk | Extreme GO | 128GB | SDSQXGN-128G-GN6MN | microSDXC UHS-I A2 U3 V30 | exFAT |
| <a href="https://elehobica.github.io/pico_fatfs/card.html#card=19">19</a> | <a href="https://elehobica.github.io/pico_fatfs/card.html#card=19"><img src="doc/microsd/sandisk_extreme_pro_256g.jpg" width="60" /></a> | SanDisk | Extreme PRO | 256GB | SDSQXCD-256G-GN6MA | microSDXC UHS-I A2 U3 V30 | exFAT |

## Application Examples
* [RPi_Pico_WAV_Player](https://github.com/elehobica/RPi_Pico_WAV_Player)
* [pico_spdif_recorder](https://github.com/elehobica/pico_spdif_recorder)

## License
* BSD-2-Clause, except for the following parts. See [LICENSE](LICENSE).
* `sdio/sdio.pio` and `sdio/sdio_card.c` are based on [pico-extras](https://github.com/raspberrypi/pico-extras), and `spi/pio_spi.c`, `spi/pio_spi.h` and `spi/spi.pio` are from Raspberry Pi (BSD-3-Clause).
* `fatfs/` is FatFs by ChaN. See the license in its source files.
