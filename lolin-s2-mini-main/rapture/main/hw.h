/*
 * Hardware shared by the screen, the pins and the modules:
 *  - the I2C bus of the preset's i2c pin entry (screen + sensors on the same two
 *    wires). Everyone talks to it between hw_i2c_lock() / hw_i2c_unlock();
 *  - UART ports for the preset's uart pin entries: the first one gets UART1,
 *    the second one UART0 (S2: its boot messages also go there) / UART2 (S3).
 *    RTS / CTS pins: hardware flow control or RS-485 (RTS drives DE/RE);
 *  - the GPIO interrupt service, installed once.
 */
#pragma once
#include <stdbool.h>
#include "driver/i2c_master.h"
#include "driver/uart.h"
#include "cfg.h"

/* cfg.c: after the modules stopped, before the new pins are set up */
void hw_apply(const cfg_t *c);

i2c_master_bus_handle_t hw_i2c_bus(void);   /* NULL: no i2c pin entry */
uint32_t hw_i2c_generation(void);           /* changes when the bus is rebuilt */
void hw_i2c_lock(void);
void hw_i2c_unlock(void);
/* adds a device at addr (7 bit) and probes it; NULL if nothing answers */
i2c_master_dev_handle_t hw_i2c_add(uint8_t addr, uint32_t hz);
void hw_i2c_remove(i2c_master_dev_handle_t dev);
int hw_i2c_scan(uint8_t *found, int max);   /* addresses that answer */

/* uart pin entry index -> port, -1 if it is not a uart entry */
int hw_uart_port(const cfg_t *c, int pin);
/* opens the port of uart pin entry `pin` with its pins, baud, flow control /
 * RS-485 mode; baud 0 = the entry's own. Returns the port or -1. */
int hw_uart_open(const cfg_t *c, int pin, uint32_t baud, int rx_buf, int tx_buf);
void hw_uart_close(int port);

void hw_isr_service(void);
