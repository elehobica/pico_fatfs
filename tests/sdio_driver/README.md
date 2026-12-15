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
| `a` | calibrate rx timing (also done by `i` and `c`) |
| `0`, `1` | set rx delay |
| `b` | toggle input sync bypass |
| `c` | next clock divider (1.5 and 2 are for High Speed only) |
| `k` | next chunk size (1 / 8 / 16 / 32 / 64 blocks per command) |
| `m` | next write size (16 / 64 / 256 / 1024 MB) |
| `r` | read benchmark (16 MB from LBA 0) |
| `w` | write benchmark and verify. **DESTROYS data** in the middle of the card and may break the file system (asks `y`) |
| `f` | FatFs benchmark, same procedure as the other tests (needs a formatted card). Ctrl-C aborts it |
| `n1` - `n9` | number of write and read passes of `f` (default 4), kept until reset |
| `e` | error counters and card status |
| `p` | pin levels (also before `i`) |
| `h` | help |

### Host test of CRC functions
```
$ gcc -O2 -Wall -I../../sdio crc_host_test.c -o crc_host_test && ./crc_host_test
```
