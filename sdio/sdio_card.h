/*------------------------------------------------------/
/ Copyright (c) 2026, Elehobica
/ Released under the BSD-2-Clause
/ refer to https://opensource.org/licenses/BSD-2-Clause
/------------------------------------------------------*/

// SD card driver in 4-bit SD bus mode by PIO + DMA
//  - one card, 4-bit bus only, High Speed (up to 50 MHz) if the card supports it, otherwise Default Speed (up to 25 MHz),
//    and the clock can be limited lower (e.g. for long wires)
//  - SDSC (v1 / v2) and SDHC / SDXC
//  - data buffers must be 4-byte aligned
//  - not reentrant: call from one core at a time
//  - resources (claimed at the first sdio_init(), released by sdio_deinit()): 3 state machines and
//    30 instructions of one PIO, IRQ flag 7 of that PIO, 5 DMA channels, 6 pins

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "hardware/pio.h"

#ifdef __cplusplus
extern "C" {
#endif

// maximum number of blocks in one read / write command
#ifndef SDIO_MAX_BLOCKS
#define SDIO_MAX_BLOCKS 64
#endif

#define SDIO_BLOCK_SIZE 512

typedef enum {
    SDIO_OK = 0,
    SDIO_ERR_TIMEOUT = -1,      // no response, or transfer / busy not finished in time
    SDIO_ERR_CRC = -2,          // CRC error of response or read data
    SDIO_ERR_RESPONSE = -3,     // unexpected response or error bits in card status
    SDIO_ERR_WRITE = -4,        // write CRC status is not "accepted"
    SDIO_ERR_PARAM = -5,
    SDIO_ERR_STATE = -6,        // not initialized
    SDIO_ERR_UNSUPPORTED = -7,  // card not supported
    SDIO_ERR_RESOURCE = -8      // PIO state machines / instruction memory or DMA channels not available
} sdio_result_t;

// pins and PIO
//  DAT0 to DAT3 use 4 consecutive pins from pin_dat0. All 6 pins must be different and within
//  GP0 - GP31 or GP16 - GP47 (GPIO base of the PIO is set to 16 if any pin is GP32 or above)
typedef struct {
    PIO  pio;
    uint clk_fast;              // upper limit of SD clock in Hz after the initialization (400 KHz or more).
                                // High Speed is not used if 25 MHz or less
    uint pin_clk;
    uint pin_cmd;
    uint pin_dat0;
    bool high_speed;            // switch to High Speed by CMD6 at sdio_init() if the card supports it
    bool pullup;                // internal pull-ups on CMD and DAT0 - DAT3
} sdio_card_config_t;

typedef struct {
    bool     high_capacity;     // SDHC / SDXC (block addressing)
    bool     v2;                // responded to CMD8
    uint32_t sector_count;
    uint16_t rca;
    uint32_t ocr;
    uint32_t cid[4];            // cid[0]: bits 127:96
    uint32_t csd[4];            // csd[0]: bits 127:96
} sdio_card_info_t;

typedef struct {
    uint32_t cmd_timeout;
    uint32_t cmd_crc_error;
    uint32_t read_crc_error;
    uint32_t write_crc_status_error;
    uint32_t data_timeout;
} sdio_error_count_t;

// set pins, PIO and options (default: pio0, 50 MHz, CLK GP2, CMD GP3, DAT0 - DAT3 GP4 - GP7, High Speed, pull-ups)
//   returns false (configuration unchanged) if the pins or clk_fast are not valid
//   if the resources are claimed and the configuration changes, they are released (sdio_deinit())
bool sdio_set_config(const sdio_card_config_t* config);
void sdio_get_config(sdio_card_config_t* config);
// claim PIO / DMA resources (if not claimed yet), identify the card, select 4-bit bus, switch to High Speed
// (if enabled and supported) and raise the clock. Returns SDIO_ERR_RESOURCE if the resources are not available
// (nothing stays claimed then)
int sdio_init(void);
// release PIO state machines and instruction memory, DMA channels and pins (no-op if not claimed)
void sdio_deinit(void);
// enable / disable switching to High Speed at the next sdio_init() (initial value: high_speed of the configuration)
void sdio_set_high_speed_enabled(bool enable);
// true if the card was switched to High Speed at the last sdio_init()
bool sdio_is_high_speed(void);
const sdio_card_info_t* sdio_get_card_info(void);
const char* sdio_result_str(int result);

// SD clock = sys clock / (2 * (div_int + div_frac / 256))
int sdio_set_clock_divider(uint16_t div_int, uint8_t div_frac);
uint32_t sdio_get_clock_hz(void);
// sampling phase of CMD / DAT input:
//   delay: extra PIO cycle (half SD clock) after sync to clock (0 or 1), bypass: bypass input synchronizers
void sdio_set_rx_timing(unsigned delay, bool bypass);
void sdio_get_rx_timing(unsigned* delay, bool* bypass);

// number of rx timing settings: index = delay * 2 + bypass, in order of sampling time
#define SDIO_RX_TIMING_NUM 4
// calibrate rx timing at the current clock (call after sdio_init() or a clock change):
//   reads LBA 0 and the first partition (found in the MBR) several times with each setting,
//   passes if all reads have no error (CRC of data and responses), and selects the passing setting
//   farthest from the failing ones in sampling phase (see sdio/README.md). If two or more are equally
//   far, the lowest index is selected (empirical rule, see sdio/README.md).
//   work: buffer aligned to 4 bytes of work_blocks * 512 bytes (8 or more recommended, up to
//   SDIO_MAX_BLOCKS used). Returns SDIO_ERR_CRC if no setting passed (default setting kept).
//   Takes 10 - 20 ms at 30 - 50 MHz (measured on rp2350)
int sdio_calibrate_rx_timing(void* work, uint32_t work_blocks);
// settings passed in the last calibration (bit i: index i), 0 if not calibrated since sdio_init()
uint8_t sdio_get_rx_calib_pass(void);

// read blocks (blocking), count is not limited
int sdio_read_blocks(void* buf, uint32_t lba, uint32_t count);

// write blocks (blocking), count is not limited
int sdio_write_blocks(const void* buf, uint32_t lba, uint32_t count);

// card status by CMD13 (R1)
int sdio_get_card_status(uint32_t* status);

const sdio_error_count_t* sdio_get_error_count(void);

// index of the last command sent (to find which step of sdio_init() failed)
uint8_t sdio_get_last_cmd(void);

// debug of the last write error detected in data phase: words received from the DAT state machine
// (CRC status token of each block in bits 31:28, "0101" = accepted, then end marker) and blocks of the write
const uint32_t* sdio_get_write_error_info(uint32_t* received, uint32_t* count);

// debug of the last recovery after a read / write error
typedef struct {
    uint32_t count;         // number of recoveries
    uint8_t failed_cmd;     // last command before the recovery
    uint32_t failed_arg;    // its argument (block address for read / write commands of SDHC / SDXC)
    uint32_t failed_r1;     // its response (bits 39:8), all 1 if not received
    int status_result;      // result of CMD13 in the recovery
    uint32_t status;        // card status by the CMD13, all 1 if not received
    bool cmd12_sent;        // CMD12 sent because the card was in data / rcv state or the state was unknown
    // state at the start of the recovery (before the transfer is aborted)
    uint8_t dat_pc;         // DAT state machine: program counter (offset in sdio_cmd_dat program)
    uint8_t cmd_pc;         // CMD state machine: program counter (offset in sdio_cmd_dat program)
    uint8_t dat_rx_level;   // DAT state machine: words in RX FIFO
    uint8_t dat_tx_level;   // DAT state machine: words in TX FIFO
    uint8_t dat_pins;       // levels of DAT3-0 (bits 3:0)
    bool rx_busy;           // DMA data channel of reception busy
    uint32_t rx_remaining;  // its remaining transfer count (words)
    uint32_t rx_ctrl_loaded;  // control blocks loaded by the chain channel (2 per block: data, CRC)
    bool tx_busy;           // DMA channel feeding tokens to the DAT state machine busy
    uint32_t tx_remaining;  // its remaining transfer count (words)
    bool clk_sm_enabled;    // clock state machine enabled
    uint16_t pin_samples;   // number of samples of the pins below (taken at irregular intervals, about 50 us)
    uint16_t clk_high;      // samples with CLK high (0 or all: the clock does not toggle)
    uint16_t dat0_high;     // samples with DAT0 high (all: the card sends nothing on DAT0)
} sdio_recover_info_t;
const sdio_recover_info_t* sdio_get_recover_info(void);

#ifdef __cplusplus
}
#endif
