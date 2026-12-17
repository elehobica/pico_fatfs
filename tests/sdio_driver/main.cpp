/*------------------------------------------------------/
/ Copyright (c) 2026, Elehobica
/ Released under the BSD-2-Clause
/ refer to https://opensource.org/licenses/BSD-2-Clause
/------------------------------------------------------*/

// Test of the SDIO driver (sdio/sdio_card.c) for new boards and cards: init, rx timing scan,
// clock change, raw read / write benchmark with latency, FatFs benchmark
// Console: UART0 (GP0 / GP1, 115200 baud) or USB
// WARNING: write test destroys data on the card

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "pico/stdlib.h"

#include "sdio_card.h"
#include "tf_card.h"
#include "fatfs_bench.h"
#include "../common/card_power.h"

// modify below for other boards: PIO, clock limit, CLK, CMD, DAT0 (DAT0 - DAT3 consecutive), High Speed, internal pull-ups
static const sdio_card_config_t SDIO_CONFIG = {pio0, SDIO_CLK_FAST_DEFAULT, 2, 3, 4, true, true};
static constexpr uint PIN_POWER_N = 8;  // gate of P-channel MOSFET for the power of the card (Low: ON, High: OFF)

static constexpr uint32_t BUF_BLOCKS = SDIO_MAX_BLOCKS;
static uint32_t _buf[BUF_BLOCKS * SDIO_BLOCK_SIZE / 4];

static uint32_t _chunk_blocks = BUF_BLOCKS;
static uint32_t _write_mbytes = 64;
static uint32_t _seed = 0;

struct clk_option_t {
    uint16_t div_int;
    uint8_t div_frac;
};
static constexpr clk_option_t CLK_OPTIONS[] = {{1, 128}, {2, 0}, {2, 128}, {3, 0}, {4, 0}, {6, 0}, {10, 0}};
static constexpr int NUM_CLK_OPTIONS = sizeof(CLK_OPTIONS) / sizeof(CLK_OPTIONS[0]);

// index of the option of the current SD clock (-1 if none), so that c steps to the next lower clock
static int _clk_idx_of_current()
{
    const uint64_t sys = clock_get_hz(clk_sys);
    for (int i = 0; i < NUM_CLK_OPTIONS; i++) {
        const uint64_t hz = sys * 256 / (2 * ((uint64_t)CLK_OPTIONS[i].div_int * 256 + CLK_OPTIONS[i].div_frac));
        if (hz == sdio_get_clock_hz()) return i;
    }
    return -1;
}

static constexpr uint32_t HIST_MS[] = {1, 2, 5, 10, 20, 50, 100, 200};
static constexpr int NUM_HIST = sizeof(HIST_MS) / sizeof(HIST_MS[0]) + 1;

static bool _ready = false;
static bool _hs_enabled = SDIO_CONFIG.high_speed;

static inline uint32_t _pattern(uint32_t lba, uint32_t i)
{
    return (lba * 0x9e3779b1u) ^ (i * 0x85ebca77u) ^ _seed;
}

static void _fill(uint32_t* buf, uint32_t lba, uint32_t blocks)
{
    for (uint32_t b = 0; b < blocks; b++) {
        for (uint32_t i = 0; i < SDIO_BLOCK_SIZE / 4; i++) {
            buf[b * (SDIO_BLOCK_SIZE / 4) + i] = _pattern(lba + b, i);
        }
    }
}

struct stat_t {
    uint64_t sum;
    uint32_t max;
    uint32_t min;
    uint32_t count;
    uint32_t hist[NUM_HIST];
    void reset() { memset(this, 0, sizeof(*this)); min = UINT32_MAX; }
    void add(uint32_t us)
    {
        sum += us;
        count++;
        if (us > max) max = us;
        if (us < min) min = us;
        int k = 0;
        while (k < NUM_HIST - 1 && us >= HIST_MS[k] * 1000) k++;
        hist[k]++;
    }
    void print(const char* name) const
    {
        if (count == 0) return;
        printf("  %s: min %lu us, avg %lu us, max %lu us\n", name, (unsigned long)min, (unsigned long)(sum / count), (unsigned long)max);
    }
    void print_hist() const
    {
        printf("  histogram:");
        for (int k = 0; k < NUM_HIST; k++) {
            if (k < NUM_HIST - 1) {
                printf(" <%lums:%lu", (unsigned long)HIST_MS[k], (unsigned long)hist[k]);
            } else {
                printf(" >=%lums:%lu", (unsigned long)HIST_MS[k - 1], (unsigned long)hist[k]);
            }
        }
        printf("\n");
    }
};

static void _print_clock()
{
    unsigned delay;
    bool bypass;
    sdio_get_rx_timing(&delay, &bypass);
    printf("SD clock %lu Hz (%s), rx timing: delay %u, bypass %d\n", (unsigned long)sdio_get_clock_hz(),
           sdio_is_high_speed() ? "High Speed" : "Default Speed", delay, bypass);
}

// pad of the CLK pin, read from the pad register (the driver leaves it at the default of the SDK)
static void _print_clk_pad()
{
    static constexpr uint MA[] = {2, 4, 8, 12};
    const uint pin = SDIO_CONFIG.pin_clk;
    printf("CLK pad (GP%u): drive %u mA, slew %s\n", pin, MA[gpio_get_drive_strength(pin)],
           gpio_get_slew_rate(pin) == GPIO_SLEW_RATE_FAST ? "fast" : "slow");
}

// calibrate rx timing at the current clock and show passed settings (index = delay * 2 + bypass)
static void _calibrate()
{
    uint64_t t0 = time_us_64();
    int rc = sdio_calibrate_rx_timing(_buf, 8);
    uint64_t t1 = time_us_64();
    const uint8_t pass = sdio_get_rx_calib_pass();
    printf("rx timing calibration: %s (%lu ms), passed:", sdio_result_str(rc), (unsigned long)((t1 - t0) / 1000));
    for (unsigned i = 0; i < SDIO_RX_TIMING_NUM; i++) {
        if ((pass >> i) & 1u) printf(" (delay %u, bypass %u)", i >> 1, i & 1u);
    }
    printf("%s\n", pass ? "" : " none");
}

// sequence of sdio_calibrate_rx_timing() without its state check per setting (default setting first, then
// each setting 4 x LBA 0 and the first partition by 8 blocks, stop at the first failure), with the result and
// time of each read, to reproduce failures caused by an earlier failure.
// The results are printed after the sequence, so that the reads follow each other as in the calibration
// (printing in between would give the card time between a failed read and the next one)
static void _calibrate_trace()
{
    struct entry_t {
        int setting;  // -1: default (delay 1, bypass 0) for the partition table, else delay * 2 + bypass
        uint32_t lba, blocks, us;
        int rc;
        bool recovered;
        sdio_recover_info_t ri;
    };
    static entry_t log[1 + SDIO_RX_TIMING_NUM * 4 * 2];
    int n = 0;
    unsigned delay0;
    bool bypass0;
    sdio_get_rx_timing(&delay0, &bypass0);
    auto read = [&](int setting, uint32_t lba, uint32_t blocks) {
        const uint32_t rec = sdio_get_recover_info()->count;
        const uint64_t t0 = time_us_64();
        const int rc = sdio_read_blocks(_buf, lba, blocks);
        entry_t& e = log[n++];
        e = {setting, lba, blocks, (uint32_t)(time_us_64() - t0), rc, sdio_get_recover_info()->count != rec, *sdio_get_recover_info()};
        return rc;
    };
    sdio_set_rx_timing(1, false);  // default of the driver (delay 1, bypass 0)
    uint32_t lbas[2] = {0, 0};
    uint32_t num_lbas = 1;
    if (read(-1, 0, 1) == SDIO_OK) {
        const uint8_t* b = (const uint8_t*)_buf;
        const uint32_t start = (uint32_t)b[454] | ((uint32_t)b[455] << 8) | ((uint32_t)b[456] << 16) | ((uint32_t)b[457] << 24);
        if (b[510] == 0x55 && b[511] == 0xaa && b[450] != 0 && start != 0) lbas[num_lbas++] = start;
    }
    for (int i = 0; i < SDIO_RX_TIMING_NUM; i++) {
        sdio_set_rx_timing((unsigned)i >> 1, (i & 1) != 0);
        bool ok = true;
        for (uint32_t r = 0; ok && r < 4; r++) {
            for (uint32_t k = 0; ok && k < num_lbas; k++) {
                ok = (read(i, lbas[k], 8) == SDIO_OK);
            }
        }
    }
    sdio_set_rx_timing(delay0, bypass0);

    printf("rx timing calibration trace at %lu Hz (reads back to back, printed afterwards)\n", (unsigned long)sdio_get_clock_hz());
    int recoveries = 0;
    for (int j = 0; j < n; j++) {
        const entry_t& e = log[j];
        if (e.setting < 0) {
            printf("  default (delay 1, bypass 0)");
        } else {
            printf("  delay %d, bypass %d", e.setting >> 1, e.setting & 1);
        }
        printf(": read %lu block(s) at LBA 0x%lx: %s (%lu us)", (unsigned long)e.blocks, (unsigned long)e.lba, sdio_result_str(e.rc),
               (unsigned long)e.us);
        if (e.recovered) {
            recoveries++;
            printf(", recover: CMD%u resp %08lx, CMD13 %s state %lu, CMD12 %s", e.ri.failed_cmd, (unsigned long)e.ri.failed_r1,
                   sdio_result_str(e.ri.status_result), (unsigned long)((e.ri.status >> 9) & 0xf), e.ri.cmd12_sent ? "sent" : "not sent");
        }
        printf("\n");
    }
    printf("recoveries: %d, restored: ", recoveries);
}

static void _print_info()
{
    const sdio_card_info_t* info = sdio_get_card_info();
    const uint32_t* cid = info->cid;
    char pnm[6] = {(char)(cid[0] & 0xff), (char)(cid[1] >> 24), (char)((cid[1] >> 16) & 0xff), (char)((cid[1] >> 8) & 0xff), (char)(cid[1] & 0xff), 0};
    char oid[3] = {(char)((cid[0] >> 16) & 0xff), (char)((cid[0] >> 8) & 0xff), 0};
    printf("Card: %s%s, %lu sectors (%lu MB), OCR %08lx, RCA %04x\n", info->v2 ? "v2 " : "v1 ", info->high_capacity ? "SDHC/SDXC" : "SDSC",
           (unsigned long)info->sector_count, (unsigned long)(info->sector_count / 2048), (unsigned long)info->ocr, info->rca);
    printf("CID: MID %02lx, OID %s, PNM %s, CID %08lx %08lx %08lx %08lx\n", (unsigned long)(cid[0] >> 24), oid, pnm,
           (unsigned long)cid[0], (unsigned long)cid[1], (unsigned long)cid[2], (unsigned long)cid[3]);
    printf("CSD: %08lx %08lx %08lx %08lx\n", (unsigned long)info->csd[0], (unsigned long)info->csd[1], (unsigned long)info->csd[2],
           (unsigned long)info->csd[3]);
}

static void _init()
{
    uint64_t t0 = time_us_64();
    int rc = sdio_init();
    uint64_t t1 = time_us_64();
    printf("sdio_init: %s (%lu ms)\n", sdio_result_str(rc), (unsigned long)((t1 - t0) / 1000));
    _ready = (rc == SDIO_OK);
    if (!_ready) {
        printf("last command: CMD%u\n", sdio_get_last_cmd());
    }
    if (_ready) {
        _print_info();
        _calibrate();
        _print_clock();
        _print_clk_pad();
    }
}

static void _dump_sector0()
{
    int rc = sdio_read_blocks(_buf, 0, 1);
    printf("read LBA 0: %s\n", sdio_result_str(rc));
    if (rc) return;
    const uint8_t* b = (const uint8_t*)_buf;
    for (int ofs = 0x1b0; ofs < 0x200; ofs += 16) {
        printf("%03x:", ofs);
        for (int j = 0; j < 16; j++) printf(" %02x", b[ofs + j]);
        printf("\n");
    }
}

static void _scan_rx_timing(uint32_t lba = 0, uint32_t blocks = 8)
{
    unsigned delay0;
    bool bypass0;
    sdio_get_rx_timing(&delay0, &bypass0);
    printf("rx timing scan (20 x read %lu blocks at LBA %lu (0x%lx) + CMD13 for each)\n", (unsigned long)blocks, (unsigned long)lba,
           (unsigned long)lba);
    for (int bypass = 0; bypass <= 1; bypass++) {
        for (unsigned delay = 0; delay <= 1; delay++) {
            sdio_set_rx_timing(delay, bypass);
            int ok = 0, crc = 0, other = 0;
            for (int t = 0; t < 20; t++) {
                uint32_t st;
                int rc = sdio_read_blocks(_buf, lba, blocks);
                if (rc == SDIO_OK) rc = sdio_get_card_status(&st);
                if (rc == SDIO_OK) ok++;
                else if (rc == SDIO_ERR_CRC) crc++;
                else other++;
            }
            printf("  delay %u, bypass %d: ok %d, crc error %d, other error %d\n", delay, bypass, ok, crc, other);
        }
    }
    sdio_set_rx_timing(delay0, bypass0);
    printf("restored: ");
    _print_clock();
}

// read a block given by LBA in hex: dump its first bytes, then scan rx timing with 1 block (CMD17) and 8 blocks (CMD18)
// reference block of the l key: the first successful read of the LBA (e.g. at a lower or proven clock)
static uint8_t _ref[SDIO_BLOCK_SIZE] __attribute__((aligned(4)));
static uint32_t _ref_lba = 0;
static bool _ref_valid = false;
static uint8_t _prev_fail[SDIO_BLOCK_SIZE];
static bool _prev_fail_valid = false;

// nibble n of a block in order of transmission (high nibble of each byte first, bit 3 on DAT3)
static inline uint8_t _nibble(const uint8_t* blk, int n)
{
    return (n & 1) ? (blk[n / 2] & 0xf) : (blk[n / 2] >> 4);
}

// read the block repeatedly with the current settings and show how the data differs from the reference,
// to tell a deterministic corruption (same bits every time, shift of the stream) from a random one
static void _compare_with_ref(uint32_t lba)
{
    constexpr int REPEAT = 8;
    constexpr int NIBBLES = SDIO_BLOCK_SIZE * 2;
    const uint8_t* got = (const uint8_t*)_buf;
    _prev_fail_valid = false;
    printf("compare with reference (%d x read 1 block at LBA 0x%lx)\n", REPEAT, (unsigned long)lba);
    for (int r = 0; r < REPEAT; r++) {
        memset(_buf, 0x55, SDIO_BLOCK_SIZE);  // not to mistake stale data for received data
        SDIO_CONFIG.pio->fdebug = 0xffffffffu;  // clear stall / overflow flags (write 1 to clear)
        int rc = sdio_read_blocks(_buf, lba, 1);
        const uint32_t fdebug = SDIO_CONFIG.pio->fdebug;
        int diff_nibbles = 0;
        int first = -1, last = -1;
        int line_bits[4] = {0, 0, 0, 0};
        int to1 = 0, to0 = 0;  // bits received as 1 instead of 0, and as 0 instead of 1
        for (int n = 0; n < NIBBLES; n++) {
            const uint8_t x = _nibble(got, n) ^ _nibble(_ref, n);
            if (!x) continue;
            diff_nibbles++;
            if (first < 0) first = n;
            last = n;
            for (int l = 0; l < 4; l++) {
                if (!(x & (1u << l))) continue;
                line_bits[l]++;
                if (_nibble(got, n) & (1u << l)) to1++; else to0++;
            }
        }
        // RXSTALL of the DAT SM: autopush blocked by a full RX FIFO, which delays the sampling by a clock
        printf("  #%d %s: FDEBUG rxstall %lx rxunder %lx txover %lx txstall %lx, ", r, sdio_result_str(rc),
               (unsigned long)((fdebug >> PIO_FDEBUG_RXSTALL_LSB) & 0xfu), (unsigned long)((fdebug >> PIO_FDEBUG_RXUNDER_LSB) & 0xfu),
               (unsigned long)((fdebug >> PIO_FDEBUG_TXOVER_LSB) & 0xfu), (unsigned long)((fdebug >> PIO_FDEBUG_TXSTALL_LSB) & 0xfu));
        if (diff_nibbles == 0) {
            printf("data same as reference%s\n", rc ? " (error in CRC or after data)" : "");
            continue;
        }
        printf("%d nibbles differ (clock %d - %d of 1024), bits by DAT0-3 %d %d %d %d, 0->1 %d, 1->0 %d", diff_nibbles, first, last,
               line_bits[0], line_bits[1], line_bits[2], line_bits[3], to1, to0);
        // stream shifted by k nibbles from the first difference on?
        for (int k = -3; k <= 3; k++) {
            if (k == 0) continue;
            int mismatch = 0;
            for (int n = first; n < NIBBLES; n++) {
                const int m = n - k;
                if (m < 0 || m >= NIBBLES) continue;
                if (_nibble(got, n) != _nibble(_ref, m)) mismatch++;
            }
            if (mismatch == 0) printf(", shifted by %+d clocks from clock %d", k, first);
        }
        if (_prev_fail_valid) printf(", %s previous failure", memcmp(_prev_fail, got, SDIO_BLOCK_SIZE) ? "differs from" : "same as");
        printf("\n");
        memcpy(_prev_fail, got, SDIO_BLOCK_SIZE);
        _prev_fail_valid = true;
        // received and reference bytes around the first difference
        const int ofs0 = ((first / 2) & ~0xf) >= 16 ? ((first / 2) & ~0xf) - 16 : 0;
        for (int ofs = ofs0; ofs < ofs0 + 48 && ofs < SDIO_BLOCK_SIZE; ofs += 16) {
            printf("    %03x got:", ofs);
            for (int j = 0; j < 16; j++) printf(" %02x", got[ofs + j]);
            printf("\n    %03x ref:", ofs);
            for (int j = 0; j < 16; j++) printf(" %02x", _ref[ofs + j]);
            printf("\n");
        }
    }
}

static void _read_lba()
{
    printf("LBA in hex (BS to correct, Enter to end): ");
    uint32_t lba = 0;
    int digits = 0;
    while (true) {
        int c = getchar_timeout_us(100 * 1000);
        if (c == PICO_ERROR_TIMEOUT) continue;
        if (c == '\r' || c == '\n') break;
        if (c == '\b' || c == 0x7f) {  // BS or DEL: remove the last digit
            if (digits > 0) {
                printf("\b \b");
                lba >>= 4;
                digits--;
            }
            continue;
        }
        int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (v < 0 || digits >= 8) continue;
        putchar(c);
        lba = (lba << 4) | (uint32_t)v;
        digits++;
    }
    printf("\n");
    if (digits == 0) return;
    int rc = sdio_read_blocks(_buf, lba, 1);
    printf("read LBA 0x%lx: %s\n", (unsigned long)lba, sdio_result_str(rc));
    const uint8_t* b = (const uint8_t*)_buf;
    for (int ofs = 0; ofs < 64; ofs += 16) {
        printf("%03x:", ofs);
        for (int j = 0; j < 16; j++) printf(" %02x", b[ofs + j]);
        printf("\n");
    }
    if (rc == SDIO_OK && !(_ref_valid && _ref_lba == lba)) {
        memcpy(_ref, _buf, SDIO_BLOCK_SIZE);
        _ref_lba = lba;
        _ref_valid = true;
        printf("stored as reference of LBA 0x%lx\n", (unsigned long)lba);
    }
    if (_ref_valid && _ref_lba == lba) _compare_with_ref(lba);
    _scan_rx_timing(lba, 1);
    _scan_rx_timing(lba, 8);
}

static void _print_recover_info()
{
    const sdio_recover_info_t* ri = sdio_get_recover_info();
    printf("    recover #%lu: CMD%u resp %08lx, CMD13 %s status %08lx (state %lu), CMD12 %s\n", (unsigned long)ri->count,
           ri->failed_cmd, (unsigned long)ri->failed_r1, sdio_result_str(ri->status_result), (unsigned long)ri->status,
           (unsigned long)((ri->status >> 9) & 0xf), ri->cmd12_sent ? "sent" : "not sent");
}

static void _read_bench()
{
    const uint32_t total_blocks = 16 * 2048;  // 16 MB
    stat_t lat;
    lat.reset();
    int errors = 0;
    uint64_t t_start = time_us_64();
    for (uint32_t lba = 0; lba < total_blocks; lba += _chunk_blocks) {
        uint64_t t0 = time_us_64();
        int rc = sdio_read_blocks(_buf, lba, _chunk_blocks);
        lat.add((uint32_t)(time_us_64() - t0));
        if (rc) {
            if (errors < 5) {
                printf("  read error at LBA %lu: %s\n", (unsigned long)lba, sdio_result_str(rc));
                _print_recover_info();
            }
            errors++;
        }
    }
    uint64_t elapsed = time_us_64() - t_start;
    printf("read 16 MB from LBA 0 (%lu blocks / command): %lu KB/s, errors %d\n", (unsigned long)_chunk_blocks,
           (unsigned long)(16ull * 1024 * 1000000 / elapsed), errors);
    lat.print("latency / command");
}

static void _print_write_error_info()
{
    uint32_t received, count;
    const uint32_t* st = sdio_get_write_error_info(&received, &count);
    printf("    status words %lu / %lu:", (unsigned long)received, (unsigned long)(count + 1));
    for (uint32_t i = 0; i < received && i < 8; i++) printf(" %08lx", (unsigned long)st[i]);
    printf("\n");
    uint32_t cs;
    int rc = sdio_get_card_status(&cs);
    printf("    CMD13: %s, status %08lx (state %lu)\n", sdio_result_str(rc), (unsigned long)cs, (unsigned long)((cs >> 9) & 0xf));
}

static void _write_bench()
{
    const sdio_card_info_t* info = sdio_get_card_info();
    const uint32_t total_blocks = _write_mbytes * 2048;
    const uint32_t lba_start = (info->sector_count / 2) & ~0x1fffu;  // middle of card, 4 MB aligned
    printf("Write test DESTROYS data in LBA %lu - %lu (%lu MB). Press 'y' to continue: ", (unsigned long)lba_start,
           (unsigned long)(lba_start + total_blocks - 1), (unsigned long)_write_mbytes);
    int c = getchar_timeout_us(30 * 1000 * 1000);
    printf("%c\n", c > 0 ? c : ' ');
    if (c != 'y') {
        printf("cancelled\n");
        return;
    }
    _seed = (uint32_t)time_us_64();

    stat_t lat;
    lat.reset();
    int errors = 0;
    uint32_t worst_lba = 0;
    uint64_t elapsed = 0;  // time of the writes only (filling the buffer excluded)
    for (uint32_t lba = lba_start; lba < lba_start + total_blocks; lba += _chunk_blocks) {
        _fill(_buf, lba, _chunk_blocks);
        uint64_t t0 = time_us_64();
        int rc = sdio_write_blocks(_buf, lba, _chunk_blocks);
        const uint32_t t = (uint32_t)(time_us_64() - t0);
        elapsed += t;
        if (t > lat.max) worst_lba = lba;
        lat.add(t);
        if (rc) {
            if (errors < 5) {
                printf("  write error at LBA %lu: %s (last CMD%u)\n", (unsigned long)lba, sdio_result_str(rc), sdio_get_last_cmd());
                _print_write_error_info();
                _print_recover_info();
            }
            errors++;
            if (errors >= 20) break;
        }
    }
    printf("write %lu MB (%lu blocks / command): %lu KB/s, errors %d\n", (unsigned long)_write_mbytes, (unsigned long)_chunk_blocks,
           (unsigned long)((uint64_t)_write_mbytes * 1024 * 1000000 / elapsed), errors);
    lat.print("latency / command");
    printf("  worst latency at LBA %lu\n", (unsigned long)worst_lba);
    lat.print_hist();

    // verify
    int mismatch = 0, rerr = 0;
    const uint64_t t_start = time_us_64();
    for (uint32_t lba = lba_start; lba < lba_start + total_blocks; lba += _chunk_blocks) {
        int rc = sdio_read_blocks(_buf, lba, _chunk_blocks);
        if (rc) {
            if (rerr < 5) {
                printf("  read error at LBA %lu: %s\n", (unsigned long)lba, sdio_result_str(rc));
                _print_recover_info();
            }
            rerr++;
            continue;
        }
        for (uint32_t b = 0; b < _chunk_blocks; b++) {
            for (uint32_t i = 0; i < SDIO_BLOCK_SIZE / 4; i++) {
                if (_buf[b * (SDIO_BLOCK_SIZE / 4) + i] != _pattern(lba + b, i)) {
                    if (mismatch < 5) {
                        printf("  mismatch at LBA %lu word %lu: %08lx (exp %08lx)\n", (unsigned long)(lba + b), (unsigned long)i,
                               (unsigned long)_buf[b * (SDIO_BLOCK_SIZE / 4) + i], (unsigned long)_pattern(lba + b, i));
                    }
                    mismatch++;
                    break;
                }
            }
        }
    }
    elapsed = time_us_64() - t_start;
    printf("verify: %lu KB/s, mismatched blocks %d, read errors %d -> %s\n",
           (unsigned long)((uint64_t)_write_mbytes * 1024 * 1000000 / elapsed), mismatch, rerr,
           (mismatch == 0 && rerr == 0 && errors == 0) ? "PASS" : "FAIL");
}

static void _print_errors()
{
    const sdio_error_count_t* e = sdio_get_error_count();
    printf("errors: cmd timeout %lu, cmd crc %lu, read crc %lu, write crc status %lu, data timeout %lu\n",
           (unsigned long)e->cmd_timeout, (unsigned long)e->cmd_crc_error, (unsigned long)e->read_crc_error,
           (unsigned long)e->write_crc_status_error, (unsigned long)e->data_timeout);
    if (_ready) {
        uint32_t st;
        int rc = sdio_get_card_status(&st);
        printf("CMD13: %s, status %08lx (state %lu)\n", sdio_result_str(rc), (unsigned long)st, (unsigned long)((st >> 9) & 0xf));
    }
}

// levels of SD pins and pins wired through resistors (input is readable whatever the function is)
static void _print_pins()
{
    const uint d = SDIO_CONFIG.pin_dat0;
    const uint PINS[] = {SDIO_CONFIG.pin_clk, SDIO_CONFIG.pin_cmd, d, d + 1, d + 2, d + 3};
    static constexpr const char* NAMES[] = {"CLK", "CMD", "DAT0", "DAT1", "DAT2", "DAT3"};
    for (size_t i = 0; i < sizeof(PINS) / sizeof(PINS[0]); i++) {
        const uint pin = PINS[i];
        printf(" GP%-2u %-6s: %d (func %d, pull %s)\n", pin, NAMES[i], gpio_get(pin) ? 1 : 0, (int)gpio_get_function(pin),
               gpio_is_pulled_up(pin) ? "up" : gpio_is_pulled_down(pin) ? "down" : "none");
    }
}

static void _help()
{
    printf("\n=== SDIO driver test ===\n");
    printf("sys clock %lu Hz, pins CLK %u, CMD %u, DAT0-3 %u-%u (PIO%u)\n", (unsigned long)clock_get_hz(clk_sys), SDIO_CONFIG.pin_clk,
           SDIO_CONFIG.pin_cmd, SDIO_CONFIG.pin_dat0, SDIO_CONFIG.pin_dat0 + 3, (unsigned)PIO_NUM(SDIO_CONFIG.pio));
    printf("chunk %lu blocks, write size %lu MB\n", (unsigned long)_chunk_blocks, (unsigned long)_write_mbytes);
    printf(" i: init card\n");
    printf(" H: toggle High Speed at next init (now %s)\n", _hs_enabled ? "on" : "off");
    printf(" d: dump end of LBA 0 (partition table)\n");
    printf(" s: scan rx timing\n");
    printf(" l: read LBA given in hex (1st OK read is the reference), compare 8 reads with it, then scan rx timing by 1 and 8 blocks\n");
    printf(" a: calibrate rx timing (also done by i and c)\n");
    printf(" A: trace of the calibration sequence (result and time of each read, settings not changed)\n");
    printf(" 0-1: rx delay (keep bypass), b: toggle input sync bypass\n");
    printf(" c: next clock divider (1.5 / 2 exceed 25 MHz: High Speed only)\n");
    printf(" g: next drive strength of CLK pin (2 / 4 / 8 / 12 mA), v: toggle slew rate of CLK pin (slow / fast)\n");
    printf(" k: next chunk size (1 / 8 / 16 / 32 / 64 blocks)\n");
    printf(" m: next write size (16 / 64 / 256 / 1024 MB)\n");
    printf(" r: read benchmark (16 MB from LBA 0)\n");
    printf(" w: write benchmark + verify (DESTRUCTIVE, middle of card)\n");
    printf(" f: FatFs benchmark (same as pico_fatfs, creates bench.dat on formatted card, Ctrl-C to abort)\n");
    printf(" n1 - n9: number of write and read passes of f (now %d)\n", fatfs_bench_get_pass_count());
    printf(" F: toggle fallback to Default Speed at f_mount() of f when High Speed fails (now %s)\n",
           pico_fatfs_get_sdio_fallback_enabled() ? "allowed" : "not allowed");
    printf(" u: next size of each read/write of f (512 / 4096 / 32768 bytes, now %u)\n", (unsigned)fatfs_bench_get_buf_size());
    printf(" e: error counters and card status\n");
    printf(" p: pin levels (without card init)\n");
    printf(" h: help\n");
}

int main()
{
    stdio_init_all();
    // power cycle of the card, then keep it on
    CardPower power(PIN_POWER_N, SDIO_CONFIG.pin_clk,
                    (1ull << SDIO_CONFIG.pin_clk) | (1ull << SDIO_CONFIG.pin_cmd) | (0xfull << SDIO_CONFIG.pin_dat0));
    power.off();
    power.on();
    if (!sdio_set_config(&SDIO_CONFIG)) {
        while (true) {
            printf("invalid SDIO_CONFIG\n");
            sleep_ms(1000);
        }
    }
    pico_fatfs_set_interface(PICO_FATFS_IF_SDIO);  // for FatFs benchmark
    pico_fatfs_set_sdio_fallback_enabled(false);   // the FatFs benchmark runs at the intended clock or fails (F to allow)
    sleep_ms(1000);
    _help();

    int clk_idx = -1;  // option of the current clock (set by i)
    while (true) {
        int c = getchar_timeout_us(100 * 1000);
        if (c == PICO_ERROR_TIMEOUT) continue;
        if (c != 'i' && c != 'H' && c != 'h' && c != 'p' && c != 'n' && c != 'u' && c != 'F' && !_ready && c != '\r' && c != '\n') {
            printf("card not initialized ('i')\n");
            continue;
        }
        switch (c) {
            case 'i': _init(); clk_idx = _clk_idx_of_current(); break;
            case 'H':
                _hs_enabled = !_hs_enabled;
                sdio_set_high_speed_enabled(_hs_enabled);
                printf("High Speed at next init: %s\n", _hs_enabled ? "on" : "off");
                break;
            case 'd': _dump_sector0(); break;
            case 's': _scan_rx_timing(); break;
            case 'l': _read_lba(); break;
            case 'a': _calibrate(); _print_clock(); break;
            case 'A': _calibrate_trace(); _print_clock(); break;
            case '0': case '1': {
                bool bypass;
                sdio_get_rx_timing(nullptr, &bypass);
                sdio_set_rx_timing((unsigned)(c - '0'), bypass);
                _print_clock();
                break;
            }
            case 'b': {
                unsigned delay;
                bool bypass;
                sdio_get_rx_timing(&delay, &bypass);
                sdio_set_rx_timing(delay, !bypass);
                _print_clock();
                break;
            }
            case 'c':
                clk_idx = (clk_idx + 1) % NUM_CLK_OPTIONS;
                sdio_set_clock_divider(CLK_OPTIONS[clk_idx].div_int, CLK_OPTIONS[clk_idx].div_frac);
                _calibrate();
                _print_clock();
                break;
            case 'g': {
                const uint pin = SDIO_CONFIG.pin_clk;
                gpio_set_drive_strength(pin, (gpio_drive_strength)(((uint)gpio_get_drive_strength(pin) + 1) % 4));
                _print_clk_pad();
                break;
            }
            case 'v': {
                const uint pin = SDIO_CONFIG.pin_clk;
                gpio_set_slew_rate(pin, gpio_get_slew_rate(pin) == GPIO_SLEW_RATE_FAST ? GPIO_SLEW_RATE_SLOW : GPIO_SLEW_RATE_FAST);
                _print_clk_pad();
                break;
            }
            case 'k':
                _chunk_blocks = (_chunk_blocks >= BUF_BLOCKS) ? 1 : (_chunk_blocks == 1) ? 8 : _chunk_blocks * 2;
                printf("chunk %lu blocks\n", (unsigned long)_chunk_blocks);
                break;
            case 'm':
                _write_mbytes = (_write_mbytes >= 1024) ? 16 : _write_mbytes * 4;
                printf("write size %lu MB\n", (unsigned long)_write_mbytes);
                break;
            case 'r': _read_bench(); break;
            case 'w': _write_bench(); break;
            case 'f': fatfs_bench(); break;
            case 'n': {
                int d;
                while ((d = getchar_timeout_us(100 * 1000)) == PICO_ERROR_TIMEOUT) {}
                fatfs_bench_set_pass_count(d - '0');
                printf("passes of f: %d\n", fatfs_bench_get_pass_count());
                break;
            }
            case 'F':
                pico_fatfs_set_sdio_fallback_enabled(!pico_fatfs_get_sdio_fallback_enabled());
                printf("fallback to Default Speed at f: %s\n", pico_fatfs_get_sdio_fallback_enabled() ? "allowed" : "not allowed");
                break;
            case 'u':
                fatfs_bench_next_buf_size();
                printf("size of each read/write of f: %u bytes\n", (unsigned)fatfs_bench_get_buf_size());
                break;
            case 'e': _print_errors(); break;
            case 'p': _print_pins(); break;
            case 'h': _help(); break;
            default: break;
        }
    }
    return 0;
}
