/*------------------------------------------------------/
/ Copyright (c) 2026, Elehobica
/ Released under the BSD-2-Clause
/ refer to https://opensource.org/licenses/BSD-2-Clause
/------------------------------------------------------*/

// FatFs write / read benchmark with the same procedure and output format as
// the benchmark of pico_fatfs (tests/common/benchmark.cpp) for comparison with SPI:
// 5 MB file "bench.dat" pre-allocated, written and read by 512 bytes, 4 passes each by default,
// speed in KB/s (1 KB = 1000 bytes), latency of each f_write() / f_read() (first one excluded)

#include "fatfs_bench.h"

#include <cstdarg>
#include <cstdint>
#include <cstdio>

#include "pico/stdlib.h"

#include "ff.h"
#include "diskio.h"
#include "sdio_card.h"

#if defined(PICO_RP2350)
#define PICO_STR_LONG "Pico 2 (rp2350)"
#define PICO_STR "pico2"
#else
#define PICO_STR_LONG "Pico (rp2040)"
#define PICO_STR "pico"
#endif

static constexpr bool PRE_ALLOCATE = true;
static constexpr bool SKIP_FIRST_LATENCY = true;
static constexpr size_t BUF_SIZE_OPTIONS[] = {512, 4096, 32768};  // same as pico_fatfs benchmark
static constexpr size_t NUM_BUF_SIZE_OPTIONS = sizeof(BUF_SIZE_OPTIONS) / sizeof(BUF_SIZE_OPTIONS[0]);
static constexpr size_t BUF_SIZE_MAX = 32768;
static constexpr uint32_t FILE_SIZE_MB = 5;
static constexpr int PASS_COUNT_DEFAULT = 4;
static constexpr int PASS_COUNT_MAX = 9;
static constexpr int KEY_ABORT = 0x03;  // Ctrl-C
static constexpr uint32_t FILE_SIZE = 1000000UL * FILE_SIZE_MB;

static uint32_t _buf32[(BUF_SIZE_MAX + 3) / 4];
static uint8_t* const _bufp = (uint8_t*)_buf32;
static FATFS _fs;
static FIL _fil;
static int _pass_count = PASS_COUNT_DEFAULT;
static size_t _buf_size_idx = 0;

void fatfs_bench_next_buf_size()
{
    _buf_size_idx = (_buf_size_idx + 1) % NUM_BUF_SIZE_OPTIONS;
}

size_t fatfs_bench_get_buf_size()
{
    return BUF_SIZE_OPTIONS[_buf_size_idx];
}

void fatfs_bench_set_pass_count(int count)
{
    if (count >= 1 && count <= PASS_COUNT_MAX) {
        _pass_count = count;
    }
}

int fatfs_bench_get_pass_count()
{
    return _pass_count;
}

// true if Ctrl-C has been received (other characters are discarded)
static bool _abort_requested()
{
    bool abort = false;
    int c;
    while ((c = getchar_timeout_us(0)) != PICO_ERROR_TIMEOUT) {
        if (c == KEY_ABORT) {
            abort = true;
        }
    }
    return abort;
}

static bool _abort()
{
    printf("\nAborted\n");
    f_close(&_fil);
    f_unmount("");
    return false;
}

// output to console and log (saved to the card on request)
static char _log[2048];
static size_t _log_len;

static void _out(const char* fmt, ...)
{
    char s[128];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(s, sizeof(s), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n >= sizeof(s)) n = sizeof(s) - 1;
    fputs(s, stdout);
    if (_log_len + n < sizeof(_log)) {
        for (int i = 0; i < n; i++) _log[_log_len++] = s[i];
    }
}

static bool _fail(const char* what, FRESULT fr)
{
    printf("%s error %d\n", what, (int)fr);
    // state of the SDIO driver for debugging
    const sdio_error_count_t* e = sdio_get_error_count();
    const sdio_recover_info_t* ri = sdio_get_recover_info();
    printf("errors: cmd timeout %lu, cmd crc %lu, read crc %lu, write crc status %lu, data timeout %lu\n",
           (unsigned long)e->cmd_timeout, (unsigned long)e->cmd_crc_error, (unsigned long)e->read_crc_error,
           (unsigned long)e->write_crc_status_error, (unsigned long)e->data_timeout);
    printf("recover #%lu: CMD%u resp %08lx, CMD13 %s status %08lx (state %lu), CMD12 %s\n", (unsigned long)ri->count,
           ri->failed_cmd, (unsigned long)ri->failed_r1, sdio_result_str(ri->status_result),
           (unsigned long)ri->status, (unsigned long)((ri->status >> 9) & 0xf), ri->cmd12_sent ? "sent" : "not sent");
    f_close(&_fil);
    f_unmount("");
    return false;
}

// card identification from CID: manufacturer ID, OEM ID, product name, revision and manufacturing date
// (the serial number is not shown because the logs are published)
static void _card_id_str(char* str, size_t size)
{
    BYTE cid[16];
    if (disk_ioctl(0, MMC_GET_CID, cid) != RES_OK) {
        snprintf(str, size, "unknown");
        return;
    }
    char oid[3];
    char pnm[6];
    for (int i = 0; i < 2; i++) oid[i] = (cid[1 + i] >= 0x20 && cid[1 + i] < 0x7f) ? (char)cid[1 + i] : '?';
    oid[2] = '\0';
    for (int i = 0; i < 5; i++) pnm[i] = (cid[3 + i] >= 0x20 && cid[3 + i] < 0x7f) ? (char)cid[3 + i] : '?';
    pnm[5] = '\0';
    const unsigned year = 2000 + (((cid[13] & 0xfu) << 4) | (cid[14] >> 4));
    const unsigned month = cid[14] & 0xfu;
    snprintf(str, size, "MID 0x%02x, OID %s, PNM %s, PRV %u.%u, MDT %u/%02u", cid[0], oid, pnm, cid[8] >> 4, cid[8] & 0xfu,
             year, month);
}

bool fatfs_bench()
{
    FRESULT fr;
    UINT br, bw;
    _log_len = 0;

    _out("======================\n");
    _out("== sdio_driver_test ==\n");
    _out("======================\n");
    _out("%s\n", PICO_STR_LONG);
    _out("SDIO (4-bit) configured\n");

    fr = f_mount(&_fs, "", 1);
    if (fr != FR_OK) return _fail("mount", fr);
    unsigned delay;
    bool bypass;
    sdio_get_rx_timing(&delay, &bypass);
    _out("Operation  clk: %5.2f MHz (rx delay %u, bypass %d)\n", sdio_get_clock_hz() / 1e6, delay, bypass ? 1 : 0);
    _out("mount ok\n");
    switch (_fs.fs_type) {
        case FS_FAT12: _out("Type is FAT12\n"); break;
        case FS_FAT16: _out("Type is FAT16\n"); break;
        case FS_FAT32: _out("Type is FAT32\n"); break;
        case FS_EXFAT: _out("Type is EXFAT\n"); break;
        default: _out("Type is unknown\n"); break;
    }
    _out("Card size: %7.2f GB (GB = 1E9 bytes)\n", _fs.csize * _fs.n_fatent * 512E-9);
    {
        char card_id[64];
        _card_id_str(card_id, sizeof(card_id));
        _out("Card ID: %s\n\n", card_id);
    }

    fr = f_open(&_fil, "bench.dat", FA_READ | FA_WRITE | FA_CREATE_ALWAYS);
    if (fr != FR_OK) return _fail("open", fr);

    const size_t BUF_SIZE = BUF_SIZE_OPTIONS[_buf_size_idx];

    // fill buf with known data
    for (size_t i = 0; i < (BUF_SIZE - 2); i++) {
        _bufp[i] = 'A' + (i % 26);
    }
    _bufp[BUF_SIZE - 2] = '\r';
    _bufp[BUF_SIZE - 1] = '\n';

    _out("FILE_SIZE_MB = %lu\n", (unsigned long)FILE_SIZE_MB);
    _out("BUF_SIZE = %u bytes\n", (unsigned)BUF_SIZE);
    _out("Starting write test, please wait.\n\n");

    const uint32_t n = FILE_SIZE / BUF_SIZE;  // FILE_SIZE rounded down to a multiple of BUF_SIZE
    _out("write speed and latency\n");
    _out("speed,max,min,avg\n");
    _out("KB/Sec,usec,usec,usec\n");
    for (int nTest = 0; nTest < _pass_count; nTest++) {
        fr = f_lseek(&_fil, 0);
        if (fr != FR_OK) return _fail("lseek", fr);
        fr = f_truncate(&_fil);
        if (fr != FR_OK) return _fail("truncate", fr);
        if (PRE_ALLOCATE) {
            fr = f_expand(&_fil, FILE_SIZE, 0);
            if (fr != FR_OK) return _fail("preallocate", fr);
        }
        uint32_t maxLatency = 0;
        uint32_t minLatency = 9999999;
        uint32_t totalLatency = 0;
        bool skipLatency = SKIP_FIRST_LATENCY;
        uint32_t t = to_ms_since_boot(get_absolute_time());
        for (uint32_t i = 0; i < n; i++) {
            uint32_t m = to_us_since_boot(get_absolute_time());
            fr = f_write(&_fil, _bufp, BUF_SIZE, &bw);
            if (fr != FR_OK || bw != BUF_SIZE) return _fail("write", fr);
            m = to_us_since_boot(get_absolute_time()) - m;
            totalLatency += m;
            if (skipLatency) {
                // Wait until first write to SD, not just a copy to the cache.
                skipLatency = f_tell(&_fil) < 512;
            } else {
                if (maxLatency < m) maxLatency = m;
                if (minLatency > m) minLatency = m;
            }
            if ((i & 63) == 63 && _abort_requested()) return _abort();
        }
        fr = f_sync(&_fil);
        if (fr != FR_OK) return _fail("f_sync", fr);
        t = to_ms_since_boot(get_absolute_time()) - t;
        const float s = f_size(&_fil);
        _out("%7.4f, %lu, %lu, %lu\n", s / t, (unsigned long)maxLatency, (unsigned long)minLatency, (unsigned long)(totalLatency / n));
    }

    _out("\n");
    _out("Starting read test, please wait.\n\n");
    _out("read speed and latency\n");
    _out("speed,max,min,avg\n");
    _out("KB/Sec,usec,usec,usec\n");
    for (int nTest = 0; nTest < _pass_count; nTest++) {
        fr = f_rewind(&_fil);
        if (fr != FR_OK) return _fail("rewind", fr);
        uint32_t maxLatency = 0;
        uint32_t minLatency = 9999999;
        uint32_t totalLatency = 0;
        bool skipLatency = SKIP_FIRST_LATENCY;
        uint32_t t = to_ms_since_boot(get_absolute_time());
        for (uint32_t i = 0; i < n; i++) {
            _bufp[BUF_SIZE - 1] = 0;
            uint32_t m = to_us_since_boot(get_absolute_time());
            fr = f_read(&_fil, _bufp, BUF_SIZE, &br);
            if (fr != FR_OK || br != BUF_SIZE) return _fail("read", fr);
            m = to_us_since_boot(get_absolute_time()) - m;
            totalLatency += m;
            if (_bufp[BUF_SIZE - 1] != '\n') {
                printf("data check error\n");
                return _fail("data check", FR_OK);
            }
            if (skipLatency) {
                skipLatency = false;
            } else {
                if (maxLatency < m) maxLatency = m;
                if (minLatency > m) minLatency = m;
            }
            if ((i & 63) == 63 && _abort_requested()) return _abort();
        }
        t = to_ms_since_boot(get_absolute_time()) - t;
        const float s = f_size(&_fil);
        _out("%7.4f, %lu, %lu, %lu\n", s / t, (unsigned long)maxLatency, (unsigned long)minLatency, (unsigned long)(totalLatency / n));
    }
    printf("\nDone\n");

    printf("Save log to file? (y/n): ");
    int c;
    do {
        c = getchar();
    } while (c != 'y' && c != 'Y' && c != 'n' && c != 'N');
    printf("%c\n", c);
    if (c == 'y' || c == 'Y') {
        // the size is added to the name except for 512 bytes, the size of the committed logs
        char filename[48];
        if (BUF_SIZE == BUF_SIZE_OPTIONS[0]) {
            snprintf(filename, sizeof(filename), "benchmark_" PICO_STR "_SDIO.log");
        } else {
            snprintf(filename, sizeof(filename), "benchmark_" PICO_STR "_SDIO_%u.log", (unsigned)BUF_SIZE);
        }
        printf("Saving log to %s...\n", filename);
        FIL log_file;
        fr = f_open(&log_file, filename, FA_WRITE | FA_CREATE_ALWAYS);
        if (fr != FR_OK) {
            printf("Error opening log file: %d\n", (int)fr);
        } else {
            fr = f_write(&log_file, _log, _log_len, &bw);
            if (fr != FR_OK) {
                printf("Error writing to log file: %d\n", (int)fr);
            } else {
                printf("Log saved successfully.\n");
            }
            f_close(&log_file);
        }
    }
    f_close(&_fil);
    f_unmount("");
    return true;
}
