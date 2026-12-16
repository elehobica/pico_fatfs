/*------------------------------------------------------/
/ Copyright (c) 2026, Elehobica
/ Released under the BSD-2-Clause
/ refer to https://opensource.org/licenses/BSD-2-Clause
/------------------------------------------------------*/

#pragma once

// FatFs benchmark in the same way as pico_fatfs benchmark (needs a formatted card), aborted by Ctrl-C
bool fatfs_bench();

// number of write and read passes of fatfs_bench() (1 - 9, default 4)
void fatfs_bench_set_pass_count(int count);
int fatfs_bench_get_pass_count();

// print the DMA / PIO state recorded at the start of the last recovery of the SDIO driver (one line, indented)
void print_recover_state(const char* indent);
