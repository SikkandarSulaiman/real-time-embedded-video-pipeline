#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/sys/util.h>
#include "channel_api.h"

LOG_MODULE_REGISTER(spi_channel, LOG_LEVEL_INF);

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

struct spi_channel_state {
	struct k_msgq *q;
	channel_cmd_rx_cb_t rx_cb;
	void *rx_user;
};

struct spi_comm_cmd {
	uint8_t *buf;
	uint16_t len;
	uint8_t read;
	struct k_sem *notify_sem;
};

typedef struct {
	const struct device *spi_dev;
	struct gpio_dt_spec slave_ready;
	const struct spi_config spi_cfg;
} app_spi_master_t;

K_MSGQ_DEFINE(spi_chan_q, sizeof(struct chan_msg), 8, 4);
K_MSGQ_DEFINE(spi_comm_cmds, sizeof(struct spi_comm_cmd), 8, 4);

static struct spi_channel_state spi_state = {
	.q = &spi_chan_q,
	.rx_cb = NULL,
	.rx_user = NULL,
};

static app_spi_master_t hspim = {
	.spi_dev = DEVICE_DT_GET(DT_NODELABEL(my_spi_master)),
	.slave_ready = GPIO_DT_SPEC_GET(DT_ALIAS(spisig), gpios),
	.spi_cfg = SPI_CMOS_HANDLE_CFG_INIT,
};

static inline void wait_for_slave_ready(app_spi_master_t *p_spi_master)
{
	while (gpio_pin_get_dt(&p_spi_master->slave_ready)) {
		k_sleep(K_USEC(10));
	}
}

static int spi_init_internal(app_spi_master_t *p_spi_master)
{
	int ret;
	struct gpio_dt_spec spi_ready = GPIO_DT_SPEC_GET(DT_ALIAS(spisig), gpios);

	p_spi_master->spi_dev = DEVICE_DT_GET(DT_NODELABEL(my_spi_master));
	if (!device_is_ready(p_spi_master->spi_dev)) {
		LOG_ERR("SPI master device not ready!");
		return -ENODEV;
	}

	p_spi_master->slave_ready = spi_ready;
	if (!device_is_ready(p_spi_master->slave_ready.port)) {
		LOG_ERR("SPI Ready pin's GPIO port not ready");
		return -ENODEV;
	}
	ret = gpio_pin_configure_dt(&p_spi_master->slave_ready, GPIO_INPUT);
	if (ret < 0) {
		LOG_ERR("Failed to configure SPI Ready GPIO pin");
		return ret;
	}

	LOG_DBG("SPI master initialized successfully");
	return 0;
}

static int spi_read_internal(app_spi_master_t *h, uint8_t *rx_buf, uint32_t len)
{
	static uint8_t tx_dummy[4 * 1024U];
	struct spi_buf tx_spi_buf = {.buf = tx_dummy, .len = len};
	struct spi_buf_set tx_spi_buf_set = {.buffers = &tx_spi_buf, .count = 1U};
	struct spi_buf rx_spi_buf = {.buf = rx_buf, .len = len};
	struct spi_buf_set rx_spi_buf_set = {.buffers = &rx_spi_buf, .count = 1U};
	const struct spi_config *cfg = &h->spi_cfg;

	wait_for_slave_ready(h);
	return spi_transceive(h->spi_dev, cfg, &tx_spi_buf_set, &rx_spi_buf_set);
}

static int spi_write_internal(app_spi_master_t *h, uint8_t *tx_buf, uint32_t len)
{
	struct spi_buf tx_spi_buf = {.buf = tx_buf, .len = len};
	struct spi_buf_set tx_spi_buf_set = {.buffers = &tx_spi_buf, .count = 1U};
	const struct spi_config *cfg = &h->spi_cfg;

	wait_for_slave_ready(h);
	return spi_write(h->spi_dev, cfg, &tx_spi_buf_set);
}

static void spi_exec_thread(void *, void *, void *)
{
	int ret;
	struct spi_comm_cmd cmd;

	ret = spi_init_internal(&hspim);
	if (ret < 0) {
		LOG_ERR("Failed to init SPI handle: %d", ret);
	}

	for (;;) {
		k_msgq_get(&spi_comm_cmds, &cmd, K_FOREVER);
		if (cmd.buf == NULL || cmd.len == 0) {
			LOG_ERR("Invalid SPI command");
			continue;
		}
		if (cmd.read) {
			ret = spi_read_internal(&hspim, cmd.buf, cmd.len);
		} else {
			ret = spi_write_internal(&hspim, cmd.buf, cmd.len);
		}
		if (ret < 0) {
			LOG_ERR("SPI %s failed: %d", cmd.read ? "read" : "write", ret);
		}
		if (cmd.notify_sem) {
			k_sem_give(cmd.notify_sem);
		}
	}
}

static int spi_channel_send(void *ctx, struct chan_msg *msg)
{
	struct spi_channel_state *s = ctx;
	if (!msg || !msg->buf || msg->len == 0) {
		return -EINVAL;
	}
	
	/* Initialize status */
	atomic_set(&msg->status, CHAN_MSG_PENDING);
	
	return k_msgq_put(s->q, msg, K_NO_WAIT);
}

static int spi_channel_read(void *ctx, uint8_t *buf, uint16_t len,
		    enum channel_payload_type type, uint8_t priority)
{
	ARG_UNUSED(ctx);
	ARG_UNUSED(type);
	ARG_UNUSED(priority);
	static K_SEM_DEFINE(rx_cplt_sem, 0, 1);
	struct spi_comm_cmd cmd = {
		.buf = buf,
		.len = len,
		.read = 1U,
		.notify_sem = &rx_cplt_sem,
	};
	if (k_msgq_put(&spi_comm_cmds, &cmd, K_NO_WAIT) != 0) {
		return -EIO;
	}
	k_sem_take(&rx_cplt_sem, K_FOREVER);
	return 0;
}

static void spi_register_cmd_rx(void *ctx, channel_cmd_rx_cb_t cb, void *user)
{
	struct spi_channel_state *s = ctx;
	s->rx_cb = cb;
	s->rx_user = user;
}

static void spi_channel_thread(void *, void *, void *)
{
	struct chan_msg msg;
	uint8_t cmd_buf[16];

	for (;;) {
		if (k_msgq_get(spi_state.q, &msg, K_NO_WAIT) == 0) {
			if (msg.buf && msg.len) {
				atomic_set(&msg.status, CHAN_MSG_SENDING);
				
				int ret = spi_write_internal(&hspim, (uint8_t *)msg.buf, msg.len);
				if (ret < 0) {
					LOG_ERR("spi channel write failed: %d", ret);
					atomic_set(&msg.status, CHAN_MSG_FAILED);
				} else {
					LOG_INF("spi sent %u bytes", msg.len);
					atomic_set(&msg.status, CHAN_MSG_COMPLETE);
					
					/* Notify if callback or semaphore set */
					if (msg.send_cb != NULL) {
						msg.send_cb(&msg, CHAN_MSG_COMPLETE);
					}
					if (msg.send_done != NULL) {
						k_sem_give(msg.send_done);
					}
				}
			}
		} else {
			/* Poll for inbound commands when ready pin indicates data */
			if (spi_state.rx_cb && (gpio_pin_get_dt(&hspim.slave_ready) == 0)) {
				if (spi_read_internal(&hspim, cmd_buf, sizeof(cmd_buf)) == 0) {
					spi_state.rx_cb(CH_SPI, cmd_buf, sizeof(cmd_buf), spi_state.rx_user);
				}
			}
			k_sleep(K_USEC(100));
		}
	}
}

static const struct channel_ops spi_ops = {
	.send = spi_channel_send,
	.read = spi_channel_read,
	.register_cmd_rx = spi_register_cmd_rx,
};

struct channel spi_channel = {
	.kind = CH_SPI,
	.caps = CAP_IMG_TX | CAP_IMG_RX | CAP_CMD_TX | CAP_CMD_RX,
	.ops = &spi_ops,
	.ctx = &spi_state,
};

// K_THREAD_DEFINE(spi_channel_thread_id, 2048, spi_channel_thread, NULL, NULL, NULL,
// 		K_PRIO_PREEMPT(K_LOWEST_APPLICATION_THREAD_PRIO), 0, 0);

// K_THREAD_DEFINE(spi_exec_thread_id, 1024, spi_exec_thread, NULL, NULL, NULL,
// 		K_PRIO_PREEMPT(K_LOWEST_APPLICATION_THREAD_PRIO), 0, 0);
