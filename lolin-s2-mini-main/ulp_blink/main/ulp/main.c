/*
 * ULP-RISC-V program (ESP32-S2): blink LED on GPIO15 and exchange
 * full 32-bit words with the main CPU.
 *
 * Every global variable here is visible from the main CPU as ulp_<name>
 * (see generated ulp_main.h). Each one is a 32-bit word in RTC slow memory.
 * Unlike the old ULP-FSM (only the low 16 bits usable), ULP-RISC-V reads
 * and writes all 32 bits.
 */
#include <stdint.h>
#include "ulp_riscv_utils.h"
#include "ulp_riscv_gpio.h"
#include "soc/rtc_io_reg.h"

#define LED_GPIO        GPIO_NUM_15
#define MAGIC           0xC0DE5232u

/* ---- main CPU -> ULP ---- */
volatile uint32_t half_period_ms = 500;   /* blink speed, can change at runtime */
volatile uint32_t mbox_in  = 0;           /* 32-bit value to process            */
volatile uint32_t req_seq  = 0;           /* main bumps it after writing mbox_in */

/* ---- ULP -> main CPU ---- */
volatile uint32_t magic       = 0;        /* MAGIC once ULP is running          */
volatile uint32_t mbox_out    = 0;        /* ~mbox_in                            */
volatile uint32_t ack_seq     = 0;        /* = req_seq when mbox_out is ready    */
volatile uint32_t ccount      = 0;        /* ULP cycle counter (8.5 MHz, wraps)  */
volatile uint32_t rtc_gpio_in = 0;        /* raw 32-bit RTC_GPIO_IN register     */
volatile uint32_t led_state   = 0;
volatile uint32_t blink_count = 0;
volatile uint32_t stage       = 0;        /* 1 = main, 2 = GPIO ready, 3 = loop  */

int main(void)
{
    stage = 1;
    magic = MAGIC;

    ulp_riscv_gpio_init(LED_GPIO);
    ulp_riscv_gpio_output_enable(LED_GPIO);
    stage = 2;

    uint32_t t0 = ULP_RISCV_GET_CCOUNT();
    while (1) {
        uint32_t now = ULP_RISCV_GET_CCOUNT();
        ccount = now;
        rtc_gpio_in = REG_READ(RTC_GPIO_IN_REG);

        /* Mailbox: answer each new request with the bitwise inverse */
        uint32_t req = req_seq;
        if (req != ack_seq) {
            mbox_out = ~mbox_in;
            ack_seq = req;
        }

        /* Blink without blocking the mailbox */
        if ((uint32_t)(now - t0) >= half_period_ms * ULP_RISCV_CYCLES_PER_MS) {
            t0 = now;
            led_state ^= 1;
            ulp_riscv_gpio_output_level(LED_GPIO, (uint8_t)led_state);
            blink_count++;
            stage = 3;
        }
    }
    return 0;   /* never reached */
}
