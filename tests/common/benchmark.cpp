#include "benchmark.h"

#include <cstdint>
#include <cstdio>
#include <iostream>
#include <iomanip>
#include <sstream>
#include <string>

using namespace std;

#include "hardware/adc.h"
#include "hardware/clocks.h"
#include "hardware/uart.h"
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"

#include "tf_card.h"
#include "ff.h"
#include "diskio.h"
#include "card_power.h"
#if PICO_FATFS_SDIO
#include "sdio_card.h"
#endif

const uint32_t PIN_LED = 25;  // only for Pico
bool _picoW = false;
bool _led = false;

#if defined(PICO_RP2350A)
#define PICO_STR_LONG "Pico 2 (rp2350)"
#define PICOW_STR_LONG "Pico 2 W (rp2350)"
#define PICO_STR "pico2"
#define PICOW_STR "pico2w"
#else
#define PICO_STR_LONG "Pico (rp2040)"
#define PICOW_STR_LONG "Pico W (rp2040)"
#define PICO_STR "pico"
#define PICOW_STR "picow"
#endif

// Set PRE_ALLOCATE true to pre-allocate file clusters.
const bool PRE_ALLOCATE = true;

// Set SKIP_FIRST_LATENCY true if the first read/write to the SD can
// be avoid by writing a file header or reading the first record.
const bool SKIP_FIRST_LATENCY = true;

// Size of each read/write (changed by 'u' at the prompt). 512 bytes is the size of the committed logs.
// The larger ones are passed to the driver as multiple sectors at once by FatFs.
const size_t BUF_SIZE_OPTIONS[] = {512, 4096, 32768};
const size_t NUM_BUF_SIZE_OPTIONS = sizeof(BUF_SIZE_OPTIONS) / sizeof(BUF_SIZE_OPTIONS[0]);
const size_t BUF_SIZE_MAX = 32768;

// File size in MB where MB = 1,000,000 bytes.
const uint32_t FILE_SIZE_MB = 5;

// Write and read pass count (changed by 'n' and a digit at the prompt).
const uint8_t PASS_COUNT_DEFAULT = 4;

// Key to abort the test.
const int KEY_ABORT = 0x03;  // Ctrl-C
//==============================================================================
// End of configuration constants.
//------------------------------------------------------------------------------
// File size in bytes.
const uint32_t FILE_SIZE = 1000000UL*FILE_SIZE_MB;

// Insure 4-byte alignment.
uint32_t buf32[(BUF_SIZE_MAX + 3)/4];
uint8_t* buf = (uint8_t*)buf32;

static size_t _buf_size_idx = 0;  // option of 'u', kept until reset

stringstream ssof;

static uint8_t _pass_count = PASS_COUNT_DEFAULT;  // kept until reset

// true if Ctrl-C has been received (other characters are discarded)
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

static bool _abort_requested()
{
    bool abort = false;
    while (uart_is_readable(uart0)) {
        if (uart_getc(uart0) == KEY_ABORT) {
            abort = true;
        }
    }
    return abort;
}

static bool _check_pico_w()
{
    adc_init();
    auto dir = gpio_get_dir(29);
    auto fnc = gpio_get_function(29);
    adc_gpio_init(29);
    adc_select_input(3);
    auto adc29 = adc_read();
    gpio_set_function(29, fnc);
    gpio_set_dir(29, dir);

    dir = gpio_get_dir(25);
    fnc = gpio_get_function(25);
    gpio_init(25);
    gpio_set_dir(25, GPIO_IN);
    auto gp25 = gpio_get(25);
    gpio_set_function(25, fnc);
    gpio_set_dir(25, dir);

    if (gp25) {
        return true; // Can't tell, so assume yes
    } else if (adc29 < 200) {
        return true; // PicoW
    } else {
        return false;
    }
}

static void _set_led(bool flag)
{
    if (_picoW) {
        cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, flag);
    } else {
        gpio_put(PIN_LED, flag);
    }
    _led = flag;
}

static void _toggle_led()
{
    _set_led(!_led);
}

static void _error_blink(int count)
{
    while (true) {
        for (int i = 0; i < count; i++) {
            _set_led(true);
            sleep_ms(250);
            _set_led(false);
            sleep_ms(250);
        }
        _set_led(false);
        sleep_ms(500);
    }
}

static void flush_stream(stringstream& ss)
{
    cout << ss.str();
    ssof << ss.str();
    ss.str("");
}

#if PICO_FATFS_SDIO
static const char* _mode_str(pico_fatfs_if_t mode)
{
    switch (mode) {
        case PICO_FATFS_IF_SPI:  return "SPI";
        case PICO_FATFS_IF_SDIO: return "SDIO";
        case PICO_FATFS_IF_AUTO: return "AUTO";
        default:                 return "unknown";
    }
}

static const char* _active_str(pico_fatfs_active_if_t active)
{
    switch (active) {
        case PICO_FATFS_ACTIVE_SPI:     return "SPI";
        case PICO_FATFS_ACTIVE_SPI_PIO: return "SPI PIO";
        case PICO_FATFS_ACTIVE_SDIO:    return "SDIO";
        default:                        return "none";
    }
}
#endif

#if PICO_FATFS_SDIO
static bool _use_cs_alt = false;  // CS pin for SPI switched by 'c', kept until reset

// upper limit of SD clock for SDIO and AUTO switched by 's', kept until reset
// the options are the SD clocks the system clock allows (sysclk / N) from the highest down to 25 MHz:
// 41.67, 31.25, 25 MHz at 125 MHz (rp2040), 50, 37.5, 30, 25 MHz at 150 MHz (rp2350)
static uint _sdio_clk_fast_idx = 0;

// fallback to Default Speed when the calibration fails at High Speed, switched by 'F', kept until reset
// (not allowed by default: the benchmark runs at the intended clock or fails)
static bool _sdio_fallback = false;

// batch of the tests started by 'r': each test saves its log without asking
struct BatchStep {
    pico_fatfs_if_t mode;
    bool spi_pio;
    size_t buf_size_idx;
};
static const BatchStep BATCH_STEPS[] = {
    {PICO_FATFS_IF_SPI, false, 0}, {PICO_FATFS_IF_SPI, false, 1},
    {PICO_FATFS_IF_SPI, true, 0},  {PICO_FATFS_IF_SPI, true, 1},
    {PICO_FATFS_IF_SDIO, false, 0}, {PICO_FATFS_IF_SDIO, false, 1},
};
static const int NUM_BATCH_STEPS = sizeof(BATCH_STEPS) / sizeof(BATCH_STEPS[0]);
static int _batch_step = -1;  // -1: no batch
static size_t _batch_saved_buf_size_idx = 0;  // option of 'u' restored at the end of the batch

static void _batch_next()
{
    if (_batch_step < 0) return;
    if (++_batch_step >= NUM_BATCH_STEPS) {
        _batch_step = -1;
        _buf_size_idx = _batch_saved_buf_size_idx;
        cout << endl << "Batch done" << endl;
    }
}

static void _batch_cancel()
{
    if (_batch_step < 0) return;
    _batch_step = -1;
    _buf_size_idx = _batch_saved_buf_size_idx;
    cout << "Batch canceled" << endl;
}

static uint _sdio_clk_fast_divisor(uint idx)
{
    const uint32_t sys_hz = clock_get_hz(clk_sys);
    uint32_t n = (sys_hz + SDIO_CLK_FAST_DEFAULT - 1) / SDIO_CLK_FAST_DEFAULT;
    if (n < 2) n = 2;
    return n + idx;
}

static uint _num_sdio_clk_fast_options()
{
    const uint32_t sys_hz = clock_get_hz(clk_sys);
    const uint32_t n_max = (sys_hz + 25 * MHZ - 1) / (25 * MHZ);
    return n_max - _sdio_clk_fast_divisor(0) + 1;
}

// SD clock of the option
static double _sdio_clk_fast_freq(uint idx)
{
    return (double) clock_get_hz(clk_sys) / _sdio_clk_fast_divisor(idx);
}

// option selecting the same SD clock as clk_fast of the configuration (the lowest option if below 25 MHz)
static uint _sdio_clk_fast_idx_of(uint clk_fast)
{
    if (clk_fast == 0) return _num_sdio_clk_fast_options() - 1;
    const uint32_t sys_hz = clock_get_hz(clk_sys);
    const uint32_t n = (sys_hz + clk_fast - 1) / clk_fast;
    const uint32_t n_min = _sdio_clk_fast_divisor(0);
    if (n <= n_min) return 0;
    const uint idx = n - n_min;
    return (idx < _num_sdio_clk_fast_options()) ? idx : _num_sdio_clk_fast_options() - 1;
}

// clk_fast of the option: the default (no limit) for the first one, otherwise rounded up so that the SD clock of the option is selected
static uint _sdio_clk_fast(uint idx)
{
    if (idx == 0) return SDIO_CLK_FAST_DEFAULT;
    const uint32_t sys_hz = clock_get_hz(clk_sys);
    const uint32_t n = _sdio_clk_fast_divisor(idx);
    return (sys_hz + n - 1) / n;
}

// select the interface at the prompt: spi_config is modified for SPI
static pico_fatfs_if_t _select_interface(pico_fatfs_spi_config_t& spi_config, uint pin_cs_alt)
{
    const uint pin_cs = spi_config.pin_cs;
    const bool has_cs_alt = pin_cs_alt != pin_cs;
    while (true) {
        const uint pin_cs_spi = _use_cs_alt ? pin_cs_alt : pin_cs;
        if (_batch_step >= 0) {
            const BatchStep& step = BATCH_STEPS[_batch_step];
            _buf_size_idx = step.buf_size_idx;
            cout << "Batch " << _batch_step + 1 << "/" << NUM_BATCH_STEPS << ": " << (step.mode == PICO_FATFS_IF_SDIO ? "SDIO" : step.spi_pio ? "SPI PIO" : "SPI")
                 << ", " << BUF_SIZE_OPTIONS[_buf_size_idx] << " bytes" << endl;
            if (step.spi_pio) spi_config.spi_inst = NULL;
            spi_config.pin_cs = pin_cs_spi;
            return step.mode;
        }
        cout << "Type any character to start:" << endl;
        cout << "  *: SPI (auto select from SPI / SPI PIO)" << endl;
        cout << "  p: SPI PIO" << endl;
        cout << "  d: SDIO" << endl;
        cout << "  a: AUTO (SDIO, then SPI or SPI PIO)" << endl;
        if (has_cs_alt) {
            cout << "  c: switch CS pin for SPI / SPI PIO (now GP" << pin_cs_spi << ")" << endl;
        }
        cout << "  s: switch upper limit of SD clock for SDIO / AUTO (now " << fixed << setprecision(2)
             << _sdio_clk_fast_freq(_sdio_clk_fast_idx) / 1e6 << " MHz" << (_sdio_clk_fast_idx == 0 ? ", no limit" : "") << ")" << endl;
        cout << "  F: switch fallback to Default Speed when High Speed fails for SDIO / AUTO (now "
             << (_sdio_fallback ? "allowed" : "not allowed") << ")" << endl;
        cout << "  u: switch size of each read/write (now " << BUF_SIZE_OPTIONS[_buf_size_idx] << " bytes)" << endl;
        cout << "  n1 - n9: number of write and read passes (now " << (int) _pass_count << ")" << endl;
        cout << "  r: run SPI, SPI PIO, SDIO with 512 and 4096 bytes each, saving the logs (needs the power switch of the card)" << endl;
        cout << "  Ctrl-C: abort the test" << endl;
        int chr;
        while ((chr = getchar_timeout_us(1000)) == PICO_ERROR_TIMEOUT) {}
        if (chr == KEY_ABORT) {
            continue;
        }
        if (chr == 'n') {
            while ((chr = getchar_timeout_us(1000)) == PICO_ERROR_TIMEOUT) {}
            if (chr >= '1' && chr <= '9') {
                _pass_count = chr - '0';
            }
            continue;
        }
        if (chr == 'u') {
            _buf_size_idx = (_buf_size_idx + 1) % NUM_BUF_SIZE_OPTIONS;
            continue;
        }
        if (chr == 'F') {
            _sdio_fallback = !_sdio_fallback;
            continue;
        }
        if (chr == 'r') {
            _batch_saved_buf_size_idx = _buf_size_idx;
            _batch_step = 0;
            continue;
        }
        if (chr == 's') {
            _sdio_clk_fast_idx = (_sdio_clk_fast_idx + 1) % _num_sdio_clk_fast_options();
            continue;
        }
        if (chr == 'c' && has_cs_alt) {
            _use_cs_alt = !_use_cs_alt;
            continue;
        }
        switch (chr) {
            case 'd':
                return PICO_FATFS_IF_SDIO;
            case 'a':
                return PICO_FATFS_IF_AUTO;
            case 'p':
                spi_config.spi_inst = NULL;
                [[fallthrough]];
            default:
                spi_config.pin_cs = pin_cs_spi;
                return PICO_FATFS_IF_SPI;
        }
    }
}
#endif

// sdio_config: nullptr for SPI only
// power: nullptr if the power of the card is not switched
static int _benchmark(const pico_fatfs_spi_config_t& config, const void* sdio_config, uint pin_cs_alt, CardPower* power)
{
    pico_fatfs_spi_config_t _config = config;

    stringstream ss;
    static FATFS fs;  // static: FATFS and FIL together exceed the default stack (2 KB) of the SDK
    static FIL fil;
    FRESULT fr;     /* FatFs return code */
    UINT br;
    UINT bw;

    float s;
    uint32_t t;
    uint32_t maxLatency;
    uint32_t minLatency;
    uint32_t totalLatency;
    bool skipLatency;

    // initialize only once: initializing UART again discards the characters still in its TX FIFO
    static bool initialized = false;
    if (!initialized) {
        stdio_init_all();

        // Initialise UART 0
        uart_init(uart0, 115200);
        // Set the GPIO pin mux to the UART - 0 is TX, 1 is RX
        gpio_set_function(0, GPIO_FUNC_UART);
        gpio_set_function(1, GPIO_FUNC_UART);
        // keep TX idle (high) for a while, so that the terminal recovers from the low level during reset,
        // and put the first newline before the text in case the terminal still takes a broken character
        sleep_ms(10);
        cout << endl;

        // Pico / Pico W dependencies
        _picoW = _check_pico_w();
        if (_picoW) {
            if (cyw43_arch_init()) {  // this is needed for driving LED
                cout << "cyw43 init failed" << endl;
                return 1;
            }
        } else {
            // LED
            gpio_init(PIN_LED);
            gpio_set_dir(PIN_LED, GPIO_OUT);
        }
        initialized = true;
    }
    _set_led(false);

    ssof.str("");
    cout << endl << "=== " << PICO_TARGET_NAME << " ===" << endl;

    if (power != nullptr) {
        power->off();
    }

    // Discard any input.
    while (uart_is_readable(uart0)) {
        uart_getc(uart0);
    }
#if PICO_FATFS_SDIO
    pico_fatfs_if_t mode = PICO_FATFS_IF_SPI;
    if (sdio_config != nullptr) {
        // initial option of 's' from clk_fast of the configuration, kept until reset
        static bool sdio_clk_fast_initialized = false;
        if (!sdio_clk_fast_initialized) {
            _sdio_clk_fast_idx = _sdio_clk_fast_idx_of(((const pico_fatfs_sdio_config_t*) sdio_config)->clk_fast);
            sdio_clk_fast_initialized = true;
        }
        mode = _select_interface(_config, pin_cs_alt);
    } else
#endif
    {
        int chr;
        while (true) {
            cout << "Type any character to start (*: Auto select from SPI / SPI PIO, p: SPI PIO)" << endl;
            cout << "  u: switch size of each read/write (now " << BUF_SIZE_OPTIONS[_buf_size_idx] << " bytes)" << endl;
            while (!uart_is_readable_within_us(uart0, 1000)) {};

            while ((chr = getchar_timeout_us(0)) == PICO_ERROR_TIMEOUT || chr == KEY_ABORT) {}
            if (chr != 'u') break;
            _buf_size_idx = (_buf_size_idx + 1) % NUM_BUF_SIZE_OPTIONS;
        }

        if (chr == 'p') {
            _config.spi_inst = NULL;
        }
    }

    ss << "=====================" << endl;
    ss << "== pico_fatfs_test ==" << endl;
    ss << "=====================" << endl;

    ss << (_picoW ? PICOW_STR_LONG : PICO_STR_LONG) << endl;

#if PICO_FATFS_SDIO
    const bool use_spi = mode != PICO_FATFS_IF_SDIO;
#else
    const bool use_spi = true;
#endif
    bool spi_configured = pico_fatfs_set_config(&_config);
    if (!spi_configured) {
        // modify if customized configuration for SPI PIO is needed
        pico_fatfs_config_spi_pio(SPI_PIO_DEFAULT_PIO, SPI_PIO_DEFAULT_SM);
    }
#if PICO_FATFS_SDIO
    // SPI of the batch falls back to SPI PIO with these pins: skipped, SPI PIO follows
    if (_batch_step >= 0 && use_spi && !spi_configured && !BATCH_STEPS[_batch_step].spi_pio) {
        cout << "SPI not available with these pins, skipped" << endl;
        _batch_next();
        return 0;
    }
#endif
    if (use_spi) {
        ss << (spi_configured ? "SPI configured" : "SPI PIO configured") << endl;
        ss << "Configured clk_slow: " << fixed << setw(6) << setprecision(2)
           << pico_fatfs_get_clk_slow_freq() / 1e3 << " KHz, clk_fast: " << setw(5) << setprecision(2)
           << pico_fatfs_get_clk_fast_freq() / 1e6 << " MHz" << endl;
    }
#if PICO_FATFS_SDIO
    if (sdio_config != nullptr) {
        pico_fatfs_sdio_config_t sdio_config_req = *(const pico_fatfs_sdio_config_t*) sdio_config;
        sdio_config_req.clk_fast = _sdio_clk_fast(_sdio_clk_fast_idx);
        const pico_fatfs_sdio_config_t* sc = &sdio_config_req;
        if (!pico_fatfs_set_sdio_config(sc)) {
            cout << "SDIO configuration error" << endl;
            _error_blink(1);
        }
        pico_fatfs_set_interface(mode);
        pico_fatfs_set_sdio_fallback_enabled(_sdio_fallback);
        ss << "Interface mode: " << _mode_str(mode) << endl;
        if (use_spi) {
            ss << "SPI pins: SCK GP" << _config.pin_sck << ", MOSI GP" << _config.pin_mosi << ", MISO GP" << _config.pin_miso
               << ", CS GP" << _config.pin_cs << endl;
        }
        if (mode != PICO_FATFS_IF_SPI) {
            ss << "SDIO pins: CLK GP" << sc->pin_clk << ", CMD GP" << sc->pin_cmd << ", DAT0-3 GP" << sc->pin_dat0
               << "-" << sc->pin_dat0 + 3 << ", PIO" << PIO_NUM(sc->pio) << endl;
            ss << "SDIO clk_fast: " << fixed << setw(5) << setprecision(2) << sc->clk_fast / 1e6 << " MHz (upper limit)" << endl;
            ss << "SDIO fallback to Default Speed: " << (_sdio_fallback ? "allowed" : "not allowed") << endl;
        }
    }
#endif
#if PICO_RP2350
    // rp2350: SCK with 8 mA and fast slew rate for SPI and SPI PIO, as some cards failed to read at 37.5 MHz with 22 ohm on SCK,
    // and CLK with the defaults (4 mA, slow) for SDIO, as SDIO needs them. The library sets them before each initialization,
    // so that AUTO also uses the ones for SPI after switching from SDIO
    static const pico_fatfs_pad_t spi_sck_pad = {GPIO_DRIVE_STRENGTH_8MA, GPIO_SLEW_RATE_FAST, true};
    pico_fatfs_set_spi_pad(PICO_FATFS_SPI_SCK, &spi_sck_pad);
#if PICO_FATFS_SDIO
    static const pico_fatfs_pad_t sdio_clk_pad = {GPIO_DRIVE_STRENGTH_4MA, GPIO_SLEW_RATE_SLOW, true};
    pico_fatfs_set_sdio_pad(PICO_FATFS_SDIO_CLK, &sdio_clk_pad);
    ss << "SCK / CLK pad: SPI 8 mA, fast / SDIO 4 mA, slow" << endl;
#else
    ss << "SCK pad: 8 mA, fast" << endl;
#endif
#endif
    flush_stream(ss);

    if (power != nullptr) {
        cout << "Card power ON" << endl;
        power->on();
    }
    for (int i = 0; i < 5; i++) {
        fr = f_mount(&fs, "", 1);
        if (fr == FR_OK) { break; }
        cout << "mount error " << fr << " -> retry " << i << endl;
        pico_fatfs_reboot_spi();
    }
    if (fr != FR_OK) {
        cout << "mount error " << fr << endl;
#if PICO_FATFS_SDIO
        if (sdio_config != nullptr) {
            if (mode == PICO_FATFS_IF_SPI) {
                cout << "Check CS pin (GP" << _config.pin_cs << (pin_cs_alt != config.pin_cs ? ", switched by 'c' after reset" : "") << ")" << endl;
            } else {
                // state of the SDIO driver for debugging
                unsigned delay;
                bool bypass;
                sdio_get_rx_timing(&delay, &bypass);
                const sdio_error_count_t* e = sdio_get_error_count();
                const sdio_recover_info_t* ri = sdio_get_recover_info();
                printf("SDIO: clk %.2f MHz (%s), rx delay %u, bypass %d, rx calib pass 0x%x, last CMD%u\n",
                       sdio_get_clock_hz() / 1e6, sdio_is_high_speed() ? "High Speed" : "Default Speed", delay, bypass ? 1 : 0,
                       (unsigned) sdio_get_rx_calib_pass(), (unsigned) sdio_get_last_cmd());
                printf("SDIO errors: cmd timeout %lu, cmd crc %lu, read crc %lu, write crc status %lu, data timeout %lu\n",
                       (unsigned long) e->cmd_timeout, (unsigned long) e->cmd_crc_error, (unsigned long) e->read_crc_error,
                       (unsigned long) e->write_crc_status_error, (unsigned long) e->data_timeout);
                printf("SDIO recover #%lu: CMD%u resp %08lx, CMD13 %s status %08lx, CMD12 %s\n", (unsigned long) ri->count,
                       (unsigned) ri->failed_cmd, (unsigned long) ri->failed_r1, sdio_result_str(ri->status_result),
                       (unsigned long) ri->status, ri->cmd12_sent ? "sent" : "not sent");
                cout << "Turn off the power and try again if the card has been accessed by SPI without power switch" << endl;
                if (!_sdio_fallback) {
                    cout << "Fallback to Default Speed is not allowed: lower the clock by 's' or allow it by 'F' after reset" << endl;
                }
            }
        }
#endif
        _error_blink(1);
    }
#if PICO_FATFS_SDIO
    const pico_fatfs_active_if_t active = pico_fatfs_get_active_interface();
    if (sdio_config != nullptr) {
        ss << "Active interface: " << _active_str(active) << endl;
    }
    if (active == PICO_FATFS_ACTIVE_SDIO) {
        unsigned delay;
        bool bypass;
        sdio_get_rx_timing(&delay, &bypass);
        ss << "Operation  clk: " << fixed << setw(5) << setprecision(2) << sdio_get_clock_hz() / 1e6 << " MHz ("
           << (sdio_is_high_speed() ? "High Speed" : "Default Speed") << ", rx delay " << delay << ", bypass "
           << (bypass ? 1 : 0) << ")" << endl;
    } else
#endif
    ss << "Operation  clk_slow: " << fixed << setw(6) << setprecision(2)
       << pico_fatfs_get_clk_slow_freq() / 1e3 << " KHz, clk_fast: " << setw(5) << setprecision(2)
       << pico_fatfs_get_clk_fast_freq() / 1e6 << " MHz" << endl;
    ss << "mount ok" << endl;

    switch (fs.fs_type) {
        case FS_FAT12:
            ss << "Type is FAT12" << endl;
            break;
        case FS_FAT16:
            ss << "Type is FAT16" << endl;
            break;
        case FS_FAT32:
            ss << "Type is FAT32" << endl;
            break;
        case FS_EXFAT:
            ss << "Type is EXFAT" << endl;
            break;
        default:
            ss << "Type is unknown" << endl;
            break;
    }
    ss << "Card size: " << fixed << setw(7) << setprecision(2)
       << fs.csize * fs.n_fatent * 512E-9 << " GB (GB = 1E9 bytes)" << endl;
    {
        char card_id[64];
        _card_id_str(card_id, sizeof(card_id));
        ss << "Card ID: " << card_id << endl << endl;
    }
    flush_stream(ss);

#if 0
    // Print CID
    BYTE cid[16];
    disk_ioctl(0, MMC_GET_CID, cid);
    ss << "Manufacturer ID: " << hex << setw(2) << setfill('0') << (int) cid[0] << endl;
    ss << "OEM ID: " << hex << setw(2) << setfill('0') << (int) cid[1]
       << setw(2) << setfill('0') << (int) cid[2] << endl;
    ss << "Product: " << cid[3] << cid[4] << cid[5] << cid[6] << cid[7] << endl;
    ss << dec << "Version: " << (int) (cid[8] >> 4) & 0xf << "." << (int) cid[8] & 0xf << endl;
    ss << "Serial number: " << hex << setw(2) << setfill('0') << (int) cid[9]
       << setw(2) << setfill('0') << (int) cid[10]
       << setw(2) << setfill('0') << (int) cid[11]
       << setw(2) << setfill('0') << (int) cid[12] << endl;
    ss << dec << "Manufacturing date : " << (int) cid[14] & 0xf << "/"
       << ((int) cid[13] & 0xf)*16 + ((int) (cid[14] >> 2) & 0xf) + 2000 << endl << endl;
#endif

    fr = f_open(&fil, "bench.dat", FA_READ | FA_WRITE | FA_CREATE_ALWAYS);
    if (fr != FR_OK) {
        cout << "open error " << fr << endl;
        _error_blink(2);
    }

    const size_t BUF_SIZE = BUF_SIZE_OPTIONS[_buf_size_idx];

    // fill buf with known data
    if (BUF_SIZE > 1) {
        for (size_t i = 0; i < (BUF_SIZE - 2); i++) {
            buf[i] = 'A' + (i % 26);
        }
        buf[BUF_SIZE-2] = '\r';
    }
    buf[BUF_SIZE-1] = '\n';

    ss << "FILE_SIZE_MB = " << FILE_SIZE_MB << endl;
    ss << "BUF_SIZE = " << BUF_SIZE << " bytes" << endl;
    ss << "Starting write test, please wait." << endl << endl;

    // do write test (FILE_SIZE rounded down to a multiple of BUF_SIZE)
    uint32_t n = FILE_SIZE/BUF_SIZE;
    ss << "write speed and latency" << endl;
    ss << "speed,max,min,avg" << endl;
    ss << "KB/Sec,usec,usec,usec" << endl;
    flush_stream(ss);
    bool aborted = false;
    for (uint8_t nTest = 0; nTest < _pass_count && !aborted; nTest++) {
        fr = f_lseek(&fil, 0);
        if (fr != FR_OK) {
            cout << "lseek error " << fr << endl;
            _error_blink(3);
        }
        fr = f_truncate(&fil);
        if (fr != FR_OK) {
            cout << "truncate error " << fr << endl;
            _error_blink(4);
        }
        if (PRE_ALLOCATE) {
            fr = f_expand(&fil, FILE_SIZE, 0);
            if (fr != FR_OK) {
                cout << "preallocate error " << fr << endl;
                _error_blink(5);
            }
        }
        maxLatency = 0;
        minLatency = 9999999;
        totalLatency = 0;
        skipLatency = SKIP_FIRST_LATENCY;
        t = to_ms_since_boot(get_absolute_time());
        for (uint32_t i = 0; i < n; i++) {
            uint32_t m = to_us_since_boot(get_absolute_time());
            fr = f_write(&fil, buf, BUF_SIZE, &bw);
            if (fr != FR_OK || bw != BUF_SIZE) {
                cout << "write failed " << fr << " " << bw << endl;
                _error_blink(6);
            }
            m = to_us_since_boot(get_absolute_time()) - m;
            totalLatency += m;
            if (skipLatency) {
                // Wait until first write to SD, not just a copy to the cache.
                skipLatency = f_tell(&fil) < 512;
            } else {
                if (maxLatency < m) {
                    maxLatency = m;
                }
                if (minLatency > m) {
                    minLatency = m;
                }
            }
            if (i % 10 == 0) _toggle_led();
            if (_abort_requested()) {
                aborted = true;
                break;
            }
        }
        if (aborted) {
            break;
        }
        fr = f_sync(&fil);
        if (fr != FR_OK) {
            cout << "f_sync failed " << fr << endl;
            _error_blink(7);
        }
        t = to_ms_since_boot(get_absolute_time()) - t;
        s = f_size(&fil);
        ss << fixed << setprecision(4) << setw(7) << s/t << ", " << maxLatency << ", " << minLatency << ", " << totalLatency/n << endl;
        flush_stream(ss);
    }

    if (!aborted) {
        ss << endl;
        ss << "Starting read test, please wait." << endl << endl;
        ss << "read speed and latency" << endl;
        ss << "speed,max,min,avg" << endl;
        ss << "KB/Sec,usec,usec,usec" << endl;
        flush_stream(ss);
    }

    // do read test
    for (uint8_t nTest = 0; nTest < _pass_count && !aborted; nTest++) {
        fr = f_rewind(&fil);
        if (fr != FR_OK) {
            cout << "rewind failed " << fr << endl;
            _error_blink(8);
        }
        maxLatency = 0;
        minLatency = 9999999;
        totalLatency = 0;
        skipLatency = SKIP_FIRST_LATENCY;
        t = to_ms_since_boot(get_absolute_time());
        for (uint32_t i = 0; i < n; i++) {
            buf[BUF_SIZE-1] = 0;
            uint32_t m = to_us_since_boot(get_absolute_time());
            fr = f_read(&fil, buf, BUF_SIZE, &br);
            if (fr != FR_OK || br != BUF_SIZE) {
                cout << "read failed " << fr << " " << br << endl;
                _error_blink(9);
            }
            m = to_us_since_boot(get_absolute_time()) - m;
            totalLatency += m;
            if (buf[BUF_SIZE-1] != '\n') {
                cout << "data check error";
                _error_blink(10);
            }
            if (skipLatency) {
                skipLatency = false;
            } else {
                if (maxLatency < m) {
                    maxLatency = m;
                }
                if (minLatency > m) {
                    minLatency = m;
                }
            }
            if (i % 10 == 0) _toggle_led();
            if (_abort_requested()) {
                aborted = true;
                break;
            }
        }
        if (aborted) {
            break;
        }
        t = to_ms_since_boot(get_absolute_time()) - t;
        s = f_size(&fil);
        ss << fixed << setprecision(4) << setw(7) << s/t << ", " << maxLatency << ", " << minLatency << ", " << totalLatency/n << endl;
        flush_stream(ss);
    }

    if (aborted) {
        cout << endl << "Aborted" << endl;
    } else {
        cout << endl << "Done" << endl;
        cout << "Save log to file? (y/n): " << flush;
    }

    int response = 'n';
#if PICO_FATFS_SDIO
    if (_batch_step >= 0) {
        if (aborted) {
            _batch_cancel();
        } else {
            response = 'y';
            cout << "y (batch)" << endl;
        }
    }
#endif
    while (!aborted && response == 'n') {
        while (!uart_is_readable(uart0)) {
            sleep_ms(10);
        }
        response = uart_getc(uart0);
        
        cout << (char)response;
        
        if (response == 'y' || response == 'Y' || response == 'n' || response == 'N') {
            cout << endl;
            break;
        }
    }
    
    if (response == 'y' || response == 'Y') {
        string pico_str = _picoW ? PICOW_STR : PICO_STR;
#if PICO_FATFS_SDIO
        const string if_str = (active == PICO_FATFS_ACTIVE_SDIO) ? "_SDIO" : (active == PICO_FATFS_ACTIVE_SPI) ? "_SPI" : "_SPI_PIO";
#else
        const string if_str = spi_configured ? "_SPI" : "_SPI_PIO";
#endif
        string filename = "benchmark_" + pico_str + if_str + "_" + to_string(BUF_SIZE) + ".log";
        
        cout << "Saving log to " << filename << "..." << endl;
        
        static FIL log_file;
        fr = f_open(&log_file, filename.c_str(), FA_WRITE | FA_CREATE_ALWAYS);
        if (fr != FR_OK) {
            cout << "Error opening log file: " << fr << endl;
        } else {
            string log_content = ssof.str();
            
            UINT bw;
            fr = f_write(&log_file, log_content.c_str(), log_content.length(), &bw);
            
            if (fr != FR_OK) {
                cout << "Error writing to log file: " << fr << endl;
            } else {
                cout << "Log saved successfully." << endl;
            }
            
            f_close(&log_file);
        }
    }
    
    sleep_ms(250);
    f_close(&fil);
    f_unmount("");

    if (power != nullptr) {
        sleep_ms(500);  // for internal operation of the card
        pico_fatfs_set_interface(PICO_FATFS_IF_SPI);  // release SDIO
        power->off();
        cout << "Card power OFF" << endl;
    }
#if PICO_FATFS_SDIO
    _batch_next();
#endif

    return 0;
}

int benchmark(pico_fatfs_spi_config_t config)
{
    return _benchmark(config, nullptr, config.pin_cs, nullptr);
}

#if PICO_FATFS_SDIO
int benchmark(const pico_fatfs_spi_config_t& spi_config, const pico_fatfs_sdio_config_t& sdio_config, uint pin_cs_alt, uint pin_power_n)
{
    const uint64_t pin_mask =
        (1ull << spi_config.pin_sck) | (1ull << spi_config.pin_mosi) | (1ull << spi_config.pin_miso) |
        (1ull << spi_config.pin_cs) | (1ull << pin_cs_alt) |
        (1ull << sdio_config.pin_clk) | (1ull << sdio_config.pin_cmd) | (0xfull << sdio_config.pin_dat0);
    CardPower power(pin_power_n, sdio_config.pin_clk, pin_mask);
    return _benchmark(spi_config, &sdio_config, pin_cs_alt, &power);
}
#endif
