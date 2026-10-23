#include <string.h>
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "soc/soc_caps.h"
#include "hw.h"
#include "ssd1306.h"

static const char *TAG = "hw";

static SemaphoreHandle_t s_i2c_lock;
static i2c_master_bus_handle_t s_bus;
static int s_sda = -1, s_scl = -1;
static uint32_t s_gen;

static bool s_uart_open[SOC_UART_NUM];

void hw_i2c_lock(void)
{
    if (!s_i2c_lock) s_i2c_lock = xSemaphoreCreateRecursiveMutex();
    xSemaphoreTakeRecursive(s_i2c_lock, portMAX_DELAY);
}

void hw_i2c_unlock(void) { xSemaphoreGiveRecursive(s_i2c_lock); }

i2c_master_bus_handle_t hw_i2c_bus(void) { return s_bus; }
uint32_t hw_i2c_generation(void) { return s_gen; }

static void apply_i2c(const cfg_t *c)
{
    int sda = -1, scl = -1;
    for (int i = 0; c && i < c->npins; i++) {
        if (c->pins[i].type == PIN_I2C) {
            sda = c->pins[i].gpio[0];
            scl = c->pins[i].gpio[1];
        }
    }
    if (sda == s_sda && scl == s_scl && (s_bus || sda < 0)) return;
    hw_i2c_lock();
    ssd1306_deinit();   /* the screen re-adds itself on the new bus */
    if (s_bus) {
        if (i2c_del_master_bus(s_bus) != ESP_OK) ESP_LOGW(TAG, "I2C bus still has devices");
        s_bus = NULL;
    }
    s_sda = sda;
    s_scl = scl;
    if (sda >= 0) {
        i2c_master_bus_config_t bc = {
            .i2c_port = I2C_NUM_0,
            .sda_io_num = sda,
            .scl_io_num = scl,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .flags.enable_internal_pullup = true,
        };
        if (i2c_new_master_bus(&bc, &s_bus) != ESP_OK) {
            ESP_LOGE(TAG, "I2C bus on SDA GPIO%d / SCL GPIO%d failed", sda, scl);
            s_bus = NULL;
        }
    }
    s_gen++;
    hw_i2c_unlock();
}

i2c_master_dev_handle_t hw_i2c_add(uint8_t addr, uint32_t hz)
{
    i2c_master_dev_handle_t dev = NULL;
    hw_i2c_lock();
    if (s_bus && i2c_master_probe(s_bus, addr, 50) == ESP_OK) {
        i2c_device_config_t dc = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = hz};
        if (i2c_master_bus_add_device(s_bus, &dc, &dev) != ESP_OK) dev = NULL;
    }
    hw_i2c_unlock();
    return dev;
}

void hw_i2c_remove(i2c_master_dev_handle_t dev)
{
    if (!dev) return;
    hw_i2c_lock();
    i2c_master_bus_rm_device(dev);
    hw_i2c_unlock();
}

int hw_i2c_scan(uint8_t *found, int max)
{
    int n = 0;
    hw_i2c_lock();
    for (int a = 0x08; s_bus && a < 0x78 && n < max; a++) {
        if (i2c_master_probe(s_bus, (uint16_t)a, 20) == ESP_OK) found[n++] = (uint8_t)a;
    }
    hw_i2c_unlock();
    return n;
}

/* ------------------------------------------------------------------ UART */

int hw_uart_port(const cfg_t *c, int pin)
{
    if (!c || pin < 0 || pin >= c->npins || c->pins[pin].type != PIN_UART) return -1;
    int nth = 0;
    for (int i = 0; i < pin; i++) nth += c->pins[i].type == PIN_UART;
#if SOC_UART_HP_NUM > 2
    static const int ports[] = {UART_NUM_1, UART_NUM_2};
#else
    static const int ports[] = {UART_NUM_1, UART_NUM_0};
#endif
    return nth < 2 ? ports[nth] : -1;
}

int hw_uart_open(const cfg_t *c, int pin, uint32_t baud, int rx_buf, int tx_buf)
{
    int port = hw_uart_port(c, pin);
    if (port < 0) return -1;
    const pin_cfg_t *p = &c->pins[pin];
    hw_uart_close(port);
    uart_hw_flowcontrol_t fc = UART_HW_FLOWCTRL_DISABLE;
    if (p->uart_mode == 1) {
        if (p->rts >= 0 && p->cts >= 0) fc = UART_HW_FLOWCTRL_CTS_RTS;
        else if (p->rts >= 0) fc = UART_HW_FLOWCTRL_RTS;
        else if (p->cts >= 0) fc = UART_HW_FLOWCTRL_CTS;
    }
    uart_config_t u = {
        .baud_rate = (int)(baud ? baud : p->baud),
        .data_bits = UART_DATA_8_BITS,
        .parity = p->parity == 1 ? UART_PARITY_EVEN : p->parity == 2 ? UART_PARITY_ODD : UART_PARITY_DISABLE,
        .stop_bits = p->stop2 ? UART_STOP_BITS_2 : UART_STOP_BITS_1,
        .flow_ctrl = fc,
        .rx_flow_ctrl_thresh = 100,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (rx_buf < 256) rx_buf = 256;
    if (tx_buf && tx_buf < 256) tx_buf = 256;
    if (uart_driver_install(port, rx_buf, tx_buf, 0, NULL, 0) != ESP_OK) return -1;
    uart_param_config(port, &u);
    uart_set_pin(port, p->gpio[0], p->gpio[1], p->rts >= 0 ? p->rts : UART_PIN_NO_CHANGE,
                 p->cts >= 0 ? p->cts : UART_PIN_NO_CHANGE);
    if (p->uart_mode == 2) uart_set_mode(port, UART_MODE_RS485_HALF_DUPLEX);   /* RTS = driver enable */
    s_uart_open[port] = true;
    ESP_LOGI(TAG, "UART%d: TX GPIO%d RX GPIO%d %u baud%s", port, p->gpio[0], p->gpio[1], (unsigned)u.baud_rate,
             p->uart_mode == 2 ? " RS-485" : fc ? " flow control" : "");
    return port;
}

void hw_uart_close(int port)
{
    if (port < 0 || port >= SOC_UART_NUM || !s_uart_open[port]) return;
    uart_driver_delete(port);
    s_uart_open[port] = false;
}

/* ------------------------------------------------------------------ misc */

void hw_isr_service(void)
{
    static bool done;
    if (!done) done = gpio_install_isr_service(0) == ESP_OK;
}

void hw_apply(const cfg_t *c)
{
    apply_i2c(c);
}
