/*------------------------------------------------------/
/ Copyright (c) 2026, Elehobica
/ Released under the BSD-2-Clause
/ refer to https://opensource.org/licenses/BSD-2-Clause
/------------------------------------------------------*/

#pragma once

#include <cstddef>

// FatFs benchmark in the same way as pico_fatfs benchmark (needs a formatted card), aborted by Ctrl-C
bool fatfs_bench();

// number of write and read passes of fatfs_bench() (1 - 9, default 4)
void fatfs_bench_set_pass_count(int count);
int fatfs_bench_get_pass_count();

// size of each read/write of fatfs_bench(): 512 (default), 4096 or 32768 bytes in turn
void fatfs_bench_next_buf_size();
size_t fatfs_bench_get_buf_size();
