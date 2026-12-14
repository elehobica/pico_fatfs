/*------------------------------------------------------/
/ Copyright (c) 2026, Elehobica
/ Released under the BSD-2-Clause
/ refer to https://opensource.org/licenses/BSD-2-Clause
/------------------------------------------------------*/

// Internal interface between diskio_dispatch.c (FatFs disk_*() functions) and the SPI (spi/tf_card.c)
// and SDIO (sdio/sdio_diskio.c) implementations. Not for applications.

#pragma once

#include <stdbool.h>

#include "ff.h"
#include "diskio.h"

#ifdef __cplusplus
extern "C" {
#endif

/* SPI (spi/tf_card.c) */
DSTATUS spi_disk_initialize(BYTE drv);
DSTATUS spi_disk_status(BYTE drv);
DRESULT spi_disk_read(BYTE drv, BYTE* buff, LBA_t sector, UINT count);
DRESULT spi_disk_write(BYTE drv, const BYTE* buff, LBA_t sector, UINT count);
DRESULT spi_disk_ioctl(BYTE drv, BYTE cmd, void* buff);
// release the SPI peripheral or the PIO state machine / program, and the pins (no-op if not initialized)
void spi_disk_deinit(void);
// true if SPI PIO is used instead of the SPI peripheral
bool spi_disk_is_pio(void);

/* SDIO (sdio/sdio_diskio.c, only with PICO_FATFS_SDIO) */
DSTATUS sdio_disk_initialize(BYTE drv);
DSTATUS sdio_disk_status(BYTE drv);
DRESULT sdio_disk_read(BYTE drv, BYTE* buff, LBA_t sector, UINT count);
DRESULT sdio_disk_write(BYTE drv, const BYTE* buff, LBA_t sector, UINT count);
DRESULT sdio_disk_ioctl(BYTE drv, BYTE cmd, void* buff);
// release the PIO state machines / programs, DMA channels and pins (no-op if not initialized)
void sdio_disk_deinit(void);
// true if pico_fatfs_set_sdio_config() or pico_fatfs_load_auto_default() has been called
bool sdio_disk_is_configured(void);

#ifdef __cplusplus
}
#endif
