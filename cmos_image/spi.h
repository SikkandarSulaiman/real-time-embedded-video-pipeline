#ifndef __APP_SPI_H__
#define __APP_SPI_H__

#include <stdint.h>

#include <zephyr/drivers/gpio.h>

typedef struct {
    const struct device *spi_dev;
    struct gpio_dt_spec slave_ready;
    struct gpio_dt_spec spi_cs;
    struct spi_config *p_spi_cfg;
} app_spi_master_t;

int app_spi_open(app_spi_master_t *hspim);
int app_spi_read(app_spi_master_t *hspim, uint8_t *rx_buf, uint32_t len, void *cb);
void app_spi_close(app_spi_master_t *hspim);

#endif /* __APP_SPI_H__ */
