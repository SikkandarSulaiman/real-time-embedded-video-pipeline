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
#define PIPE_BUF_SIZE (24U * 1024U)
#define PIPE_BUF_COUNT 2U
#define MAX_IMAGE_SIZE (PIPE_BUF_SIZE - FRAME_SIZE_BYTES)

#define SPI_OPERATION (SPI_WORD_SET(8) | SPI_TRANSFER_MSB)
#define SPI_FREQUENCY 8000000U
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

static __nocache uint8_t pipe_buf[PIPE_BUF_COUNT][PIPE_BUF_SIZE];

static inline void wait_for_slave_ready(struct app_spi_master *spi)
{
	while (gpio_pin_get_dt(&spi->slave_ready) > 0) {
		k_sleep(K_USEC(10));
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

static int spi_read_blocking(struct app_spi_master *spi, uint8_t *rx_buf, uint32_t len)
{
	if (!rx_buf || (len == 0U) || (len > PIPE_BUF_SIZE)) {
		return -EINVAL;
	}

	struct spi_buf rx_spi_buf = {.buf = rx_buf, .len = len};
	struct spi_buf_set rx_spi_buf_set = {.buffers = &rx_spi_buf, .count = 1U};

	wait_for_slave_ready(spi);
	int ret = spi_read(spi->spi_dev, &spi->spi_cfg, &rx_spi_buf_set);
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

	// int nodelay = 1;
	// (void)setsockopt(sock_fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));

	if (connect(sock_fd, (struct sockaddr *)&server, sizeof(server)) < 0) {
		int err = errno;
		LOG_WRN("TCP connect failed (%d), retrying...", err);
		close(sock_fd);
		return -err;
	}

	LOG_INF("TCP connected to %s:%d", CONFIG_APP_TCP_SERVER_IP, CONFIG_APP_TCP_SERVER_PORT);
	return sock_fd;
}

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

static int spi_recv_full_frame(uint8_t *frame_buf, uint16_t *frame_len_out)
{
	if (!frame_buf || !frame_len_out) {
		return -EINVAL;
	}

	int ret = spi_read_blocking(&hspim, frame_buf, FRAME_SIZE_BYTES);
	if (ret < 0) {
		LOG_ERR("SPI frame header read failed: %d", ret);
		return ret;
	}

	uint32_t image_size = ((uint32_t)frame_buf[0] << 16) |
			      ((uint32_t)frame_buf[1] << 8) |
			      (uint32_t)frame_buf[2];

	if ((image_size < 4U) || (image_size > MAX_IMAGE_SIZE)) {
		LOG_WRN("Invalid image size from SPI: %u", image_size);
		return -EINVAL;
	}
	LOG_INF("Read header: %u", image_size);

	ret = spi_read_blocking(&hspim, frame_buf + FRAME_SIZE_BYTES, image_size);
	if (ret < 0) {
		LOG_ERR("SPI frame payload read failed: %d", ret);
		return ret;
	}

	uint8_t *image_buf = frame_buf + FRAME_SIZE_BYTES;
	LOG_HEXDUMP_INF(image_buf, 10, "");
	LOG_HEXDUMP_INF(image_buf + image_size - 10, 10, "");

	*frame_len_out = (uint16_t)(FRAME_SIZE_BYTES + image_size);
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

	int sock_fd = -1;
	uint32_t frame_count = 0U;
	uint16_t frame_len[PIPE_BUF_COUNT] = {0U};

	for (;;) {
#ifdef TCP_TX_EN
		if (sock_fd < 0) {
			sock_fd = tcp_connect_blocking();
			if (sock_fd < 0) {
				k_sleep(K_MSEC(300));
				continue;
			}
		}
#endif

		uint8_t rx_id = (uint8_t)(frame_count & 0x1U);
		uint8_t tx_id = rx_id ^ 0x1U;

		memset(pipe_buf[rx_id], 0xAA, PIPE_BUF_SIZE);
		ret = spi_recv_full_frame(pipe_buf[rx_id], &frame_len[rx_id]);
		if (ret < 0) {
			k_sleep(K_MSEC(5));
			continue;
		}

#ifdef TCP_TX_EN
		if ((frame_count > 0U) && (frame_len[tx_id] > 0U)) {
			ret = send_all(sock_fd, pipe_buf[tx_id], frame_len[tx_id]);
			if (ret < 0) {
				LOG_WRN("TCP frame send failed: %d, reconnecting", ret);
				close(sock_fd);
				sock_fd = -1;
			}
		}
#endif

		LOG_INF("Frame %u captured (%u bytes incl header)", frame_count + 1U, frame_len[rx_id]);
		frame_count++;
		k_sleep(K_MSEC(50));
	}
}
