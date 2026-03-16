/*
 * Simple SPI->TCP pipeline in main thread:
 * - Receives Nth frame (header + image) into ping-pong buffer
 * - Transmits (N-1)th frame to TCP server
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/linker/section_tags.h>
#include <zephyr/net/socket.h>
#include <zephyr/sys/barrier.h>
#include <string.h>
#include <errno.h>

#if defined(CLOCK_FEATURE_HFCLK_DIVIDE_PRESENT) || NRF_CLOCK_HAS_HFCLK192M
#include <nrfx_clock.h>
#endif

#include "wifi_manager.h"

LOG_MODULE_REGISTER(app_main, LOG_LEVEL_INF);
#define TCP_TX_EN

#define FRAME_SIZE_BYTES 3U
#define CHUNK_SIZE (4U * 1024U)
#define PIPE_BUF_COUNT 2U
#define MAX_IMAGE_SIZE (48U * 1024U)

#define SPI_OPERATION (SPI_WORD_SET(8) | SPI_TRANSFER_MSB)
#define SPI_FREQUENCY 16000000U
#define SPI_SLAVE 0U
#define SPI_DELAY 0U

#define MY_SPI_MASTER DEVICE_DT_GET(DT_NODELABEL(my_spi_master))
#define MY_SPI_MASTER_CS_DT_SPEC SPI_CS_GPIOS_DT_SPEC_GET(DT_NODELABEL(stm32))

struct app_spi_master {
	const struct device *spi_dev;
	struct gpio_dt_spec slave_ready;
	struct spi_config spi_cfg;
};

static struct app_spi_master hspim = {
	.spi_dev = MY_SPI_MASTER,
	.slave_ready = GPIO_DT_SPEC_GET(DT_ALIAS(spisig), gpios),
	.spi_cfg = {
		.frequency = SPI_FREQUENCY,
		.operation = SPI_OPERATION,
		.slave = SPI_SLAVE,
		.cs = {
			.gpio = MY_SPI_MASTER_CS_DT_SPEC,
			.delay = SPI_DELAY,
		},
	},
};

static __nocache uint8_t pipe_buf[PIPE_BUF_COUNT][CHUNK_SIZE];

static inline void wait_for_slave_ready(struct app_spi_master *spi)
{
	while (gpio_pin_get_dt(&spi->slave_ready) > 0) {
		k_sleep(K_USEC(1));
	}
}

static int spi_master_init(struct app_spi_master *spi)
{
	if (!device_is_ready(spi->spi_dev)) {
		LOG_ERR("SPI master device not ready");
		return -ENODEV;
	}

	if (!device_is_ready(spi->slave_ready.port)) {
		LOG_ERR("SPI ready GPIO port not ready");
		return -ENODEV;
	}

	int ret = gpio_pin_configure_dt(&spi->slave_ready, GPIO_INPUT);
	if (ret < 0) {
		LOG_ERR("Failed to configure SPI ready pin: %d", ret);
		return ret;
	}

	return 0;
}

static int spi_read_blocking(struct app_spi_master *spi, uint8_t *rx_buf, uint32_t len, bool wait_for_ready)
{
	if (!rx_buf || (len == 0U) || (len > CHUNK_SIZE)) {
		return -EINVAL;
	}

	struct spi_buf rx_spi_buf = {.buf = rx_buf, .len = len};
	struct spi_buf_set rx_spi_buf_set = {.buffers = &rx_spi_buf, .count = 1U};

	if (wait_for_ready) {
		wait_for_slave_ready(spi);
	}
	int ret = spi_read(spi->spi_dev, &spi->spi_cfg, &rx_spi_buf_set);
	if (ret != 0) {
		LOG_ERR("SPI read failed %d", ret);
	}
	return ret;
}

static int tcp_connect_blocking(void)
{
	struct sockaddr_in server = {
		.sin_family = AF_INET,
		.sin_port = htons(CONFIG_APP_TCP_SERVER_PORT),
	};

	if (inet_pton(AF_INET, CONFIG_APP_TCP_SERVER_IP, &server.sin_addr) <= 0) {
		LOG_ERR("Invalid TCP server IP: %s", CONFIG_APP_TCP_SERVER_IP);
		return -EINVAL;
	}

	int sock_fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (sock_fd < 0) {
		LOG_ERR("Socket create failed: %d", errno);
		return -errno;
	}

	if (connect(sock_fd, (struct sockaddr *)&server, sizeof(server)) < 0) {
		int err = errno;
		LOG_WRN("TCP connect to %s:%d failed (%d), retrying...", CONFIG_APP_TCP_SERVER_IP, CONFIG_APP_TCP_SERVER_PORT, err);
		close(sock_fd);
		return -err;
	}

	LOG_INF("TCP connected to %s:%d", CONFIG_APP_TCP_SERVER_IP, CONFIG_APP_TCP_SERVER_PORT);
	return sock_fd;
}

#ifdef TCP_TX_EN
static int ensure_tcp_connected(int *sock_fd)
{
	if (!sock_fd) {
		return -EINVAL;
	}

	if (*sock_fd >= 0) {
		return 0;
	}

	while (*sock_fd < 0) {
		*sock_fd = tcp_connect_blocking();
		if (*sock_fd < 0) {
			k_sleep(K_MSEC(300));
		}
	}

	return 0;
}
#endif

static int send_all(int sock_fd, const uint8_t *buf, uint32_t len)
{
	uint32_t sent_total = 0U;

	while (sent_total < len) {
		ssize_t sent = send(sock_fd, buf + sent_total, len - sent_total, 0);
		if (sent <= 0) {
			return -(errno ? errno : EIO);
		}
		sent_total += (uint32_t)sent;
	}

	return 0;
}

static int parse_header(uint8_t *header, uint32_t *image_size_out)
{
	if (!image_size_out) {
		return -EINVAL;
	}

	uint32_t image_size = ((uint32_t)header[0] << 16) | ((uint32_t)header[1] << 8) | (uint32_t)header[2];
	if ((image_size < 4U) || (image_size > MAX_IMAGE_SIZE)) {
		LOG_WRN("Invalid image size from SPI: %u", image_size);
		return -EINVAL;
	}

	*image_size_out = image_size;
	// LOG_INF("Frame header: %u bytes", image_size);
	return 0;
}

static int spi_recv_chunk(uint8_t *chunk_buf, uint32_t chunk_len, uint32_t *actual_len, bool wait_for_ready)
{
	if (!chunk_buf || (chunk_len == 0U)) {
		return -EINVAL;
	}

	int ret = spi_read_blocking(&hspim, chunk_buf, chunk_len, wait_for_ready);
	if (ret < 0) {
		LOG_ERR("SPI chunk read failed: %d", ret);
		return ret;
	}

	if (actual_len) {
		*actual_len = chunk_len;
	}
	return 0;
}

int main(void)
{
#if defined(CLOCK_FEATURE_HFCLK_DIVIDE_PRESENT) || NRF_CLOCK_HAS_HFCLK192M
	nrfx_clock_divider_set(NRF_CLOCK_DOMAIN_HFCLK, NRF_CLOCK_HFCLK_DIV_1);
#endif

	LOG_INF("Starting %s (simple SPI->TCP pipeline)", CONFIG_BOARD);
	k_sleep(K_SECONDS(1));

#ifdef TCP_TX_EN
	(void)wifi_manager_init();

	while (!wifi_manager_is_up()) {
		int ret = wifi_manager_request_up();
		if (ret < 0 && ret != -EALREADY) {
			LOG_WRN("WiFi request failed: %d", ret);
			k_sleep(K_SECONDS(1));
			continue;
		}

		if (wait_for_wifi_up(K_SECONDS(30)) != 0) {
			LOG_WRN("Waiting for WiFi IP timed out, retrying...");
		}
	}
#endif

	int ret = spi_master_init(&hspim);
	if (ret < 0) {
		LOG_ERR("SPI init failed: %d", ret);
		return ret;
	}


#ifdef TCP_TX_EN
	int sock_fd = -1;
#endif
	uint32_t frame_count = 0U;

#ifdef TCP_TX_EN
	while (sock_fd < 0) {
		sock_fd = tcp_connect_blocking();
		if (sock_fd < 0) {
			k_sleep(K_MSEC(300));
		}
	}
#endif

	uint32_t image_size = 0U;
	uint32_t rx_size = 0U;
	uint32_t prev_rx_size = 0U;
	uint32_t rx_remaining = 0U;
	uint8_t loop_counter = 0U;

	int rx_time_ms = 0;
	int tx_time_ms = 0;

	/* Prime pipeline before entering main loop. */
	ret = spi_recv_chunk(pipe_buf[1], FRAME_SIZE_BYTES, NULL, true);
	if (ret == 0) {
		ret = parse_header(pipe_buf[1], &image_size);
		if (ret == 0) {
			rx_remaining = image_size;
			prev_rx_size = FRAME_SIZE_BYTES;
		}
	} else {
		LOG_ERR("Frame header read failed: %d", ret);
	}

	for (;;) {
		uint8_t *rx_buf = pipe_buf[loop_counter % PIPE_BUF_COUNT];
		uint8_t *tx_buf = pipe_buf[(loop_counter - 1U) % PIPE_BUF_COUNT];

		rx_time_ms = k_uptime_get_32();
		uint32_t chunk_size = (rx_remaining > CHUNK_SIZE) ? CHUNK_SIZE : rx_remaining;
		ret = spi_recv_chunk(rx_buf, chunk_size, NULL, false);
		if (ret == 0) {
			rx_size = chunk_size;
			rx_remaining -= chunk_size;
			LOG_DBG("Received chunk: %u bytes, remaining: %u bytes", chunk_size, rx_remaining);
			if (rx_remaining == 0U) {
				frame_count++;
				// LOG_INF("Frame %d complete: %u bytes in %u chunks", frame_count, image_size, (image_size + CHUNK_SIZE - 1U) / CHUNK_SIZE);
				/* Receive next frame's header if this is the last chunk */
				k_sleep(K_USEC(10));  /* Small delay to allow slave to release the READY pin */
				ret = spi_recv_chunk(rx_buf + chunk_size, FRAME_SIZE_BYTES, NULL, true);
				if (ret == 0) {
					ret = parse_header(rx_buf + chunk_size, &image_size);
					if (ret == 0) {
						rx_remaining = image_size;
						rx_size = chunk_size + FRAME_SIZE_BYTES;
					}
				} else {
					LOG_ERR("Frame header read failed: %d", ret);
				}
			}
		} else {
			LOG_ERR("SPI chunk read failed: %d", ret);
		}
		rx_time_ms = k_uptime_get_32() - rx_time_ms;

#ifdef TCP_TX_EN
		tx_time_ms = k_uptime_get_32();
		if (ensure_tcp_connected(&sock_fd) == 0) {
			ret = send_all(sock_fd, tx_buf, prev_rx_size);
			if (ret < 0) {
				LOG_ERR("TCP send failed: %d", ret);
				close(sock_fd);
				sock_fd = -1;
			} else {
				// LOG_INF("Sent data: %u bytes", prev_rx_size);
			}
		}
		tx_time_ms = k_uptime_get_32() - tx_time_ms;
#endif

		LOG_INF("Frame %u: RX %u bytes in %d ms, TX %u bytes in %d ms", frame_count, rx_size, rx_time_ms, prev_rx_size, tx_time_ms);

		prev_rx_size = rx_size;
		loop_counter++;
	}
}
