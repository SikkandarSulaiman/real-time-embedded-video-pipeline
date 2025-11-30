#ifndef __APP_SPI_H__
#define __APP_SPI_H__

#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>

typedef enum {
    SPI_CMOS_HANDLE,
    MAX_SPI_HANDLES
} spi_handle_t;

int app_spi_read_async_sem(spi_handle_t hspim, uint8_t *rx_buf, uint16_t len, struct k_sem *rx_cplt_sem);
int app_spi_write_async_sem(spi_handle_t hspim, uint8_t *tx_buf, uint16_t len, struct k_sem *tx_cplt_sem);

#endif /* __APP_SPI_H__ */
