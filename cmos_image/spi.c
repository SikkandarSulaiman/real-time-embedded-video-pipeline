#include "spi.h"

#include <zephyr/kernel.h>
#include <zephyr/types.h>
#include <zephyr/logging/log.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>

#define SPI_OPERATION (SPI_WORD_SET(8) | SPI_TRANSFER_MSB)
#define SPI_FREQUENCY 8000000
#define SPI_SLAVE 0
#define SPI_DELAY 0
#define MY_SPI_MASTER DEVICE_DT_GET(DT_NODELABEL(my_spi_master))
#define MY_SPI_MASTER_CS_DT_SPEC SPI_CS_GPIOS_DT_SPEC_GET(DT_NODELABEL(stm32))

LOG_MODULE_REGISTER(app_spim, LOG_LEVEL_INF);

static inline void wait_for_slave_ready(app_spi_master_t *p_spi_master) {
    while (gpio_pin_get_dt(&p_spi_master->slave_ready)) {
        k_sleep(K_USEC(10)); // Sleep to avoid busy-waiting
    }
}

static int is_initialized(app_spi_master_t *p_spi_master) {
    if (p_spi_master->spi_dev == NULL) {
        LOG_ERR("SPI device is not initialized");
        return -ENODEV;
    }
    if (p_spi_master->slave_ready.port == NULL) {
        LOG_ERR("SPI Ready GPIO is not initialized");
        return -ENODEV;
    }
    if (p_spi_master->p_spi_cfg == NULL) {
        LOG_ERR("SPI config is not initialized");
        return -ENODEV;
    }

    return 0;
}

int app_spi_open(app_spi_master_t *p_spi_master) {
    int ret;
    const struct device *spi_dev = DEVICE_DT_GET(DT_NODELABEL(my_spi_master));
    struct gpio_dt_spec spi_ready = GPIO_DT_SPEC_GET(DT_ALIAS(spisig), gpios);
    struct gpio_dt_spec spi_cs = MY_SPI_MASTER_CS_DT_SPEC;

    p_spi_master->spi_dev = spi_dev;
    if (!device_is_ready(p_spi_master->spi_dev)) {
        LOG_ERR("SPI master device not ready!");
        k_free(p_spi_master);
        return -ENODEV;
    }

    p_spi_master->slave_ready = spi_ready;
    if (!device_is_ready(p_spi_master->slave_ready.port)) {
        LOG_ERR("SPI Ready pin's GPIO port not ready");
        k_free(p_spi_master);
        return -ENODEV;
    }
    ret = gpio_pin_configure_dt(&p_spi_master->slave_ready, GPIO_INPUT);
    if (ret < 0) {
        LOG_ERR("Failed to configure SPI Ready GPIO pin");
        k_free(p_spi_master);
        return ret;
    }

    p_spi_master->p_spi_cfg = k_malloc(sizeof(struct spi_config));
    if (p_spi_master->p_spi_cfg == NULL) {
        LOG_ERR("Failed to allocate memory for SPI config");
        k_free(p_spi_master);
        return -ENOMEM;
    }
    
    p_spi_master->p_spi_cfg->operation = SPI_OPERATION;
    p_spi_master->p_spi_cfg->frequency = SPI_FREQUENCY;
    p_spi_master->p_spi_cfg->slave = SPI_SLAVE;
    p_spi_master->p_spi_cfg->cs.gpio = spi_cs;
    p_spi_master->p_spi_cfg->cs.delay = SPI_DELAY;
    
    if (!device_is_ready(p_spi_master->spi_dev)) {
        LOG_ERR("SPI master device not ready!");
        return -ENODEV;
    }

    LOG_DBG("SPI master initialized successfully");
    return 0;
}

uint8_t tx_buffer[4*1024U];
int app_spi_read(app_spi_master_t *hspim, uint8_t *rx_buf, uint32_t len, void *cb) {
    int err;
    struct spi_buf tx_spi_buf = {.buf = tx_buffer, .len = len};
    struct spi_buf_set tx_spi_buf_set = {.buffers = &tx_spi_buf, .count = 1U};
    struct spi_buf rx_spi_buf = {.buf = rx_buf, .len = len};
    struct spi_buf_set rx_spi_buf_set = {.buffers = &rx_spi_buf, .count = 1U};

    err = is_initialized(hspim);
    if (err < 0) {
        return err;
    }

    // wait_for_slave_ready(hspim);
    if (cb) {
        err = spi_transceive_cb(hspim->spi_dev, hspim->p_spi_cfg, &tx_spi_buf_set, &rx_spi_buf_set, (spi_callback_t)cb, NULL);
    } else {
        err = spi_read(hspim->spi_dev, hspim->p_spi_cfg, &rx_spi_buf_set);
    }
    if (err < 0) {
        LOG_ERR("SPI Transceive error %d", err);
        return err;
    }

    return 0;
}

void app_spi_close(app_spi_master_t *hspim) {
    if (hspim == NULL) {
        return;
    }

    if (hspim) {
        if (hspim->p_spi_cfg) {
            k_free(hspim->p_spi_cfg);
        }
        k_free(hspim);
    }

    LOG_DBG("SPI image deinitialized");
}

