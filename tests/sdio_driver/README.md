## SDIO driver test
Test of the SDIO driver ([sdio/](../../sdio/)) to examine new boards and cards.

* Pin assignment is the same as SDIO of [test_default](../test_default/README.md). For other boards, modify `SDIO_CONFIG` in `main.cpp`
* Console is UART0 (GP0 / GP1, 115200 baud) or USB serial
* The power of the card is cycled once at startup by the [power switch](../test_default/README.md#card-power-switch). Without it, turn off the power of the board before the test if the card has been accessed by SPI

| Key | Function |
----|----
| `i` | initialize the card, show card information and clock (needed first) |
| `H` | toggle High Speed at the next `i` |
| `d` | dump the end of LBA 0 (partition table) |
| `s` | scan rx timing |
| `l` | read the block at the LBA typed in hex (BS to correct, Enter to end, Enter alone to cancel), dump its first bytes, compare 8 reads with the reference and scan rx timing there by 1 block (CMD17) and 8 blocks (CMD18). The first successful read of an LBA becomes its reference: read it once at a proven clock, then again at the clock under test. The comparison shows the differing clocks and bits per DAT line, whether the stream is shifted, and whether a failure repeats the previous one |
| `a` | calibrate rx timing (also done by `i` and `c`) |
| `A` | trace of the calibration sequence as it was before the state check per setting (to reproduce failures caused by an earlier failure): the same reads as the calibration, with the result, time and recovery of each read. The reads follow each other as in the calibration and are printed afterwards (printing in between would give the card time to settle). The rx timing is restored afterwards |
| `0`, `1` | set rx delay |
| `b` | toggle input sync bypass |
| `c` | next clock divider (1.5 and 2 are for High Speed only) |
| `g` | next drive strength of the CLK pin (2 / 4 / 8 / 12 mA). Kept until changed again (init does not reset it) |
| `v` | toggle slew rate of the CLK pin (slow / fast). Kept until changed again |
| `k` | next chunk size (1 / 8 / 16 / 32 / 64 blocks per command) |
| `m` | next write size (16 / 64 / 256 / 1024 MB) |
| `r` | read benchmark (16 MB from LBA 0) |
| `w` | write benchmark and verify. **DESTROYS data** in the middle of the card and may break the file system (asks `y`) |
| `f` | FatFs benchmark, same procedure as the other tests (needs a formatted card). Ctrl-C aborts it |
| `n1` - `n9` | number of write and read passes of `f` (default 4), kept until reset |
| `F` | allow / not allow (default) the fallback to Default Speed at `f_mount()` of `f` when the calibration fails at High Speed, as in the other tests. Kept until reset |
| `u` | switch size of each read/write of `f`: 512 (default), 4096, 32768 bytes, as in the other tests. Kept until reset |
| `e` | error counters and card status |
| `p` | pin levels (also before `i`) |
| `h` | help |

### Host test of CRC functions
```
$ gcc -O2 -Wall -I../../sdio crc_host_test.c -o crc_host_test && ./crc_host_test
```
