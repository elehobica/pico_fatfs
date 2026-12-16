/*------------------------------------------------------/
/ Copyright (c) 2026, Elehobica
/ Released under the BSD-2-Clause
/ refer to https://opensource.org/licenses/BSD-2-Clause
/
/ The structure (clock state machine with IRQ sync, token stream
/ by "out exec" and DMA control block chain) is based on
/ pico_sd_card of pico-extras:
/   Copyright (c) 2020 Raspberry Pi (Trading) Ltd.
/   SPDX-License-Identifier: BSD-3-Clause
/------------------------------------------------------*/

#include "sdio_card.h"

#include <string.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/sync.h"
#include "pico/stdlib.h"

#define SDIO_CRC_RAM_FUNC(func) __not_in_flash_func(func)
#include "sdio_crc.h"
#include "sdio.pio.h"

#ifndef SDIO_RX_DELAY_DEFAULT
#define SDIO_RX_DELAY_DEFAULT 1     // sampling phase after raising the clock (see sdio/README.md)
#endif
#ifndef SDIO_RX_BYPASS_DEFAULT
#define SDIO_RX_BYPASS_DEFAULT 0
#endif
#ifndef SDIO_CLK_MAX_HZ
#define SDIO_CLK_MAX_HZ 25000000u   // Default Speed
#endif
#ifndef SDIO_CLK_HS_MAX_HZ
#define SDIO_CLK_HS_MAX_HZ 50000000u  // High Speed
#endif

#define INIT_CLK_HZ          400000u
#define CMD_TIMEOUT_US       10000u
#define ACMD41_TIMEOUT_US    1000000u
#define BUSY_TIMEOUT_US      500000u    // R1b busy
#define READ_TIMEOUT_US      500000u
#define WRITE_TIMEOUT_US     500000u    // between CRC status tokens
#define CALIB_REPEATS        4u         // reads of each area for each rx timing setting

#define WRITE_BUSY           1            // _write_poll(): write in progress

#define R1_ERROR_MASK        0xfdf98008u  // error bits of card status (CARD_IS_LOCKED excluded)

#define DATA_NIBBLES         (SDIO_BLOCK_SIZE * 2 + 16)   // data + CRC16 on 4 lines
#define SWITCH_STATUS_BYTES  64                           // status data of CMD6 (512 bits)
#define WRITE_PREFIX_NIBBLES 8                            // 7 idle (high) + start bit

typedef enum {
    RESP_NONE,
    RESP_R1,
    RESP_R1B,
    RESP_R2,
    RESP_R3,
    RESP_R6,
    RESP_R7
} resp_t;

typedef enum {
    WST_IDLE,
    WST_XFER,
    WST_STOP_BUSY
} write_state_t;

static sdio_card_config_t _cfg = {
    .pio = pio0,
    .clk_fast = SDIO_CLK_HS_MAX_HZ,
    .pin_clk = 2,
    .pin_cmd = 3,
    .pin_dat0 = 4,
    .high_speed = true,
    .pullup = true
};
static PIO _pio = NULL;       // PIO of the claimed resources
static uint _gpio_base = 0;   // GPIO base of the PIO (0 or 16)
static uint _sm_clk, _sm_cmd, _sm_dat;
static uint _ofs, _ofs_clk;
static bool _prog_loaded = false;      // sdio_cmd_dat_program at _ofs
static bool _prog_clk_loaded = false;  // sdio_clk_program at _ofs_clk
static uint32_t _sm_claimed = 0;       // bit n: state machine n of _pio claimed
static uint32_t _dma_claimed = 0;      // bit n: DMA channel n claimed
static pio_sm_config _cfg_cmd, _cfg_dat;
static uint _dma_tx, _dma_tx_chain, _dma_rx, _dma_rx_chain, _dma_cmd;
static uint32_t _cmd_words[8];  // token stream of a command, sent by DMA
static bool _hw_ready = false;
static bool _card_ready = false;
static sdio_card_info_t _info;
static sdio_error_count_t _err;
static uint16_t _div_int = 0;
static uint8_t _div_frac = 0;
static unsigned _rx_delay = 0;
static bool _rx_bypass = false;
static uint32_t _busy_min_us = 0;  // wait before checking busy on DAT0
static uint8_t _last_cmd = 0;
static uint32_t _last_arg = 0;
static uint32_t _last_r1 = 0xffffffffu;  // response (bits 39:8) of the last command, all 1 if not received
static sdio_recover_info_t _rec_info;
static uint8_t _rx_calib_pass = 0;  // bit i: rx timing index i passed in the last calibration
static bool _hs_enabled = true;             // try High Speed at sdio_init()
static bool _hs = false;                    // card switched to High Speed
static uint32_t _w_dbg_received = 0;  // status words received when the last write error happened
static uint32_t _w_dbg_count = 0;     // blocks of the write

// DMA control blocks: read_addr, write_addr, trans_count, ctrl_trig
static uint32_t _ctrl_blocks[(4 * SDIO_MAX_BLOCKS + 1) * 4];
static uint32_t _crc_buf[SDIO_MAX_BLOCKS * 2];
static uint32_t _status_buf[SDIO_MAX_BLOCKS + 1];
static uint32_t _tok_pre[4];
static uint32_t _tok_post[4];
static uint32_t _tok_read[2] __attribute__((aligned(8)));
static uint32_t _tok_switch[2] __attribute__((aligned(8)));

static write_state_t _wstate = WST_IDLE;
static uint32_t _w_count;
static uint32_t _w_checked;
static uint64_t _w_t0;
static int _w_result;

#define TOK_JMP(label) ((uint16_t)pio_encode_jmp(_ofs + sdio_cmd_dat_offset_##label))

static inline uint32_t _tok2(uint32_t first, uint32_t second)
{
    return (first << 16) | (second & 0xffffu);
}

// bits relative to the GPIO base (for input_sync_bypass)
static inline uint32_t _pin_mask(void)
{
    return (1u << (_cfg.pin_cmd - _gpio_base)) | (0xfu << (_cfg.pin_dat0 - _gpio_base));
}

static inline uint32_t _sm_mask(void)
{
    return (1u << _sm_clk) | (1u << _sm_cmd) | (1u << _sm_dat);
}

static void _sm_reset(uint sm)
{
    // pio_sm_init() clears FIFOs and shift counters and jumps to idle (leaves sm disabled)
    pio_sm_init(_pio, sm, _ofs + sdio_cmd_dat_offset_idle, sm == _sm_cmd ? &_cfg_cmd : &_cfg_dat);
    pio_sm_exec(_pio, sm, pio_encode_set(pio_pindirs, 0));
    pio_sm_set_enabled(_pio, sm, true);
    // align clock divider phase with clock sm (it can only lengthen a clock phase)
    pio_clkdiv_restart_sm_mask(_pio, _sm_mask());
}

static void _abort_dat(void)
{
    const uint chs[4] = {_dma_tx_chain, _dma_rx_chain, _dma_tx, _dma_rx};
    for (int i = 0; i < 4; i++) {
        hw_clear_bits(&dma_hw->ch[chs[i]].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    }
    for (int i = 0; i < 4; i++) {
        dma_channel_abort(chs[i]);
    }
    _sm_reset(_sm_dat);
}

static void _apply_rx_timing(void)
{
    const uint ofs1 = sdio_cmd_dat_offset_recv1_sync;
    const uint ofs4 = sdio_cmd_dat_offset_recv4_sync;
    _pio->instr_mem[_ofs + ofs1] = sdio_cmd_dat_program_instructions[ofs1] | pio_encode_delay(_rx_delay);
    _pio->instr_mem[_ofs + ofs4] = sdio_cmd_dat_program_instructions[ofs4] | pio_encode_delay(_rx_delay);
    if (_rx_bypass) {
        hw_set_bits(&_pio->input_sync_bypass, _pin_mask());
    } else {
        hw_clear_bits(&_pio->input_sync_bypass, _pin_mask());
    }
}

static uint32_t _dma_ctrl(uint chain_to, uint dreq, bool read_incr, bool write_incr, bool bswap)
{
    dma_channel_config c = dma_channel_get_default_config(chain_to);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_32);
    channel_config_set_read_increment(&c, read_incr);
    channel_config_set_write_increment(&c, write_incr);
    channel_config_set_dreq(&c, dreq);
    channel_config_set_chain_to(&c, chain_to);
    channel_config_set_bswap(&c, bswap);
    channel_config_set_irq_quiet(&c, true);
    return channel_config_get_ctrl_value(&c);
}

// start chain channel which loads control blocks into data channel
static void _start_chain(uint chain_ch, uint data_ch)
{
    dma_channel_config c = dma_channel_get_default_config(chain_ch);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_32);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, true);
    channel_config_set_ring(&c, true, 4);  // wrap write at 16 bytes (4 registers)
    dma_channel_configure(chain_ch, &c, &dma_hw->ch[data_ch].read_addr, _ctrl_blocks, 4, true);
}

static int _wait_dat0_high(uint32_t timeout_us)
{
    busy_wait_us(_busy_min_us);
    uint64_t t0 = time_us_64();
    while (!gpio_get(_cfg.pin_dat0)) {
        if (time_us_64() - t0 > timeout_us) {
            _err.data_timeout++;
            return SDIO_ERR_TIMEOUT;
        }
    }
    return SDIO_OK;
}

static int _cmd(uint8_t idx, uint32_t arg, resp_t rt, uint32_t* resp);
static int _read_chunk(uint32_t* buf, uint32_t lba, uint32_t n);
static int _read_xfer(uint8_t idx, uint32_t arg, uint32_t* buf, uint32_t words, uint32_t n, const uint32_t* tok);

// abort data transfer and bring the card back to transfer state
//  The card may have accepted the read / write command even if its response could not be received
//  correctly, so the state is checked by CMD13 (it also clears the error bits reported for the failed
//  command, otherwise the next command would get them). CMD12 is sent in data / rcv state, or if the
//  state is unknown (CMD12 in transfer state is an illegal command and only costs the command timeout)
// debug: sample CLK and DAT0 at irregular intervals (a fixed interval could be a multiple of the clock period
// and always see the same level) to tell whether the clock toggles and whether the card drives DAT0
static void _sample_pins(void)
{
    const uint16_t n = 1000;
    uint32_t lcg = 1;
    uint16_t clk_high = 0, dat0_high = 0;
    for (uint16_t i = 0; i < n; i++) {
        lcg = lcg * 1664525u + 1013904223u;
        busy_wait_at_least_cycles(1 + (lcg >> 26));  // 1 - 64 cycles
        const uint64_t v = gpio_get_all64();
        if ((v >> _cfg.pin_clk) & 1u) clk_high++;
        if ((v >> _cfg.pin_dat0) & 1u) dat0_high++;
    }
    _rec_info.pin_samples = n;
    _rec_info.clk_high = clk_high;
    _rec_info.dat0_high = dat0_high;
}

static void _recover_data(void)
{
    uint32_t r;
    _rec_info.failed_cmd = _last_cmd;
    _rec_info.failed_arg = _last_arg;
    _rec_info.failed_r1 = _last_r1;
    _rec_info.dat_pc = (uint8_t)(pio_sm_get_pc(_pio, _sm_dat) - _ofs);
    _rec_info.cmd_pc = (uint8_t)(pio_sm_get_pc(_pio, _sm_cmd) - _ofs);
    _rec_info.dat_rx_level = (uint8_t)pio_sm_get_rx_fifo_level(_pio, _sm_dat);
    _rec_info.dat_tx_level = (uint8_t)pio_sm_get_tx_fifo_level(_pio, _sm_dat);
    _rec_info.dat_pins = (uint8_t)((gpio_get_all64() >> _cfg.pin_dat0) & 0xfu);
    _rec_info.rx_busy = dma_channel_is_busy(_dma_rx);
    _rec_info.rx_remaining = dma_hw->ch[_dma_rx].transfer_count;
    _rec_info.rx_ctrl_loaded = (uint32_t)((dma_hw->ch[_dma_rx_chain].read_addr - (uintptr_t)_ctrl_blocks) / 16);
    _rec_info.tx_busy = dma_channel_is_busy(_dma_tx);
    _rec_info.tx_remaining = dma_hw->ch[_dma_tx].transfer_count;
    _rec_info.clk_sm_enabled = (_pio->ctrl & (1u << _sm_clk)) != 0;
    _sample_pins();
    _abort_dat();
    _rec_info.status = 0xffffffffu;
    int rc = _cmd(13, (uint32_t)_info.rca << 16, RESP_R1, &r);
    _rec_info.status_result = rc;
    _rec_info.cmd12_sent = false;
    if (rc == SDIO_OK || rc == SDIO_ERR_RESPONSE) _rec_info.status = _last_r1;
    const uint32_t state = (_rec_info.status >> 9) & 0xfu;
    if (_rec_info.status == 0xffffffffu || state == 5 || state == 6) {  // unknown, data, rcv
        (void)_cmd(12, 0, RESP_R1, &r);
        _rec_info.cmd12_sent = true;
    }
    (void)_wait_dat0_high(BUSY_TIMEOUT_US);
    if (_rec_info.cmd12_sent) {
        // CMD12 sent while the state was unknown may come after the card has finished the transfer by itself
        // (e.g. a single block read): it is then an illegal command, which the card does not answer but
        // reports by ILLEGAL_COMMAND in the response of the next command. CMD13 takes that report, whether
        // its response can be received or not, so that the next read / write command is not failed by it
        (void)_cmd(13, (uint32_t)_info.rca << 16, RESP_R1, &r);
    }
    _rec_info.count++;
}

// bring the card to transfer state with the current rx timing, before a transfer whose result must not
// depend on an earlier failure (rx timing calibration). CMD13 also takes error bits left by an earlier
// command. False if the response cannot be received with the current rx timing, or the card stays in
// another state
static bool _ensure_transfer_state(void)
{
    for (int i = 0; i < 3; i++) {
        uint32_t r;
        const int rc = _cmd(13, (uint32_t)_info.rca << 16, RESP_R1, &r);
        if ((rc != SDIO_OK && rc != SDIO_ERR_RESPONSE) || _last_r1 == 0xffffffffu) return false;  // not received
        const uint32_t state = (_last_r1 >> 9) & 0xfu;
        if (state == 4) {  // tran
            if (rc == SDIO_OK) return true;
            continue;  // error bits of an earlier command, cleared by this CMD13
        }
        if (state == 5 || state == 6) {  // data, rcv: stop the transfer
            (void)_cmd(12, 0, RESP_R1, &r);
        }
        (void)_wait_dat0_high(BUSY_TIMEOUT_US);
    }
    return false;
}

// pins are (re)assigned to PIO at every sdio_init() because the application may have used them
// for another function (e.g. SPI) in between. CMD / DAT use internal pull-ups if configured (external
// ones are needed otherwise)
static void _pin_init(void)
{
    pio_gpio_init(_pio, _cfg.pin_clk);
    gpio_disable_pulls(_cfg.pin_clk);
    for (uint i = 0; i < 5; i++) {
        const uint pin = (i == 4) ? _cfg.pin_cmd : _cfg.pin_dat0 + i;
        pio_gpio_init(_pio, pin);
        if (_cfg.pullup) {
            gpio_pull_up(pin);
        } else {
            gpio_disable_pulls(pin);
        }
    }
}

static void _pin_release(void)
{
    for (uint i = 0; i < 6; i++) {
        const uint pin = (i == 4) ? _cfg.pin_cmd : (i == 5) ? _cfg.pin_clk : _cfg.pin_dat0 + i;
        gpio_set_function(pin, GPIO_FUNC_NULL);
        gpio_disable_pulls(pin);
    }
}

static bool _claim_sm(uint* sm)
{
    const int n = pio_claim_unused_sm(_pio, false);
    if (n < 0) return false;
    *sm = (uint)n;
    _sm_claimed |= 1u << n;
    return true;
}

static bool _claim_dma(uint* ch)
{
    const int n = dma_claim_unused_channel(false);
    if (n < 0) return false;
    *ch = (uint)n;
    _dma_claimed |= 1u << n;
    return true;
}

// release all claimed DMA channels, state machines and programs (also partially claimed ones)
static void _release_resources(void)
{
    // stop chains first so that an aborted channel doesn't trigger another one
    for (uint ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
        if ((_dma_claimed >> ch) & 1u) hw_clear_bits(&dma_hw->ch[ch].al1_ctrl, DMA_CH0_CTRL_TRIG_EN_BITS);
    }
    for (uint ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
        if ((_dma_claimed >> ch) & 1u) {
            dma_channel_abort(ch);
            dma_channel_unclaim(ch);
        }
    }
    _dma_claimed = 0;
    for (uint sm = 0; sm < NUM_PIO_STATE_MACHINES; sm++) {
        if ((_sm_claimed >> sm) & 1u) {
            pio_sm_set_enabled(_pio, sm, false);
            pio_sm_unclaim(_pio, sm);
        }
    }
    _sm_claimed = 0;
    if (_prog_clk_loaded) pio_remove_program(_pio, &sdio_clk_program, _ofs_clk);
    if (_prog_loaded) pio_remove_program(_pio, &sdio_cmd_dat_program, _ofs);
    _prog_clk_loaded = false;
    _prog_loaded = false;
}

static int _hw_init(void)
{
    if (_hw_ready) return SDIO_OK;
    _pio = _cfg.pio;
    // a PIO sees 32 GPIOs from its GPIO base: 0 (GP0 - GP31) or 16 (GP16 - GP47, RP2350B only)
    // the base can only be changed while no program is loaded in the PIO
    const uint max_pin = MAX(MAX(_cfg.pin_clk, _cfg.pin_cmd), _cfg.pin_dat0 + 3);
    _gpio_base = (max_pin >= 32) ? 16 : 0;
    if (pio_get_gpio_base(_pio) != _gpio_base && pio_set_gpio_base(_pio, _gpio_base) != PICO_OK) {
        return SDIO_ERR_RESOURCE;
    }
    if (!pio_can_add_program(_pio, &sdio_cmd_dat_program)) goto fail;
    _ofs = pio_add_program(_pio, &sdio_cmd_dat_program);
    _prog_loaded = true;
    if (!pio_can_add_program(_pio, &sdio_clk_program)) goto fail;
    _ofs_clk = pio_add_program(_pio, &sdio_clk_program);
    _prog_clk_loaded = true;
    if (!_claim_sm(&_sm_clk) || !_claim_sm(&_sm_cmd) || !_claim_sm(&_sm_dat)) goto fail;
    if (!_claim_dma(&_dma_tx) || !_claim_dma(&_dma_tx_chain) || !_claim_dma(&_dma_rx) ||
        !_claim_dma(&_dma_rx_chain) || !_claim_dma(&_dma_cmd)) goto fail;

    sdio_crc_init();

    const uint16_t out_x16 = (uint16_t)pio_encode_out(pio_x, 16);
    // write: drive high, x = nibbles - 1, then prefix word (7 idle nibbles + start bit)
    _tok_pre[0] = _tok2(TOK_JMP(wait_high), TOK_JMP(idle));
    _tok_pre[1] = _tok2(TOK_JMP(inline), out_x16);
    _tok_pre[2] = _tok2(WRITE_PREFIX_NIBBLES + DATA_NIBBLES - 1, TOK_JMP(send4_blk));
    _tok_pre[3] = 0xfffffff0u;
    // after block: push CRC status, wait for busy to start, wait for busy end, (push end marker)
    _tok_post[0] = _tok2(TOK_JMP(inline), pio_encode_in(pio_null, 28));
    _tok_post[1] = _tok2(TOK_JMP(inline), pio_encode_nop() | pio_encode_delay(31));
    _tok_post[2] = _tok2(TOK_JMP(inline), pio_encode_wait_pin(true, 0));
    _tok_post[3] = _tok2(TOK_JMP(inline), pio_encode_in(pio_null, 32));
    // read: x = nibbles - 1, receive
    _tok_read[0] = _tok2(TOK_JMP(inline), out_x16);
    _tok_read[1] = _tok2(DATA_NIBBLES - 1, TOK_JMP(recv4));
    // switch function status of CMD6: x = nibbles - 1, receive
    _tok_switch[0] = _tok2(TOK_JMP(inline), out_x16);
    _tok_switch[1] = _tok2(SWITCH_STATUS_BYTES * 2 + 16 - 1, TOK_JMP(recv4));

    const uint16_t div = (uint16_t)((clock_get_hz(clk_sys) + 2 * INIT_CLK_HZ - 1) / (2 * INIT_CLK_HZ));
    _div_int = div;
    _div_frac = 0;

    pio_sm_config c = sdio_clk_program_get_default_config(_ofs_clk);
    sm_config_set_sideset_pins(&c, _cfg.pin_clk);
    sm_config_set_clkdiv_int_frac8(&c, div, 0);
    pio_sm_init(_pio, _sm_clk, _ofs_clk, &c);
    pio_sm_set_consecutive_pindirs(_pio, _sm_clk, _cfg.pin_clk, 1, true);

    c = sdio_cmd_dat_program_get_default_config(_ofs);
    sm_config_set_out_pins(&c, _cfg.pin_cmd, 1);
    sm_config_set_set_pins(&c, _cfg.pin_cmd, 1);
    sm_config_set_in_pins(&c, _cfg.pin_cmd);
    sm_config_set_out_shift(&c, false, true, 32);
    sm_config_set_in_shift(&c, false, true, 32);
    sm_config_set_clkdiv_int_frac8(&c, div, 0);
    _cfg_cmd = c;

    c = sdio_cmd_dat_program_get_default_config(_ofs);
    sm_config_set_out_pins(&c, _cfg.pin_dat0, 4);
    sm_config_set_set_pins(&c, _cfg.pin_dat0, 4);
    sm_config_set_in_pins(&c, _cfg.pin_dat0);
    sm_config_set_out_shift(&c, false, true, 32);
    sm_config_set_in_shift(&c, false, true, 32);
    sm_config_set_clkdiv_int_frac8(&c, div, 0);
    _cfg_dat = c;

    pio_sm_init(_pio, _sm_cmd, _ofs + sdio_cmd_dat_offset_idle, &_cfg_cmd);
    pio_sm_init(_pio, _sm_dat, _ofs + sdio_cmd_dat_offset_idle, &_cfg_dat);
    pio_sm_set_consecutive_pindirs(_pio, _sm_cmd, _cfg.pin_cmd, 1, false);
    pio_sm_set_consecutive_pindirs(_pio, _sm_dat, _cfg.pin_dat0, 4, false);

    _rx_delay = 0;
    _rx_bypass = false;
    _apply_rx_timing();

    pio_enable_sm_mask_in_sync(_pio, _sm_mask());
    _hw_ready = true;
    return SDIO_OK;

fail:
    _release_resources();
    return SDIO_ERR_RESOURCE;
}

static bool _is_valid_pio(PIO pio)
{
#if NUM_PIOS > 2
    if (pio == pio2) return true;
#endif
    return pio == pio0 || pio == pio1;
}

bool sdio_set_config(const sdio_card_config_t* config)
{
    if (config == NULL || !_is_valid_pio(config->pio)) return false;
    if (config->clk_fast < INIT_CLK_HZ) return false;
    const uint clk = config->pin_clk;
    const uint cmd = config->pin_cmd;
    const uint dat0 = config->pin_dat0;
    if (clk >= NUM_BANK0_GPIOS || cmd >= NUM_BANK0_GPIOS || dat0 + 3 >= NUM_BANK0_GPIOS) return false;
    if (clk == cmd || (clk >= dat0 && clk <= dat0 + 3) || (cmd >= dat0 && cmd <= dat0 + 3)) return false;
    const uint lo = MIN(MIN(clk, cmd), dat0);
    const uint hi = MAX(MAX(clk, cmd), dat0 + 3);
    if (hi >= 32 && lo < 16) return false;  // not visible from one PIO
    const bool changed = config->pio != _cfg.pio || clk != _cfg.pin_clk || cmd != _cfg.pin_cmd || dat0 != _cfg.pin_dat0 ||
                         config->clk_fast != _cfg.clk_fast || config->high_speed != _cfg.high_speed || config->pullup != _cfg.pullup;
    if (changed) sdio_deinit();
    _cfg = *config;
    _hs_enabled = config->high_speed;
    return true;
}

void sdio_get_config(sdio_card_config_t* config)
{
    *config = _cfg;
}

void sdio_deinit(void)
{
    if (!_hw_ready) return;
    _release_resources();
    hw_clear_bits(&_pio->input_sync_bypass, _pin_mask());
    _pin_release();
    _hw_ready = false;
    _card_ready = false;
    _hs = false;
    _rx_calib_pass = 0;
    _wstate = WST_IDLE;
    _div_int = 0;
    _div_frac = 0;
}

static void _update_busy_min(void)
{
    // 16 SD clocks
    uint64_t ns = 16ull * 2 * 1000000000ull * ((uint64_t)_div_int * 256 + _div_frac) / 256 / clock_get_hz(clk_sys);
    _busy_min_us = (uint32_t)(ns / 1000) + 2;
}

int sdio_set_clock_divider(uint16_t div_int, uint8_t div_frac)
{
    if (!_hw_ready) return SDIO_ERR_STATE;
    if (_wstate != WST_IDLE) return SDIO_ERR_STATE;
    if (div_int < 1) return SDIO_ERR_PARAM;
    _div_int = div_int;
    _div_frac = div_frac;
    sm_config_set_clkdiv_int_frac8(&_cfg_cmd, div_int, div_frac);
    sm_config_set_clkdiv_int_frac8(&_cfg_dat, div_int, div_frac);
    pio_sm_set_clkdiv_int_frac8(_pio, _sm_clk, div_int, div_frac);
    pio_sm_set_clkdiv_int_frac8(_pio, _sm_cmd, div_int, div_frac);
    pio_sm_set_clkdiv_int_frac8(_pio, _sm_dat, div_int, div_frac);
    pio_clkdiv_restart_sm_mask(_pio, _sm_mask());
    _update_busy_min();
    return SDIO_OK;
}

uint32_t sdio_get_clock_hz(void)
{
    if (_div_int == 0) return 0;
    return (uint32_t)((uint64_t)clock_get_hz(clk_sys) * 256 / (2 * ((uint64_t)_div_int * 256 + _div_frac)));
}

void sdio_set_rx_timing(unsigned delay, bool bypass)
{
    if (delay > 1) delay = 1;  // delay 2 or more shifts sampling by a whole bit
    _rx_delay = delay;
    _rx_bypass = bypass;
    if (_hw_ready && _wstate == WST_IDLE) _apply_rx_timing();
}

void sdio_get_rx_timing(unsigned* delay, bool* bypass)
{
    if (delay) *delay = _rx_delay;
    if (bypass) *bypass = _rx_bypass;
}

// send command and receive response (CPU driven)
//  resp: R2: 4 words (register bits 127:0), others: 1 word (bits 39:8 of response)
static int _cmd(uint8_t idx, uint32_t arg, resp_t rt, uint32_t* resp)
{
    _last_cmd = idx;
    _last_arg = arg;
    _last_r1 = 0xffffffffu;
    const uint resp_bits = (rt == RESP_NONE) ? 0 : (rt == RESP_R2) ? 135 : 47;  // sampled bits after start bit
    uint8_t c[6] = {(uint8_t)(0x40u | idx), (uint8_t)(arg >> 24), (uint8_t)(arg >> 16), (uint8_t)(arg >> 8), (uint8_t)arg, 0};
    c[5] = (uint8_t)((sdio_crc7(c, 5) << 1) | 1u);

    uint16_t hw[16];
    int n = 0;
    hw[n++] = TOK_JMP(wait_high);
    hw[n++] = TOK_JMP(inline);
    hw[n++] = (uint16_t)pio_encode_out(pio_y, 16);
    hw[n++] = 48 - 1;
    hw[n++] = TOK_JMP(inline);
    hw[n++] = (uint16_t)pio_encode_out(pio_x, 16);
    hw[n++] = (uint16_t)(resp_bits ? resp_bits - 1 : 0);
    hw[n++] = TOK_JMP(send1);  // must be the 2nd half of a word so that command bits are word aligned
    hw[n++] = (uint16_t)((c[0] << 8) | c[1]);
    hw[n++] = (uint16_t)((c[2] << 8) | c[3]);
    hw[n++] = (uint16_t)((c[4] << 8) | c[5]);
    const uint pad = (32 - resp_bits % 32) % 32;
    if (resp_bits && pad) {
        hw[n++] = TOK_JMP(inline);
        hw[n++] = (uint16_t)pio_encode_in(pio_null, pad);
    }
    if (n & 1) hw[n++] = TOK_JMP(idle);

    // The stream must not run dry in the middle of a command (a stalled "out" stretches a bit while the
    // clock keeps running, and the card gets a CRC error), so it is sent by DMA, which is not delayed by
    // interrupts or flash (XIP) access of the CPU.
    // RX FIFO (4 words) doesn't overflow during R2 (5 words): the 5th word is pushed by the padding after
    // all bits have been sampled, where a stall does no harm
    int rc = SDIO_OK;
    uint64_t t0 = time_us_64();
    while (dma_channel_is_busy(_dma_cmd)) {  // previous command without response
        if (time_us_64() - t0 > CMD_TIMEOUT_US) {
            rc = SDIO_ERR_TIMEOUT;
            break;
        }
    }
    if (rc == SDIO_OK) {
        for (int i = 0; i < n; i += 2) {
            _cmd_words[i / 2] = ((uint32_t)hw[i] << 16) | hw[i + 1];
        }
        dma_channel_config dc = dma_channel_get_default_config(_dma_cmd);
        channel_config_set_transfer_data_size(&dc, DMA_SIZE_32);
        channel_config_set_read_increment(&dc, true);
        channel_config_set_write_increment(&dc, false);
        channel_config_set_dreq(&dc, pio_get_dreq(_pio, _sm_cmd, true));
        dma_channel_configure(_dma_cmd, &dc, &_pio->txf[_sm_cmd], _cmd_words, (uint)(n / 2), true);
    }

    uint32_t w[5] = {0};
    const uint nw = (resp_bits + 31) / 32;
    for (uint i = 0; i < nw && rc == SDIO_OK; i++) {
        while (pio_sm_is_rx_fifo_empty(_pio, _sm_cmd)) {
            if (time_us_64() - t0 > CMD_TIMEOUT_US) {
                rc = SDIO_ERR_TIMEOUT;
                break;
            }
        }
        if (rc) break;
        w[i] = pio_sm_get(_pio, _sm_cmd);
    }

    if (rc == SDIO_ERR_TIMEOUT) {
        _err.cmd_timeout++;
        dma_channel_abort(_dma_cmd);
        _sm_reset(_sm_cmd);
        return rc;
    }
    if (rt == RESP_NONE) return SDIO_OK;

    if (rt == RESP_R2) {
        // sampled bit j is bit (134 - j) of the 136-bit response, register bits 127:1 are the same
        uint32_t reg[4] = {0, 0, 0, 0};
        for (int b = 127; b >= 0; b--) {
            int j = 134 - b;
            uint32_t bit = (w[j >> 5] >> (31 - (j & 31))) & 1u;
            reg[3 - (b >> 5)] |= bit << (b & 31);
        }
        uint8_t bytes[15];
        for (int i = 0; i < 15; i++) {
            bytes[i] = (uint8_t)(reg[i / 4] >> (24 - 8 * (i % 4)));
        }
        if (sdio_crc7(bytes, 15) != ((reg[3] >> 1) & 0x7fu)) {
            _err.cmd_crc_error++;
            return SDIO_ERR_CRC;
        }
        if (resp) memcpy(resp, reg, sizeof(reg));
        return SDIO_OK;
    }

    // 47 bits: bit 46: transmission bit, 45:40: index, 39:8: argument, 7:1: CRC7, 0: end bit
    const uint64_t v = ((((uint64_t)w[0]) << 32) | w[1]) >> 17;
    if (!(v & 1u) || ((v >> 46) & 1u)) return SDIO_ERR_RESPONSE;
    if (rt != RESP_R3) {
        if (((v >> 40) & 0x3fu) != idx) return SDIO_ERR_RESPONSE;
        uint8_t bytes[5] = {(uint8_t)((v >> 40) & 0x7fu), (uint8_t)(v >> 32), (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8)};
        if (sdio_crc7(bytes, 5) != ((v >> 1) & 0x7fu)) {
            _err.cmd_crc_error++;
            return SDIO_ERR_CRC;
        }
    }
    const uint32_t r = (uint32_t)(v >> 8);
    _last_r1 = r;
    if (resp) *resp = r;
    if ((rt == RESP_R1 || rt == RESP_R1B) && (r & R1_ERROR_MASK)) return SDIO_ERR_RESPONSE;
    if (rt == RESP_R1B) return _wait_dat0_high(BUSY_TIMEOUT_US);
    return SDIO_OK;
}

static uint32_t _csd_bits(const uint32_t* csd, int hi, int lo)
{
    uint32_t v = 0;
    for (int b = hi; b >= lo; b--) {
        v = (v << 1) | ((csd[3 - (b >> 5)] >> (b & 31)) & 1u);
    }
    return v;
}

// switch the card to High Speed by CMD6 (mode 1: switch, function group 1: access mode = 1, others unchanged)
//  CMD6 is supported if command class 10 (switch) is in CCC of CSD (bits 95:84, Ver 1.10 or later)
static int _switch_high_speed(void)
{
    if (!((_csd_bits(_info.csd, 95, 84) >> 10) & 1u)) return SDIO_ERR_UNSUPPORTED;
    uint32_t status[SWITCH_STATUS_BYTES / 4];
    int rc = _read_xfer(6, 0x80fffff1u, status, SWITCH_STATUS_BYTES / 4, 1, _tok_switch);
    if (rc) return rc;
    // bits 379:376 of the status: function selected in group 1 (0xf: not switched)
    //  the status is stored in the order of transmission (bits 511:504 in byte 0)
    const uint8_t* b = (const uint8_t*)status;
    if ((b[16] & 0xfu) != 1u) return SDIO_ERR_UNSUPPORTED;
    // the card switches the timing within 8 clocks after the status (already passed with CRC)
    return SDIO_OK;
}

void sdio_set_high_speed_enabled(bool enable)
{
    _hs_enabled = enable;
}

bool sdio_is_high_speed(void)
{
    return _hs;
}

int sdio_init(void)
{
    int rc = _hw_init();
    if (rc) return rc;
    _pin_init();
    if (_wstate != WST_IDLE) {
        _abort_dat();
        _wstate = WST_IDLE;
    }
    _card_ready = false;
    _hs = false;
    _rx_calib_pass = 0;
    memset(&_info, 0, sizeof(_info));

    sdio_set_clock_divider((uint16_t)((clock_get_hz(clk_sys) + 2 * INIT_CLK_HZ - 1) / (2 * INIT_CLK_HZ)), 0);
    sdio_set_rx_timing(0, false);
    _sm_reset(_sm_cmd);
    _sm_reset(_sm_dat);
    sleep_ms(2);  // more than 74 clocks with CMD high

    uint32_t r;
    _cmd(0, 0, RESP_NONE, NULL);
    sleep_ms(1);
    rc = _cmd(8, 0x1aa, RESP_R7, &r);  // VHS = 2.7-3.6V, check pattern 0xaa
    if (rc == SDIO_OK) {
        if ((r & 0xfffu) != 0x1aau) return SDIO_ERR_UNSUPPORTED;
        _info.v2 = true;
    } else if (rc == SDIO_ERR_TIMEOUT) {
        _info.v2 = false;  // Ver 1.x card does not respond to CMD8
    } else {
        return rc;
    }

    uint64_t t0 = time_us_64();
    while (true) {
        rc = _cmd(55, 0, RESP_R1, &r);
        if (rc) return rc;
        rc = _cmd(41, (_info.v2 ? 0x40000000u : 0) | 0x00ff8000u, RESP_R3, &_info.ocr);  // HCS, 2.7-3.6V
        if (rc) return rc;
        if (_info.ocr & 0x80000000u) break;  // power up done
        if (time_us_64() - t0 > ACMD41_TIMEOUT_US) return SDIO_ERR_TIMEOUT;
        sleep_ms(1);
    }
    _info.high_capacity = (_info.ocr & 0x40000000u) != 0;

    rc = _cmd(2, 0, RESP_R2, _info.cid);
    if (rc) return rc;
    rc = _cmd(3, 0, RESP_R6, &r);
    if (rc) return rc;
    _info.rca = (uint16_t)(r >> 16);
    const uint32_t rca_arg = (uint32_t)_info.rca << 16;

    rc = _cmd(9, rca_arg, RESP_R2, _info.csd);
    if (rc) return rc;
    if (_csd_bits(_info.csd, 127, 126) == 1) {
        _info.sector_count = (_csd_bits(_info.csd, 69, 48) + 1) * 1024;
    } else {
        uint32_t c_size = _csd_bits(_info.csd, 73, 62);
        uint32_t mult = _csd_bits(_info.csd, 49, 47);
        uint32_t bl_len = _csd_bits(_info.csd, 83, 80);
        _info.sector_count = (uint32_t)(((uint64_t)(c_size + 1) << (mult + 2 + bl_len)) / SDIO_BLOCK_SIZE);
    }

    rc = _cmd(7, rca_arg, RESP_R1B, &r);  // select card
    if (rc) return rc;
    rc = _cmd(55, rca_arg, RESP_R1, &r);
    if (!rc) rc = _cmd(42, 0, RESP_R1, &r);  // disconnect pull-up of card on DAT3
    if (rc) return rc;
    rc = _cmd(55, rca_arg, RESP_R1, &r);
    if (!rc) rc = _cmd(6, 2, RESP_R1, &r);  // 4-bit bus
    if (rc) return rc;
    if (!_info.high_capacity) {
        rc = _cmd(16, SDIO_BLOCK_SIZE, RESP_R1, &r);
        if (rc) return rc;
    }
    // High Speed (still at the init clock): stays at Default Speed if not supported or failed,
    // or not needed for clk_fast
    uint32_t max_hz = SDIO_CLK_MAX_HZ;
    if (_hs_enabled && _cfg.clk_fast > SDIO_CLK_MAX_HZ && _switch_high_speed() == SDIO_OK) {
        _hs = true;
        max_hz = SDIO_CLK_HS_MAX_HZ;
    }
    if (max_hz > _cfg.clk_fast) max_hz = _cfg.clk_fast;

#if defined(SDIO_CLK_DIV_INT)
    sdio_set_clock_divider(SDIO_CLK_DIV_INT, SDIO_CLK_DIV_FRAC);
#else
    // smallest divider in 0.5 steps not exceeding the max clock (Default Speed: 2.5 at 125 MHz, 3 at 150 MHz,
    // High Speed: 1.5 = 41.7 MHz at 125 MHz, 1.5 = 50 MHz at 150 MHz):
    // with x.5, PIO cycles alternate between x and x+1 sys clocks, but one SD clock (2 PIO cycles)
    // has always the same period, only the duty is 40:60 or so (1.5: 1 and 2 sys clocks)
    {
        uint32_t h = (uint32_t)((clock_get_hz(clk_sys) + max_hz - 1) / max_hz);  // div = h / 2
        if (h < 2) h = 2;
        sdio_set_clock_divider((uint16_t)(h / 2), (uint8_t)((h & 1u) ? 128 : 0));
    }
#endif
    sdio_set_rx_timing(SDIO_RX_DELAY_DEFAULT, SDIO_RX_BYPASS_DEFAULT);
    _card_ready = true;
    return SDIO_OK;
}

// rx timing index = delay * 2 + bypass (the order of sampling times depends on the clock divider, see sdio/README.md)
static inline void _set_rx_timing_index(unsigned idx)
{
    sdio_set_rx_timing(idx >> 1, (idx & 1u) != 0);
}

// sampling phase of rx timing index i within one SD clock, in 1/256 system clocks: delay shifts sampling by
// one PIO cycle (half an SD clock) later, bypass by 2 system clocks (input synchronizers) earlier. The order
// of the phases depends on the clock divider, so it is not the order of the indexes
static int32_t _rx_phase(unsigned i, int32_t div256)
{
    const int32_t period = 2 * div256;
    int32_t p = (int32_t)(i >> 1) * div256 - (int32_t)(i & 1u) * 2 * 256;
    p %= period;
    return (p < 0) ? p + period : p;
}

// passing settings farthest from the failing ones in sampling phase (on the circle of one SD clock), as the
// failing ones mark where the bits change. All passing ones if all settings pass. More than one if they are
// equally far (e.g. two settings of the same phase at an even divider)
static uint8_t _farthest_rx_timings(uint8_t pass)
{
    const uint8_t fail = (uint8_t)(~pass & ((1u << SDIO_RX_TIMING_NUM) - 1u));
    if (fail == 0) return pass;
    const int32_t div256 = (int32_t)_div_int * 256 + _div_frac;
    const int32_t period = 2 * div256;
    int32_t dist[SDIO_RX_TIMING_NUM];
    int32_t best = -1;
    for (unsigned i = 0; i < SDIO_RX_TIMING_NUM; i++) {
        dist[i] = -1;
        if (!((pass >> i) & 1u)) continue;
        int32_t d_min = period;
        for (unsigned j = 0; j < SDIO_RX_TIMING_NUM; j++) {
            if (!((fail >> j) & 1u)) continue;
            int32_t d = _rx_phase(i, div256) - _rx_phase(j, div256);
            if (d < 0) d = -d;
            if (period - d < d) d = period - d;
            if (d < d_min) d_min = d;
        }
        dist[i] = d_min;
        if (d_min > best) best = d_min;
    }
    uint8_t mask = 0;
    for (unsigned i = 0; i < SDIO_RX_TIMING_NUM; i++) {
        if (dist[i] == best) mask |= (uint8_t)(1u << i);
    }
    return mask;
}

// one of the candidates (mask) of _farthest_rx_timings(): the lowest index if some settings failed, the center
// of the passing run if all passed (no bit change seen). The lowest index (delay 0 first, then bypass 0) is an
// empirical rule: in the ties seen on rp2350 at 50 / 37.5 / 30 MHz (one card, breadboard), the other setting
// failed now and then (about once in 2000 blocks at 50 MHz), too rarely to be found by more reads here
static int _pick_rx_timing(uint8_t cand, bool all_pass, int center)
{
    if (all_pass) return center;
    for (int i = 0; i < SDIO_RX_TIMING_NUM; i++) {
        if ((cand >> i) & 1u) return i;
    }
    return center;
}

int sdio_calibrate_rx_timing(void* work, uint32_t work_blocks)
{
    if (!_card_ready || _wstate != WST_IDLE) return SDIO_ERR_STATE;
    if (work == NULL || ((uintptr_t)work & 3u) || work_blocks == 0) return SDIO_ERR_PARAM;
    const uint32_t blocks = work_blocks < SDIO_MAX_BLOCKS ? work_blocks : SDIO_MAX_BLOCKS;
    const unsigned def = SDIO_RX_DELAY_DEFAULT * 2 + (SDIO_RX_BYPASS_DEFAULT ? 1 : 0);
    const sdio_error_count_t err = _err;  // failures are expected here, not counted

    // areas to read: LBA 0 and the first partition (boot sector and following) found in the MBR
    // read with the default setting, for more varied data than the partition table alone
    uint32_t lbas[2] = {0, 0};
    uint32_t num_lbas = 1;
    _set_rx_timing_index(def);
    if (_read_chunk((uint32_t*)work, 0, 1) == SDIO_OK) {
        const uint8_t* b = (const uint8_t*)work;
        const uint32_t start = (uint32_t)b[454] | ((uint32_t)b[455] << 8) | ((uint32_t)b[456] << 16) | ((uint32_t)b[457] << 24);
        if (b[510] == 0x55 && b[511] == 0xaa && b[450] != 0 && start != 0 && start + blocks <= _info.sector_count) {
            lbas[num_lbas++] = start;
        }
    }

    uint8_t pass = 0;
    for (unsigned i = 0; i < SDIO_RX_TIMING_NUM; i++) {
        _set_rx_timing_index(i);
        // each setting starts from transfer state, so that a failure with the previous setting (e.g. a card
        // still sending data, or error bits reported for a command of the recovery) does not fail this one
        bool ok = _ensure_transfer_state();
        for (uint32_t r = 0; ok && r < CALIB_REPEATS; r++) {
            for (uint32_t k = 0; ok && k < num_lbas; k++) {
                ok = (_read_chunk((uint32_t*)work, lbas[k], blocks) == SDIO_OK);
            }
        }
        if (ok) pass |= (uint8_t)(1u << i);
    }
    _err = err;
    _rx_calib_pass = pass;

    // center of the longest run of passing settings (the one nearer to the default if two), used if the
    // sampling phases cannot tell (see _select_rx_timing())
    int run_s = -1, run_len = 0;
    for (int s = 0; s < SDIO_RX_TIMING_NUM;) {
        if (!((pass >> s) & 1u)) {
            s++;
            continue;
        }
        int e = s;
        while (e + 1 < SDIO_RX_TIMING_NUM && ((pass >> (e + 1)) & 1u)) e++;
        if (e - s + 1 > run_len) {
            run_s = s;
            run_len = e - s + 1;
        }
        s = e + 1;
    }
    if (run_len == 0) {
        _set_rx_timing_index(def);
        (void)_ensure_transfer_state();
        _err = err;
        return SDIO_ERR_CRC;
    }
    const int lo = (2 * run_s + run_len - 1) / 2;
    const int hi = (2 * run_s + run_len) / 2;
    const int d_lo = (lo > (int)def) ? lo - (int)def : (int)def - lo;
    const int d_hi = (hi > (int)def) ? hi - (int)def : (int)def - hi;
    const int center = (d_hi < d_lo) ? hi : lo;
    const bool all_pass = (pass == (1u << SDIO_RX_TIMING_NUM) - 1u);
    _set_rx_timing_index((unsigned)_pick_rx_timing(_farthest_rx_timings(pass), all_pass, center));
    (void)_ensure_transfer_state();  // leave the card in transfer state after the failures of the calibration
    _err = err;
    return SDIO_OK;
}

uint8_t sdio_get_rx_calib_pass(void)
{
    return _rx_calib_pass;
}

const sdio_card_info_t* sdio_get_card_info(void)
{
    return &_info;
}

const sdio_error_count_t* sdio_get_error_count(void)
{
    return &_err;
}

uint8_t sdio_get_last_cmd(void)
{
    return _last_cmd;
}

const sdio_recover_info_t* sdio_get_recover_info(void)
{
    return &_rec_info;
}

const uint32_t* sdio_get_write_error_info(uint32_t* received, uint32_t* count)
{
    if (received) *received = _w_dbg_received;
    if (count) *count = _w_dbg_count;
    return _status_buf;
}

const char* sdio_result_str(int result)
{
    switch (result) {
        case SDIO_OK:              return "OK";
        case SDIO_ERR_TIMEOUT:     return "TIMEOUT";
        case SDIO_ERR_CRC:         return "CRC";
        case SDIO_ERR_RESPONSE:    return "RESPONSE";
        case SDIO_ERR_WRITE:       return "WRITE";
        case SDIO_ERR_PARAM:       return "PARAM";
        case SDIO_ERR_STATE:       return "STATE";
        case SDIO_ERR_UNSUPPORTED: return "UNSUPPORTED";
        case SDIO_ERR_RESOURCE:    return "RESOURCE";
        default:                   return "?";
    }
}

int sdio_get_card_status(uint32_t* status)
{
    if (!_card_ready) return SDIO_ERR_STATE;
    if (_wstate != WST_IDLE) return SDIO_ERR_STATE;
    return _cmd(13, (uint32_t)_info.rca << 16, RESP_R1, status);
}

static inline uint32_t _card_addr(uint32_t lba)
{
    return _info.high_capacity ? lba : lba * SDIO_BLOCK_SIZE;
}

// read n blocks of the given words (+ CRC16) each by command idx (CMD12 is sent if n > 1)
//  tok: 2 token words to receive one block (aligned to 8 bytes, sent repeatedly by ring)
static int _read_xfer(uint8_t idx, uint32_t arg, uint32_t* buf, uint32_t words, uint32_t n, const uint32_t* tok)
{
    while (!pio_sm_is_rx_fifo_empty(_pio, _sm_dat)) (void)pio_sm_get(_pio, _sm_dat);

    const uint rx_dreq = pio_get_dreq(_pio, _sm_dat, false);
    const uint32_t ctrl_data = _dma_ctrl(_dma_rx_chain, rx_dreq, false, true, true);
    const uint32_t ctrl_crc = _dma_ctrl(_dma_rx_chain, rx_dreq, false, true, false);
    uint32_t* p = _ctrl_blocks;
    for (uint32_t i = 0; i < n; i++) {
        *p++ = (uintptr_t)&_pio->rxf[_sm_dat];
        *p++ = (uintptr_t)(buf + i * words);
        *p++ = words;
        *p++ = ctrl_data;
        *p++ = (uintptr_t)&_pio->rxf[_sm_dat];
        *p++ = (uintptr_t)&_crc_buf[i * 2];
        *p++ = 2;
        *p++ = ctrl_crc;
    }
    for (int i = 0; i < 4; i++) *p++ = 0;  // null trigger ends the chain
    const uintptr_t end = (uintptr_t)p;
    _start_chain(_dma_rx_chain, _dma_rx);

    // tokens for n blocks (ring of 2 words)
    dma_channel_config c = dma_channel_get_default_config(_dma_tx);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_32);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, false);
    channel_config_set_ring(&c, false, 3);
    channel_config_set_dreq(&c, pio_get_dreq(_pio, _sm_dat, true));
    dma_channel_configure(_dma_tx, &c, &_pio->txf[_sm_dat], tok, n * 2, true);

    uint32_t r;
    int rc = _cmd(idx, arg, RESP_R1, &r);
    if (rc) {
        _recover_data();
        return rc;
    }
    uint64_t t0 = time_us_64();
    while (dma_hw->ch[_dma_rx_chain].read_addr != end || dma_channel_is_busy(_dma_rx) || dma_channel_is_busy(_dma_rx_chain)) {
        if (time_us_64() - t0 > READ_TIMEOUT_US) {
            _err.data_timeout++;
            _recover_data();
            return SDIO_ERR_TIMEOUT;
        }
    }
    if (n > 1) {
        rc = _cmd(12, 0, RESP_R1B, &r);
        if (rc) return rc;
    }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t crc[2];
        sdio_crc16_4bit(buf + i * words, words, crc);
        if (crc[0] != _crc_buf[i * 2] || crc[1] != _crc_buf[i * 2 + 1]) {
            _err.read_crc_error++;
            return SDIO_ERR_CRC;
        }
    }
    return SDIO_OK;
}

static int _read_chunk(uint32_t* buf, uint32_t lba, uint32_t n)
{
    return _read_xfer(n == 1 ? 17 : 18, _card_addr(lba), buf, SDIO_BLOCK_SIZE / 4, n, _tok_read);
}

int sdio_read_blocks(void* buf, uint32_t lba, uint32_t count)
{
    if (!_card_ready || _wstate != WST_IDLE) return SDIO_ERR_STATE;
    if (((uintptr_t)buf & 3u) || count == 0) return SDIO_ERR_PARAM;
    uint32_t* p = (uint32_t*)buf;
    while (count > 0) {
        uint32_t n = count < SDIO_MAX_BLOCKS ? count : SDIO_MAX_BLOCKS;
        int rc = _read_chunk(p, lba, n);
        if (rc) return rc;
        p += n * (SDIO_BLOCK_SIZE / 4);
        lba += n;
        count -= n;
    }
    return SDIO_OK;
}

// start writing count (<= SDIO_MAX_BLOCKS) blocks: calculates CRC, sends CMD24 / CMD25 and starts DMA
//   buf must be kept until _write_poll() returns other than WRITE_BUSY
static int _write_start(const void* buf, uint32_t lba, uint32_t count)
{
    if (!_card_ready || _wstate != WST_IDLE) return SDIO_ERR_STATE;
    if (((uintptr_t)buf & 3u) || count == 0 || count > SDIO_MAX_BLOCKS) return SDIO_ERR_PARAM;
    const uint32_t* data = (const uint32_t*)buf;
    _w_dbg_received = 0;
    _w_dbg_count = count;

    for (uint32_t i = 0; i < count; i++) {
        sdio_crc16_4bit(data + i * (SDIO_BLOCK_SIZE / 4), SDIO_BLOCK_SIZE / 4, &_crc_buf[i * 2]);
    }

    const uint tx_dreq = pio_get_dreq(_pio, _sm_dat, true);
    const uint32_t ctrl_tok = _dma_ctrl(_dma_tx_chain, tx_dreq, true, false, false);
    const uint32_t ctrl_data = _dma_ctrl(_dma_tx_chain, tx_dreq, true, false, true);
    const uintptr_t txf = (uintptr_t)&_pio->txf[_sm_dat];
    uint32_t* p = _ctrl_blocks;
    for (uint32_t i = 0; i < count; i++) {
        *p++ = (uintptr_t)_tok_pre;
        *p++ = txf;
        *p++ = 4;
        *p++ = ctrl_tok;
        *p++ = (uintptr_t)(data + i * (SDIO_BLOCK_SIZE / 4));
        *p++ = txf;
        *p++ = SDIO_BLOCK_SIZE / 4;
        *p++ = ctrl_data;
        *p++ = (uintptr_t)&_crc_buf[i * 2];
        *p++ = txf;
        *p++ = 2;
        *p++ = ctrl_tok;
        *p++ = (uintptr_t)_tok_post;
        *p++ = txf;
        *p++ = (i == count - 1) ? 4 : 3;  // end marker after the last block
        *p++ = ctrl_tok;
    }
    for (int i = 0; i < 4; i++) *p++ = 0;  // null trigger ends the chain

    while (!pio_sm_is_rx_fifo_empty(_pio, _sm_dat)) (void)pio_sm_get(_pio, _sm_dat);
    dma_channel_config c = dma_channel_get_default_config(_dma_rx);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_32);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, pio_get_dreq(_pio, _sm_dat, false));
    dma_channel_configure(_dma_rx, &c, _status_buf, &_pio->rxf[_sm_dat], count + 1, true);

    uint32_t r;
    int rc = _cmd(count == 1 ? 24 : 25, _card_addr(lba), RESP_R1, &r);
    if (rc) {
        _recover_data();
        return rc;
    }
    _start_chain(_dma_tx_chain, _dma_tx);
    _w_count = count;
    _w_checked = 0;
    _w_t0 = time_us_64();
    _w_result = SDIO_OK;
    _wstate = WST_XFER;
    return SDIO_OK;
}

// progress of the write started by _write_start(): WRITE_BUSY while in progress, then the result
//   (CMD12 is sent from here for multiple blocks)
static int _write_poll(void)
{
    uint32_t r;
    if (_wstate == WST_IDLE) return SDIO_ERR_STATE;
    if (_wstate == WST_XFER) {
        const uint32_t received = (uint32_t)(dma_hw->ch[_dma_rx].write_addr - (uintptr_t)_status_buf) / 4;
        for (; _w_checked < received && _w_checked < _w_count; _w_checked++) {
            if ((_status_buf[_w_checked] >> 28) != 0x5u) {  // "010" (accepted) + end bit
                _err.write_crc_status_error++;
                _w_result = SDIO_ERR_WRITE;
                goto abort;
            }
            _w_t0 = time_us_64();
        }
        if (dma_channel_is_busy(_dma_rx)) {
            if (time_us_64() - _w_t0 > WRITE_TIMEOUT_US) {
                _err.data_timeout++;
                _w_result = SDIO_ERR_TIMEOUT;
                goto abort;
            }
            return WRITE_BUSY;
        }
        // all CRC status tokens and end marker (after busy of the last block) received
        if (_w_count == 1) {
            _wstate = WST_IDLE;
            return SDIO_OK;
        }
        _w_result = _cmd(12, 0, RESP_R1, &r);
        _w_t0 = time_us_64();
        _wstate = WST_STOP_BUSY;
        return WRITE_BUSY;
    }
    // WST_STOP_BUSY
    if (time_us_64() - _w_t0 < _busy_min_us) return WRITE_BUSY;
    if (!gpio_get(_cfg.pin_dat0)) {
        if (time_us_64() - _w_t0 > BUSY_TIMEOUT_US) {
            _err.data_timeout++;
            _wstate = WST_IDLE;
            return SDIO_ERR_TIMEOUT;
        }
        return WRITE_BUSY;
    }
    _wstate = WST_IDLE;
    return _w_result;

abort:
    _w_dbg_received = (uint32_t)(dma_hw->ch[_dma_rx].write_addr - (uintptr_t)_status_buf) / 4;
    _w_dbg_count = _w_count;
    _recover_data();
    _wstate = WST_IDLE;
    return _w_result;
}

int sdio_write_blocks(const void* buf, uint32_t lba, uint32_t count)
{
    if (((uintptr_t)buf & 3u) || count == 0) return SDIO_ERR_PARAM;
    const uint32_t* p = (const uint32_t*)buf;
    while (count > 0) {
        uint32_t n = count < SDIO_MAX_BLOCKS ? count : SDIO_MAX_BLOCKS;
        int rc = _write_start(p, lba, n);
        if (rc) return rc;
        while ((rc = _write_poll()) == WRITE_BUSY) {
            tight_loop_contents();
        }
        if (rc) return rc;
        p += n * (SDIO_BLOCK_SIZE / 4);
        lba += n;
        count -= n;
    }
    return SDIO_OK;
}
