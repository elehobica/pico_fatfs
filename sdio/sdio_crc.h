/*------------------------------------------------------/
/ Copyright (c) 2026, Elehobica
/ Released under the BSD-2-Clause
/ refer to https://opensource.org/licenses/BSD-2-Clause
/------------------------------------------------------*/

// CRC helpers for SD bus mode (no pico-sdk dependency, testable on host)
//  - CRC7 (x^7 + x^3 + 1) for command / response
//  - CRC16 (x^16 + x^12 + x^5 + 1, initial 0) for data, calculated for each DAT line
//    independently in 4-bit bus mode (calculated at once as CRC64, see sdio_crc16_4bit)

#pragma once

#include <stdint.h>

#ifndef SDIO_CRC_RAM_FUNC
#define SDIO_CRC_RAM_FUNC(func) func
#endif

#ifdef __cplusplus
extern "C" {
#endif

static inline uint8_t sdio_crc7(const uint8_t* data, unsigned len)
{
    uint8_t crc = 0;
    for (unsigned i = 0; i < len; i++) {
        for (int b = 7; b >= 0; b--) {
            uint8_t in = (data[i] >> b) & 1u;
            uint8_t top = (crc >> 6) & 1u;
            crc = (uint8_t)((crc << 1) & 0x7fu);
            if (in ^ top) crc ^= 0x09u;
        }
    }
    return crc;
}

// kept for compatibility (no table is needed)
static inline void sdio_crc_init(void)
{
}

// CRC16 of each DAT line for data sent on 4-bit bus (high nibble of each byte first)
//  data: little-endian 32-bit words of the byte stream (byte 0 at bits 7:0 of data[0])
//  out:  16 CRC nibbles in bus order (first nibble at bits 31:28 of out[0]), DAT0 at nibble bit 0
//
//  The 4 CRC16 (G(x) = x^16 + x^12 + x^5 + 1) of the lines, interleaved bit by bit on the bus, are
//  equal to one CRC64 of the whole bit stream (MSB first) by G(x^4) = x^64 + x^48 + x^20 + 1, whose
//  64-bit remainder is the 4 CRC16 already interleaved in bus order. With the sparse polynomial,
//  32 bits are processed at once by a few shifts and XORs:
//    T = S_hi ^ D (D: 32 bits in bus order)
//    S' = (T x^64 + S_lo x^32) mod P, T x^64 = T (x^48 + x^20 + 1) and (T >> 16) x^64 reduced again:
//    U = T ^ (T >> 16), S'_hi = S_lo ^ (U << 16) ^ (U >> 12), S'_lo = U ^ (U << 20)
static void SDIO_CRC_RAM_FUNC(sdio_crc16_4bit)(const uint32_t* data, unsigned nwords, uint32_t out[2])
{
    uint32_t hi = 0, lo = 0;
    for (unsigned i = 0; i < nwords; i++) {
        const uint32_t t = hi ^ __builtin_bswap32(data[i]);
        const uint32_t u = t ^ (t >> 16);
        hi = lo ^ (u << 16) ^ (u >> 12);
        lo = u ^ (u << 20);
    }
    out[0] = hi;
    out[1] = lo;
}

#ifdef __cplusplus
}
#endif
