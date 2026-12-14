/*------------------------------------------------------/
/ Copyright (c) 2026, Elehobica
/ Released under the BSD-2-Clause
/ refer to https://opensource.org/licenses/BSD-2-Clause
/------------------------------------------------------*/

// FatFs disk I/O functions (disk_*()) dispatched to SPI (spi/tf_card.c) or SDIO (sdio/sdio_diskio.c)
// SDIO is compiled in only with PICO_FATFS_SDIO (defined by linking pico_fatfs_sdio).

#include "diskio_internal.h"
#include "tf_card.h"

#if PICO_FATFS_SDIO
#define SDIO_INIT_TRIES_AUTO 3  // tries of SDIO initialization in PICO_FATFS_IF_AUTO
#endif

static pico_fatfs_if_t _mode = PICO_FATFS_IF_SPI;
static pico_fatfs_active_if_t _active = PICO_FATFS_ACTIVE_NONE;

void pico_fatfs_set_interface(pico_fatfs_if_t mode)
{
    _mode = mode;
#if PICO_FATFS_SDIO
    // release SDIO resources (e.g. PIO shared with SPI PIO) when SDIO is no longer used
    if (mode == PICO_FATFS_IF_SPI && _active == PICO_FATFS_ACTIVE_SDIO) {
        sdio_disk_deinit();
        _active = PICO_FATFS_ACTIVE_NONE;
    }
#endif
}

pico_fatfs_if_t pico_fatfs_get_interface(void)
{
    return _mode;
}

pico_fatfs_active_if_t pico_fatfs_get_active_interface(void)
{
    return _active;
}

static DSTATUS _init_spi(BYTE drv)
{
#if PICO_FATFS_SDIO
    sdio_disk_deinit();
#endif
    const DSTATUS st = spi_disk_initialize(drv);
    if (st & STA_NOINIT) {
        _active = PICO_FATFS_ACTIVE_NONE;
    } else {
        _active = spi_disk_is_pio() ? PICO_FATFS_ACTIVE_SPI_PIO : PICO_FATFS_ACTIVE_SPI;
    }
    return st;
}

#if PICO_FATFS_SDIO
static DSTATUS _init_sdio(BYTE drv, int tries)
{
    spi_disk_deinit();
    DSTATUS st = STA_NOINIT;
    for (int i = 0; i < tries && (st & STA_NOINIT); i++) {
        st = sdio_disk_initialize(drv);
    }
    if (st & STA_NOINIT) {
        sdio_disk_deinit();  // give back the resources and the pins (e.g. to SPI in auto mode)
        _active = PICO_FATFS_ACTIVE_NONE;
    } else {
        _active = PICO_FATFS_ACTIVE_SDIO;
    }
    return st;
}
#endif

DSTATUS disk_initialize(BYTE drv)
{
    if (drv) return STA_NOINIT;
    switch (_mode) {
#if PICO_FATFS_SDIO
        case PICO_FATFS_IF_SDIO:
            return _init_sdio(drv, 1);
        case PICO_FATFS_IF_AUTO: {
            // SDIO pins must be given explicitly (also to detect a missing pico_fatfs_load_auto_default())
            if (!sdio_disk_is_configured()) {
                _active = PICO_FATFS_ACTIVE_NONE;
                return STA_NOINIT;
            }
            const DSTATUS st = _init_sdio(drv, SDIO_INIT_TRIES_AUTO);
            if (!(st & STA_NOINIT)) return st;
            return _init_spi(drv);
        }
#endif
        case PICO_FATFS_IF_SPI:
            return _init_spi(drv);
        default:
            _active = PICO_FATFS_ACTIVE_NONE;
            return STA_NOINIT;
    }
}

DSTATUS disk_status(BYTE drv)
{
    switch (_active) {
        case PICO_FATFS_ACTIVE_SPI:
        case PICO_FATFS_ACTIVE_SPI_PIO:
            return spi_disk_status(drv);
#if PICO_FATFS_SDIO
        case PICO_FATFS_ACTIVE_SDIO:
            return sdio_disk_status(drv);
#endif
        default:
            return STA_NOINIT;
    }
}

DRESULT disk_read(BYTE drv, BYTE* buff, LBA_t sector, UINT count)
{
    switch (_active) {
        case PICO_FATFS_ACTIVE_SPI:
        case PICO_FATFS_ACTIVE_SPI_PIO:
            return spi_disk_read(drv, buff, sector, count);
#if PICO_FATFS_SDIO
        case PICO_FATFS_ACTIVE_SDIO:
            return sdio_disk_read(drv, buff, sector, count);
#endif
        default:
            return RES_NOTRDY;
    }
}

#if FF_FS_READONLY == 0
DRESULT disk_write(BYTE drv, const BYTE* buff, LBA_t sector, UINT count)
{
    switch (_active) {
        case PICO_FATFS_ACTIVE_SPI:
        case PICO_FATFS_ACTIVE_SPI_PIO:
            return spi_disk_write(drv, buff, sector, count);
#if PICO_FATFS_SDIO
        case PICO_FATFS_ACTIVE_SDIO:
            return sdio_disk_write(drv, buff, sector, count);
#endif
        default:
            return RES_NOTRDY;
    }
}
#endif

DRESULT disk_ioctl(BYTE drv, BYTE cmd, void* buff)
{
    switch (_active) {
        case PICO_FATFS_ACTIVE_SPI:
        case PICO_FATFS_ACTIVE_SPI_PIO:
            return spi_disk_ioctl(drv, cmd, buff);
#if PICO_FATFS_SDIO
        case PICO_FATFS_ACTIVE_SDIO:
            return sdio_disk_ioctl(drv, cmd, buff);
#endif
        default:
            return RES_NOTRDY;
    }
}

#if !FF_FS_READONLY && !FF_FS_NORTC
/* get the current time (override it in the application) */
__attribute__((weak))
DWORD get_fattime (void)
{
    return 0;
}
#endif
