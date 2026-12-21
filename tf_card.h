#pragma once

#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/spi.h"

// defined to 1 by linking pico_fatfs_sdio (SDIO support)
#ifndef PICO_FATFS_SDIO
#define PICO_FATFS_SDIO 0
#endif

#define CLK_SLOW_DEFAULT     (100 * KHZ)
#define CLK_FAST_DEFAULT     (50 * MHZ)
// CLK_FAST: actually set to clk_peri (= 125.0 MHz) / N,
// which is determined by spi_set_baudrate() in pico-sdk/src/rp2_common/hardware_spi/spi.c

/*
 * SPI pin default assignment
 *   Refer to _pin_miso_conf, _pin_sck_conf, _pin_mosi_conf in spi/tf_card.c
 *     for permitted pin assignment for SPI0 and SPI1 usecase
 *   If the pin assignment constraints for SPI0/SPI1 are not satisfied,
 *     SPI PIO will be configured instead of SPI function
 */
#define PIN_SPI0_MISO_DEFAULT   4
#define PIN_SPI0_CS_DEFAULT     5
#define PIN_SPI0_SCK_DEFAULT    2
#define PIN_SPI0_MOSI_DEFAULT   3

#define PIN_SPI1_MISO_DEFAULT   8
#define PIN_SPI1_CS_DEFAULT     9
#define PIN_SPI1_SCK_DEFAULT    10
#define PIN_SPI1_MOSI_DEFAULT   11

#define SPI_PIO_DEFAULT_PIO (pio0)
#define SPI_PIO_DEFAULT_SM  (0)

#if PICO_FATFS_SDIO
/*
 * SDIO (4-bit SD bus by PIO + DMA) pin default assignment
 *   DAT0 to DAT3 use 4 consecutive pins from pin_dat0 (GP4 - GP7 by default)
 *   CLK and CMD can be any other pins
 *   For a board wired for both SPI and SDIO, SPI uses GP2 (SCK = CLK), GP3 (MOSI = CMD),
 *     GP4 (MISO = DAT0) and GP7 (CS = DAT3), set by pico_fatfs_load_auto_default()
 */
#define PIN_SDIO_CLK_DEFAULT     2
#define PIN_SDIO_CMD_DEFAULT     3
#define PIN_SDIO_DAT0_DEFAULT    4
#define PIN_SPI0_CS_AUTO_DEFAULT 7

#define SDIO_DEFAULT_PIO (pio0)  // shared with SPI PIO (never used at the same time)
#define SDIO_CLK_FAST_DEFAULT (50 * MHZ)  // no limit: up to 50 MHz by High Speed, 25 MHz by Default Speed
#endif

// pad of a pin: drive strength, slew rate and Schmitt trigger (pulls are set by the configuration of SPI / SDIO)
typedef struct _pico_fatfs_pad_t {
    enum gpio_drive_strength drive;    // GPIO_DRIVE_STRENGTH_2MA, _4MA (default of the SDK), _8MA or _12MA
    enum gpio_slew_rate      slew;     // GPIO_SLEW_RATE_SLOW (default of the SDK) or GPIO_SLEW_RATE_FAST
    bool                     schmitt;  // Schmitt trigger of the input (default of the SDK: true)
} pico_fatfs_pad_t;

// signals of SPI for pico_fatfs_set_spi_pad()
typedef enum {
    PICO_FATFS_SPI_SCK = 0,
    PICO_FATFS_SPI_MOSI,
    PICO_FATFS_SPI_MISO,
    PICO_FATFS_SPI_CS,
    PICO_FATFS_SPI_SIGNAL_NUM
} pico_fatfs_spi_signal_t;

#if PICO_FATFS_SDIO
// signals of SDIO for pico_fatfs_set_sdio_pad()
typedef enum {
    PICO_FATFS_SDIO_CLK = 0,
    PICO_FATFS_SDIO_CMD,
    PICO_FATFS_SDIO_DAT,  // DAT0 to DAT3 together
    PICO_FATFS_SDIO_SIGNAL_NUM
} pico_fatfs_sdio_signal_t;
#endif

typedef struct _pico_fatfs_spi_config_t {
    spi_inst_t* spi_inst;  // spi0 or spi1
    uint        clk_slow;
    uint        clk_fast;
    uint        pin_miso;
    uint        pin_cs;
    uint        pin_sck;
    uint        pin_mosi;
    bool        pullup;     // miso, mosi pins only
} pico_fatfs_spi_config_t;

#if PICO_FATFS_SDIO
typedef struct _pico_fatfs_sdio_config_t {
    PIO  pio;         // pio0, pio1 (or pio2 for rp2350): 3 state machines and 30 instructions are used
    uint clk_fast;    // upper limit of SD clock (400 KHz or more), lower it for long wires. High Speed is not used if 25 MHz or less
    uint pin_clk;
    uint pin_cmd;
    uint pin_dat0;    // DAT0 to DAT3: pin_dat0 to pin_dat0 + 3
    bool high_speed;  // switch to High Speed (up to 50 MHz) if the card supports it
    bool pullup;      // cmd, dat0 to dat3 pins
} pico_fatfs_sdio_config_t;
#endif

// card interface mode
typedef enum {
    PICO_FATFS_IF_SPI = 0,  // SPI only (default): SPI peripheral or SPI PIO, selected by pins
#if PICO_FATFS_SDIO
    PICO_FATFS_IF_SDIO,     // SDIO only
    PICO_FATFS_IF_AUTO,     // SDIO, then SPI if SDIO fails (for a board wired for both)
#endif
} pico_fatfs_if_t;

// interface actually in use
typedef enum {
    PICO_FATFS_ACTIVE_NONE = 0,  // not initialized or initialization failed
    PICO_FATFS_ACTIVE_SPI,       // SPI peripheral
    PICO_FATFS_ACTIVE_SPI_PIO,   // SPI PIO
#if PICO_FATFS_SDIO
    PICO_FATFS_ACTIVE_SDIO,      // SDIO
#endif
} pico_fatfs_active_if_t;

#ifdef __cplusplus
extern "C" {
#endif

/**
* Set SPI configuration
* Call before f_mount() (also allowed after f_unmount() or a failed f_mount()).
*
* @param[in] config the pointer of pico_fatfs_spi_config_t to configure with
*
* @return true if configured for SPI, false if configured for PIO SPI
*/
bool pico_fatfs_set_spi_config(const pico_fatfs_spi_config_t* config);

/**
* Set SPI configuration (same as pico_fatfs_set_spi_config(), kept for compatibility)
*
* @param[in] config the pointer of pico_fatfs_spi_config_t to configure with
*
* @return true if configured for SPI, false if configured for PIO SPI
*/
bool pico_fatfs_set_config(const pico_fatfs_spi_config_t* config);

/**
* Get SPI configuration as given to pico_fatfs_set_spi_config() (or the default)
* To change some items, get the configuration, modify it and set it again.
*
* @param[out] config the pointer of pico_fatfs_spi_config_t to store the configuration
*/
void pico_fatfs_get_spi_config(pico_fatfs_spi_config_t* config);

/**
* Configure SPI PIO
*
* @param[in] pio the PIO instance (pio0/pio1 for rp2040, pio0/pio1/pio2 for rp2350)
* @param[in] sm the state machine number of the PIO (0 ~ 3)
*/
void pico_fatfs_config_spi_pio(PIO pio, uint sm);

/**
* Reset SPI access
*
* @return 1: OK, 0: Timeout
*/
int pico_fatfs_reboot_spi(void);

/**
* Get clk_slow frequency
* If called before disk_initialize(), it returns the default setting frequency.
* If called after disk_initialize(), it returns the actual operation frequency.
*
* @return frequency in Hz
*/
uint pico_fatfs_get_clk_slow_freq(void);

/**
* Get clk_fast frequency
* If called before disk_initialize(), it returns the default setting frequency.
* If called after disk_initialize(), it returns the actual operation frequency.
*
* @return frequency in Hz
*/
uint pico_fatfs_get_clk_fast_freq(void);

/**
* Set the pad (drive strength, slew rate and Schmitt trigger) of a pin of SPI and SPI PIO
* It is set to the pin each time before SPI is initialized by f_mount(), also when AUTO switches from SDIO to SPI.
* The library does not change the pad of a signal not set (the default of the SDK, or the setting of the application, stays).
* The suitable values depend on the board (e.g. a series resistor on SCK), so the application decides them.
*
* @param[in] signal PICO_FATFS_SPI_SCK, PICO_FATFS_SPI_MOSI, PICO_FATFS_SPI_MISO or PICO_FATFS_SPI_CS
* @param[in] pad the pad to set (copied), or NULL not to change the pad of the signal any more
*
* @return false if the signal is invalid
*/
bool pico_fatfs_set_spi_pad(pico_fatfs_spi_signal_t signal, const pico_fatfs_pad_t* pad);

/**
* Set card interface mode
* Call before f_mount() (also allowed after f_unmount() or a failed f_mount()).
* PICO_FATFS_IF_AUTO needs pico_fatfs_set_sdio_config() or pico_fatfs_load_auto_default(), otherwise f_mount() fails.
*
* @param[in] mode PICO_FATFS_IF_SPI (default), PICO_FATFS_IF_SDIO or PICO_FATFS_IF_AUTO
*/
void pico_fatfs_set_interface(pico_fatfs_if_t mode);

/**
* Get card interface mode set by pico_fatfs_set_interface()
*
* @return the mode
*/
pico_fatfs_if_t pico_fatfs_get_interface(void);

/**
* Get the interface used by the last disk initialization (f_mount())
*
* @return PICO_FATFS_ACTIVE_NONE if not initialized or failed, otherwise the interface in use
*/
pico_fatfs_active_if_t pico_fatfs_get_active_interface(void);

#if PICO_FATFS_SDIO
/**
* Set SDIO configuration
* Call before f_mount() (also allowed after f_unmount() or a failed f_mount()).
* Without this call, SDIO uses the default (pio0, 50 MHz, CLK GP2, CMD GP3, DAT0 - DAT3 GP4 - GP7, High Speed, pull-ups).
*
* @param[in] config the pointer of pico_fatfs_sdio_config_t to configure with
*
* @return false if the configuration is invalid (not applied): pins overlapping, not existing,
*         or not within GP0 - GP31 or GP16 - GP47, or clk_fast less than 400 KHz
*/
bool pico_fatfs_set_sdio_config(const pico_fatfs_sdio_config_t* config);

/**
* Get SDIO configuration
*
* @param[out] config the pointer of pico_fatfs_sdio_config_t to store the configuration
*/
void pico_fatfs_get_sdio_config(pico_fatfs_sdio_config_t* config);

/**
* Get SD clock frequency of SDIO
* If called before f_mount(), it returns clk_fast of the configuration.
* If called after f_mount() by SDIO, it returns the actual operation frequency.
*
* @return frequency in Hz
*/
uint pico_fatfs_get_sdio_clk_freq(void);

/**
* Enable / disable the fallback to Default Speed of SDIO
* If enabled (default), f_mount() initializes the card again at Default Speed (up to 25 MHz) when the timing
* to receive data cannot be calibrated at High Speed. If disabled, f_mount() fails instead, e.g. for a benchmark
* that must run at the intended clock. A card without High Speed uses Default Speed in either case.
*
* @param[in] enable true to enable the fallback
*/
void pico_fatfs_set_sdio_fallback_enabled(bool enable);

/**
* Get whether the fallback to Default Speed of SDIO is enabled
*
* @return true if enabled
*/
bool pico_fatfs_get_sdio_fallback_enabled(void);

/**
* Set the pad (drive strength, slew rate and Schmitt trigger) of pins of SDIO
* It is set to the pins each time before SDIO is initialized by f_mount(), also in AUTO.
* The library does not change the pad of a signal not set (the default of the SDK, or the setting of the application, stays).
* The suitable values depend on the board (e.g. a series resistor on CLK), so the application decides them.
*
* @param[in] signal PICO_FATFS_SDIO_CLK, PICO_FATFS_SDIO_CMD or PICO_FATFS_SDIO_DAT (DAT0 to DAT3 together)
* @param[in] pad the pad to set (copied), or NULL not to change the pad of the signal any more
*
* @return false if the signal is invalid
*/
bool pico_fatfs_set_sdio_pad(pico_fatfs_sdio_signal_t signal, const pico_fatfs_pad_t* pad);

/**
* Load the default for a board wired for both SPI and SDIO
* Sets the mode to PICO_FATFS_IF_AUTO, SPI to the default with CS GP7 and SDIO to the default.
* Change items afterwards by pico_fatfs_get_xxx_config() / pico_fatfs_set_xxx_config() if needed.
*/
void pico_fatfs_load_auto_default(void);
#endif

#ifdef __cplusplus
}
#endif