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

#define SPI_CMOS_HANDLE_CFG_INIT {  \
    .frequency = SPI_FREQUENCY, \
    .operation = SPI_OPERATION, \
    .slave = SPI_SLAVE, \
    .cs = { \
        .gpio = MY_SPI_MASTER_CS_DT_SPEC,   \
        .delay = SPI_DELAY, \
    },  \
}


LOG_MODULE_REGISTER(app_spim, LOG_LEVEL_INF);

typedef struct {
    const struct device *spi_dev;
    struct gpio_dt_spec slave_ready;
    const struct spi_config spi_cfg;
} app_spi_master_t;

typedef struct {
    uint8_t *buf;
    uint16_t len : 13; // 4KB max
    uint16_t read : 1; // 1: read, 0: write
    uint16_t handle : 2; // up to 4 handles
    struct k_sem *notify_sem;
} spi_comm_cmd_t;

K_MSGQ_DEFINE(spi_comm_cmds, sizeof(spi_comm_cmd_t), 8, 4);

static inline void wait_for_slave_ready(app_spi_master_t *p_spi_master);
static int spi_init_internal(app_spi_master_t *p_spi_master);
static int spi_read_internal(app_spi_master_t *hspim, uint8_t *rx_buf, uint32_t len, void *cb);
static int spi_write_internal(app_spi_master_t *hspim, uint8_t *tx_buf, uint32_t len, void *cb);
static void spi_deinit_internal(app_spi_master_t *hspim);

int app_spi_read_sync_sem(spi_handle_t hspim, uint8_t *rx_buf, uint16_t len, struct k_sem *rx_cplt_sem) {
    spi_comm_cmd_t spi_cmd = {
        .buf = rx_buf,
        .len = len,
        .read = 1U,
        .handle = hspim,
        .notify_sem = rx_cplt_sem
    };

    if (k_msgq_put(&spi_comm_cmds, &spi_cmd, K_NO_WAIT) != 0) {
        LOG_ERR("Failed to put SPI read command in message queue");
        return -EIO;
    }

    return 0;
}

int app_spi_write_sync_sem(spi_handle_t hspim, uint8_t *tx_buf, uint16_t len, struct k_sem *tx_cplt_sem) {
    spi_comm_cmd_t spi_cmd = {
        .buf = tx_buf,
        .len = len,
        .read = 0U,
        .handle = hspim,
        .notify_sem = tx_cplt_sem
    };

    if (k_msgq_put(&spi_comm_cmds, &spi_cmd, K_NO_WAIT) != 0) {
        LOG_ERR("Failed to put SPI write command in message queue");
        return -EIO;
    }

    return 0;
}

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

    return 0;
}

static int spi_init_internal(app_spi_master_t *p_spi_master) {
    int ret;
    struct gpio_dt_spec spi_ready = GPIO_DT_SPEC_GET(DT_ALIAS(spisig), gpios);

    p_spi_master->spi_dev = DEVICE_DT_GET(DT_NODELABEL(my_spi_master));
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

    if (!device_is_ready(p_spi_master->spi_dev)) {
        LOG_ERR("SPI master device not ready!");
        return -ENODEV;
    }

    LOG_DBG("SPI master initialized successfully");
    return 0;
}

uint8_t tx_buffer[4*1024U];
static int spi_read_internal(app_spi_master_t *hspim, uint8_t *rx_buf, uint32_t len, void *cb) {
    int err;
    struct spi_buf tx_spi_buf = {.buf = tx_buffer, .len = len};
    struct spi_buf_set tx_spi_buf_set = {.buffers = &tx_spi_buf, .count = 1U};
    struct spi_buf rx_spi_buf = {.buf = rx_buf, .len = len};
    struct spi_buf_set rx_spi_buf_set = {.buffers = &rx_spi_buf, .count = 1U};
    const struct spi_config *cfg = &hspim->spi_cfg;

    err = is_initialized(hspim);
    if (err < 0) {
        return err;
    }

    wait_for_slave_ready(hspim);
    if (cb) {
        err = spi_transceive_cb(hspim->spi_dev, cfg, &tx_spi_buf_set, &rx_spi_buf_set, (spi_callback_t)cb, NULL);
    } else {
        err = spi_read(hspim->spi_dev, cfg, &rx_spi_buf_set);
    }
    if (err < 0) {
        LOG_ERR("SPI Transceive error %d", err);
        return err;
    }

    return 0;
}

static int spi_write_internal(app_spi_master_t *hspim, uint8_t *tx_buf, uint32_t len, void *cb) {
    int err;
    struct spi_buf tx_spi_buf = {.buf = tx_buf, .len = len};
    struct spi_buf_set tx_spi_buf_set = {.buffers = &tx_spi_buf, .count = 1U};
    const struct spi_config *cfg = &hspim->spi_cfg;

    err = is_initialized(hspim);
    if (err < 0) {
        return err;
    }

    if (cb) {
        err = spi_transceive_cb(hspim->spi_dev, cfg, &tx_spi_buf_set, NULL, (spi_callback_t)cb, NULL);
    } else {
        err = spi_write(hspim->spi_dev, cfg, &tx_spi_buf_set);
    }
    if (err < 0) {
        LOG_ERR("SPI Write error %d", err);
        return err;
    }

    return 0;
}

static void spi_deinit_internal(app_spi_master_t *hspim) {
    if (hspim == NULL) {
        return;
    }

    LOG_DBG("SPI handle deinitialized");
}

static void spi_comm_main(void) {
    volatile int ret;
    spi_comm_cmd_t spi_cmd;
    app_spi_master_t hspim[] = {
        [SPI_CMOS_HANDLE] = {
            .spi_dev = DEVICE_DT_GET(DT_NODELABEL(my_spi_master)),
            .slave_ready = GPIO_DT_SPEC_GET(DT_ALIAS(spisig), gpios),
            .spi_cfg = SPI_CMOS_HANDLE_CFG_INIT,
        }
    };
    int num_handles = sizeof(hspim) / sizeof(hspim[0]);


    for (int i = 0; i < num_handles; i++) {
        ret = spi_init_internal(&hspim[i]);
        if (ret < 0) {
            LOG_ERR("Failed to open SPI master %d handle: %d", i, ret);
        }
    }

    while (1) {
        k_msgq_get(&spi_comm_cmds, &spi_cmd, K_FOREVER);
        if (NULL == spi_cmd.buf || 0 == spi_cmd.len || spi_cmd.handle >= num_handles) {
            LOG_ERR("Invalid SPI command");
            continue;
        }

        if (spi_cmd.read) {
            ret = spi_read_internal(&hspim[spi_cmd.handle], spi_cmd.buf, spi_cmd.len, NULL);
            if (spi_cmd.notify_sem) k_sem_give(spi_cmd.notify_sem);
            if (ret < 0) {
                LOG_ERR("SPI handle %d read failed: %d", spi_cmd.handle, ret);
            }
        } else {
            ret = spi_write_internal(&hspim[spi_cmd.handle], spi_cmd.buf, spi_cmd.len, NULL);
            if (spi_cmd.notify_sem) k_sem_give(spi_cmd.notify_sem);
            if (ret < 0) {
                LOG_ERR("SPI handle %d write failed: %d", spi_cmd.handle, ret);
            }
        }
    }

    for (int i = 0; i < num_handles; i++) {
        spi_deinit_internal(&hspim[i]);
    }
}

K_THREAD_DEFINE(spi_comm_thread, 1024, spi_comm_main, NULL, NULL, NULL, 0, 0, 0);

