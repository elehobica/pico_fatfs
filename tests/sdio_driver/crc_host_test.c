/*------------------------------------------------------/
/ Copyright (c) 2026, Elehobica
/ Released under the BSD-2-Clause
/ refer to https://opensource.org/licenses/BSD-2-Clause
/------------------------------------------------------*/

// Host test of sdio_crc.h
//   gcc -O2 -Wall -I../../sdio crc_host_test.c -o crc_host_test && ./crc_host_test

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sdio_crc.h"

// bit serial CRC16 (x^16 + x^12 + x^5 + 1, initial 0)
static uint16_t ref_crc16_bits(const uint8_t* bits, unsigned n)
{
    uint16_t crc = 0;
    for (unsigned i = 0; i < n; i++) {
        unsigned fb = ((crc >> 15) & 1u) ^ bits[i];
        crc = (uint16_t)(crc << 1);
        if (fb) crc ^= 0x1021u;
    }
    return crc;
}

// reference: split byte stream into 4 DAT lines (high nibble first) and calculate each line
static void ref_crc16_4bit(const uint8_t* data, unsigned len, uint32_t out[2])
{
    static uint8_t bits[4][4096];
    unsigned n = 0;
    for (unsigned i = 0; i < len; i++) {
        for (int k = 0; k < 4; k++) {
            bits[k][n] = (data[i] >> (4 + k)) & 1u;
            bits[k][n + 1] = (data[i] >> k) & 1u;
        }
        n += 2;
    }
    uint16_t crc[4];
    for (int k = 0; k < 4; k++) crc[k] = ref_crc16_bits(bits[k], n);
    uint64_t v = 0;
    for (int j = 0; j < 16; j++) {
        unsigned nib = 0;
        for (int k = 0; k < 4; k++) nib |= ((crc[k] >> (15 - j)) & 1u) << k;
        v = (v << 4) | nib;
    }
    out[0] = (uint32_t)(v >> 32);
    out[1] = (uint32_t)v;
}

int main(void)
{
    int fail = 0;
    sdio_crc_init();

    // CRC7: well-known command bytes
    const uint8_t cmd0[5] = {0x40, 0, 0, 0, 0};
    const uint8_t cmd8[5] = {0x48, 0, 0, 0x01, 0xaa};
    const uint8_t cmd17[5] = {0x51, 0, 0, 0, 0};
    uint8_t c0 = (uint8_t)((sdio_crc7(cmd0, 5) << 1) | 1);
    uint8_t c8 = (uint8_t)((sdio_crc7(cmd8, 5) << 1) | 1);
    uint8_t c17 = (uint8_t)((sdio_crc7(cmd17, 5) << 1) | 1);
    printf("CRC7 CMD0 %02x (exp 95), CMD8 %02x (exp 87), CMD17 %02x (exp 55)\n", c0, c8, c17);
    if (c0 != 0x95 || c8 != 0x87 || c17 != 0x55) fail++;

    // CRC16 of 512 bytes of 0xff on 1-bit bus is 0x7fa1 (example in SD spec)
    static uint8_t ones[4096];
    memset(ones, 1, sizeof(ones));
    uint16_t c = ref_crc16_bits(ones, 4096);
    printf("CRC16 1-bit 512 x 0xff %04x (exp 7fa1)\n", c);
    if (c != 0x7fa1) fail++;

    // 4-bit CRC16 against reference with random data
    static uint32_t buf[128];
    srand(1);
    for (int t = 0; t < 1000; t++) {
        for (int i = 0; i < 128; i++) {
            buf[i] = ((uint32_t)rand() << 16) ^ (uint32_t)rand();
        }
        if (t == 0) memset(buf, 0xff, sizeof(buf));
        if (t == 1) memset(buf, 0x00, sizeof(buf));
        uint32_t a[2], r[2];
        sdio_crc16_4bit(buf, 128, a);
        ref_crc16_4bit((const uint8_t*)buf, 512, r);
        if (t < 2) printf("CRC16 4-bit %s: %08x %08x\n", t == 0 ? "0xff" : "0x00", a[0], a[1]);
        if (a[0] != r[0] || a[1] != r[1]) {
            printf("mismatch t=%d: %08x %08x != %08x %08x\n", t, a[0], a[1], r[0], r[1]);
            fail++;
            break;
        }
    }
    printf("%s\n", fail ? "FAIL" : "PASS");
    return fail ? 1 : 0;
}
