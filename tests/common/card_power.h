/*------------------------------------------------------/
/ Copyright (c) 2026, Elehobica
/ Released under the BSD-2-Clause
/ refer to https://opensource.org/licenses/BSD-2-Clause
/------------------------------------------------------*/

#pragma once

#include <cstdint>

#include "hardware/gpio.h"
#include "pico/stdlib.h"

// Power switch of the card: P-channel MOSFET between 3V3(OUT) and VDD of the card (high side switch)
// The gate is driven by a GPIO: Low = ON, High = OFF
class CardPower
{
public:
    // pin_power_n: gate of the MOSFET
    // pin_clk: CLK (SCK)
    // pin_mask: all pins connected to the card including pin_clk
    CardPower(uint pin_power_n, uint pin_clk, uint64_t pin_mask) :
        _pin_power_n(pin_power_n), _pin_clk(pin_clk), _pin_mask(pin_mask)
    {
    }

    // call after the pins are no longer used by SPI / SDIO
    void off()
    {
        gpio_init(_pin_power_n);
        gpio_put(_pin_power_n, true);
        gpio_set_dir(_pin_power_n, GPIO_OUT);
        // not to supply the card through the signal pins: drive them low
        // (a pull-down is not enough on rp2350: by erratum RP2350-E9 a pin that was high may stay at about 2 V)
        for (uint pin = 0; pin < NUM_BANK0_GPIOS; pin++) {
            if (!((_pin_mask >> pin) & 1u)) continue;
            gpio_init(pin);
            gpio_disable_pulls(pin);
            gpio_put(pin, false);
            gpio_set_dir(pin, GPIO_OUT);
        }
        _off_time = get_absolute_time();
    }

    // call after off(): wait until the card has been off long enough, and turn it on
    void on()
    {
        sleep_until(delayed_by_ms(_off_time, OFF_MIN_MS));
        gpio_put(_pin_power_n, false);
        for (uint pin = 0; pin < NUM_BANK0_GPIOS; pin++) {
            if (!((_pin_mask >> pin) & 1u)) continue;
            gpio_set_dir(pin, GPIO_IN);
            if (pin == _pin_clk) {
                gpio_pull_down(pin);
            } else {
                gpio_pull_up(pin);
            }
        }
        sleep_ms(ON_WAIT_MS);
    }

private:
    static constexpr uint32_t OFF_MIN_MS = 2000;  // no discharge circuit on VDD of the card
    static constexpr uint32_t ON_WAIT_MS = 1000;  // time for the card to settle after power on (100 ms may be too short for High Speed)

    const uint _pin_power_n;
    const uint _pin_clk;
    const uint64_t _pin_mask;
    absolute_time_t _off_time = nil_time;
};
