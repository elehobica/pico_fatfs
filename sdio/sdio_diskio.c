/*------------------------------------------------------/
/ Copyright (c) 2026, Elehobica
/ Released under the BSD-2-Clause
/ refer to https://opensource.org/licenses/BSD-2-Clause
/------------------------------------------------------*/

// FatFs disk I/O layer (drive 0) on the SDIO driver (sdio_card.c), called from diskio_dispatch.c,
// and the SDIO part of the public API in tf_card.h
// FatFs headers (ff.h, diskio.h, ffconf.h) are provided by the pico_fatfs target or by the application.

#include <stdint.h>
#include <string.h>

#include "diskio_internal.h"
#include "tf_card.h"

#include "sdio_card.h"

#if !PICO_FATFS_SDIO
#error "PICO_FATFS_SDIO must be defined to 1 (link pico_fatfs_sdio)"
#endif

// blocks of the staging buffer for buffers not aligned to 4 bytes
#ifndef PICO_FATFS_SDIO_STAGE_BLOCKS
#define PICO_FATFS_SDIO_STAGE_BLOCKS 8
#endif
#if PICO_FATFS_SDIO_STAGE_BLOCKS < 1
#error "PICO_FATFS_SDIO_STAGE_BLOCKS must be 1 or more"
#endif

#define SDIO_DISKIO_RETRY 2  // retries of a read / write command on error (e.g. CRC error)

static DSTATUS _stat = STA_NOINIT;
// a read / write failed after its retries: the next disk_initialize() (e.g. f_mount() retried by the
// application) initializes and calibrates the card again instead of keeping the current state
static bool _reinit = false;
static bool _fallback_enabled = true;  // fallback to Default Speed if the calibration fails at High Speed
// pads set by pico_fatfs_set_sdio_pad() (not changed by the library unless set)
static pico_fatfs_pad_t _pad[PICO_FATFS_SDIO_SIGNAL_NUM];
static bool _pad_set[PICO_FATFS_SDIO_SIGNAL_NUM] = {false};
static bool _configured = false;  // pico_fatfs_set_sdio_config() or pico_fatfs_load_auto_default() called
// FatFs passes the user buffer directly for whole sectors, which is not aligned to 4 bytes if the
// buffer address and the file position differ in alignment (e.g. 6 bytes per frame of 24-bit stereo).
// DMA needs aligned buffers, so such data is copied through this buffer by multiple block commands
static uint32_t _stage[PICO_FATFS_SDIO_STAGE_BLOCKS * SDIO_BLOCK_SIZE / 4];

/*-----------------------------------------------------------------------*/
/* Public API (tf_card.h)                                                */
/*-----------------------------------------------------------------------*/

bool pico_fatfs_set_sdio_config(const pico_fatfs_sdio_config_t* config)
{
    if (config == NULL) return false;
    const sdio_card_config_t c = {
        .pio = config->pio,
        .clk_fast = config->clk_fast,
        .pin_clk = config->pin_clk,
        .pin_cmd = config->pin_cmd,
        .pin_dat0 = config->pin_dat0,
        .high_speed = config->high_speed,
        .pullup = config->pullup
    };
    if (!sdio_set_config(&c)) return false;
    _configured = true;
    return true;
}

void pico_fatfs_get_sdio_config(pico_fatfs_sdio_config_t* config)
{
    sdio_card_config_t c;
    sdio_get_config(&c);
    config->pio = c.pio;
    config->clk_fast = c.clk_fast;
    config->pin_clk = c.pin_clk;
    config->pin_cmd = c.pin_cmd;
    config->pin_dat0 = c.pin_dat0;
    config->high_speed = c.high_speed;
    config->pullup = c.pullup;
}

void pico_fatfs_load_auto_default(void)
{
    const pico_fatfs_spi_config_t spi_config = {
        spi0,
        CLK_SLOW_DEFAULT,
        CLK_FAST_DEFAULT,
        PIN_SPI0_MISO_DEFAULT,
        PIN_SPI0_CS_AUTO_DEFAULT,
        PIN_SPI0_SCK_DEFAULT,
        PIN_SPI0_MOSI_DEFAULT,
        true
    };
    const pico_fatfs_sdio_config_t sdio_config = {
        SDIO_DEFAULT_PIO,
        SDIO_CLK_FAST_DEFAULT,
        PIN_SDIO_CLK_DEFAULT,
        PIN_SDIO_CMD_DEFAULT,
        PIN_SDIO_DAT0_DEFAULT,
        true,
        true
    };
    pico_fatfs_set_spi_config(&spi_config);
    pico_fatfs_set_sdio_config(&sdio_config);
    pico_fatfs_set_interface(PICO_FATFS_IF_AUTO);
}

uint pico_fatfs_get_sdio_clk_freq(void)
{
    const uint32_t hz = sdio_get_clock_hz();
    if (hz != 0) return hz;
    sdio_card_config_t c;
    sdio_get_config(&c);
    return c.clk_fast;
}

void pico_fatfs_set_sdio_fallback_enabled(bool enable)
{
    _fallback_enabled = enable;
}

bool pico_fatfs_get_sdio_fallback_enabled(void)
{
    return _fallback_enabled;
}

bool pico_fatfs_set_sdio_pad(pico_fatfs_sdio_signal_t signal, const pico_fatfs_pad_t* pad)
{
    if ((uint)signal >= PICO_FATFS_SDIO_SIGNAL_NUM) return false;
    _pad_set[signal] = (pad != NULL);
    if (pad != NULL) _pad[signal] = *pad;
    return true;
}

static void _set_pad(uint pin, const pico_fatfs_pad_t* pad)
{
    gpio_set_drive_strength(pin, pad->drive);
    gpio_set_slew_rate(pin, pad->slew);
    gpio_set_input_hysteresis_enabled(pin, pad->schmitt);
}

/*-----------------------------------------------------------------------*/
/* Internal functions for diskio_dispatch.c                              */
/*-----------------------------------------------------------------------*/

bool sdio_disk_is_configured(void)
{
    return _configured;
}

void sdio_disk_deinit(void)
{
    sdio_deinit();
    _stat = STA_NOINIT;
    _reinit = false;
}

static bool _init_and_calibrate(void)
{
    // pads given by the application, before the clock starts
    // (also after SPI in AUTO, which may have set other ones to the same pins)
    sdio_card_config_t c;
    sdio_get_config(&c);
    if (_pad_set[PICO_FATFS_SDIO_CLK]) _set_pad(c.pin_clk, &_pad[PICO_FATFS_SDIO_CLK]);
    if (_pad_set[PICO_FATFS_SDIO_CMD]) _set_pad(c.pin_cmd, &_pad[PICO_FATFS_SDIO_CMD]);
    if (_pad_set[PICO_FATFS_SDIO_DAT]) {
        for (uint i = 0; i < 4; i++) _set_pad(c.pin_dat0 + i, &_pad[PICO_FATFS_SDIO_DAT]);
    }
    return sdio_init() == SDIO_OK && sdio_calibrate_rx_timing(_stage, PICO_FATFS_SDIO_STAGE_BLOCKS) == SDIO_OK;
}

// initialize and calibrate rx timing (the staging buffer is used as work area)
// if no rx timing passes at High Speed, initialize again at Default Speed (if the fallback is enabled)
static bool _init_card(void)
{
    if (_init_and_calibrate()) return true;
    if (!_fallback_enabled || !sdio_is_high_speed()) return false;
    sdio_set_high_speed_enabled(false);
    const bool ok = _init_and_calibrate();
    sdio_card_config_t c;
    sdio_get_config(&c);
    sdio_set_high_speed_enabled(c.high_speed);
    return ok;
}

DSTATUS sdio_disk_initialize(BYTE drv)
{
    if (drv) return STA_NOINIT;
    // keep the current clock / rx timing if the card is already initialized and calibrated, and no read /
    // write has failed since: a retry after a failure must not reuse the state it failed with
    uint32_t status;
    const bool keep = !_reinit && sdio_get_rx_calib_pass() != 0 && sdio_get_card_status(&status) == SDIO_OK;
    if (keep || _init_card()) {
        _stat &= ~STA_NOINIT;
        _reinit = false;
    } else {
        _stat = STA_NOINIT;
    }
    return _stat;
}

static int _read(void* buf, uint32_t sector, uint32_t count)
{
    int rc;
    int retry = SDIO_DISKIO_RETRY;
    while ((rc = sdio_read_blocks(buf, sector, count)) != SDIO_OK && rc != SDIO_ERR_STATE && rc != SDIO_ERR_PARAM && retry-- > 0) {}
    if (rc != SDIO_OK) _reinit = true;
    return rc;
}

#if FF_FS_READONLY == 0
static int _write(const void* buf, uint32_t sector, uint32_t count)
{
    int rc;
    int retry = SDIO_DISKIO_RETRY;
    while ((rc = sdio_write_blocks(buf, sector, count)) != SDIO_OK && rc != SDIO_ERR_STATE && rc != SDIO_ERR_PARAM && retry-- > 0) {}
    if (rc != SDIO_OK) _reinit = true;
    return rc;
}
#endif

DSTATUS sdio_disk_status(BYTE drv)
{
    if (drv) return STA_NOINIT;
    return _stat;
}

DRESULT sdio_disk_read(BYTE drv, BYTE* buff, LBA_t sector, UINT count)
{
    if (drv || count == 0) return RES_PARERR;
    if (_stat & STA_NOINIT) return RES_NOTRDY;
    if (((uintptr_t)buff & 3u) == 0) {
        return _read(buff, (uint32_t)sector, count) == SDIO_OK ? RES_OK : RES_ERROR;
    }
    while (count > 0) {
        const UINT n = (count < PICO_FATFS_SDIO_STAGE_BLOCKS) ? count : PICO_FATFS_SDIO_STAGE_BLOCKS;
        if (_read(_stage, (uint32_t)sector, n) != SDIO_OK) return RES_ERROR;
        memcpy(buff, _stage, n * SDIO_BLOCK_SIZE);
        buff += n * SDIO_BLOCK_SIZE;
        sector += n;
        count -= n;
    }
    return RES_OK;
}

#if FF_FS_READONLY == 0
// blocking: returns after the card has finished programming (not busy)
DRESULT sdio_disk_write(BYTE drv, const BYTE* buff, LBA_t sector, UINT count)
{
    if (drv || count == 0) return RES_PARERR;
    if (_stat & STA_NOINIT) return RES_NOTRDY;
    if (((uintptr_t)buff & 3u) == 0) {
        return _write(buff, (uint32_t)sector, count) == SDIO_OK ? RES_OK : RES_ERROR;
    }
    while (count > 0) {
        const UINT n = (count < PICO_FATFS_SDIO_STAGE_BLOCKS) ? count : PICO_FATFS_SDIO_STAGE_BLOCKS;
        memcpy(_stage, buff, n * SDIO_BLOCK_SIZE);
        if (_write(_stage, (uint32_t)sector, n) != SDIO_OK) return RES_ERROR;
        buff += n * SDIO_BLOCK_SIZE;
        sector += n;
        count -= n;
    }
    return RES_OK;
}
#endif

DRESULT sdio_disk_ioctl(BYTE drv, BYTE cmd, void* buff)
{
    if (drv) return RES_PARERR;
    if (_stat & STA_NOINIT) return RES_NOTRDY;
    switch (cmd) {
        case CTRL_SYNC:
            return RES_OK;  // writes are blocking
        case GET_SECTOR_COUNT:
            *(LBA_t*)buff = (LBA_t)sdio_get_card_info()->sector_count;
            return RES_OK;
        case GET_SECTOR_SIZE:
            *(WORD*)buff = SDIO_BLOCK_SIZE;
            return RES_OK;
        case GET_BLOCK_SIZE:
            *(DWORD*)buff = 1;  // unknown
            return RES_OK;
        case MMC_GET_CID: {  // 16 bytes in the order of transmission (MID first)
            const uint32_t* cid = sdio_get_card_info()->cid;
            BYTE* b = (BYTE*)buff;
            for (int i = 0; i < 16; i++) {
                b[i] = (BYTE)(cid[i / 4] >> (24 - 8 * (i % 4)));
            }
            return RES_OK;
        }
        default:
            return RES_PARERR;
    }
}
