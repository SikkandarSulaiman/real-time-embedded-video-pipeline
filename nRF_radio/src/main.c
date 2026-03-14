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
#define MAX_IMAGE_SIZE (128U * 1024U)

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

static int spi_recv_header(uint32_t *image_size_out)
{
	if (!image_size_out) {
		return -EINVAL;
	}

	uint8_t header[FRAME_SIZE_BYTES];
	int ret = spi_read_blocking(&hspim, header, FRAME_SIZE_BYTES, true);
	if (ret < 0) {
		LOG_ERR("SPI frame header read failed: %d", ret);
		return ret;
	}

	uint32_t image_size = ((uint32_t)header[0] << 16) |
			      ((uint32_t)header[1] << 8) |
			      (uint32_t)header[2];

	if ((image_size < 4U) || (image_size > MAX_IMAGE_SIZE)) {
		LOG_WRN("Invalid image size from SPI: %u", image_size);
		return -EINVAL;
	}

	*image_size_out = image_size;
	LOG_INF("Frame header: %u bytes", image_size);
	return 0;
}

static int spi_recv_chunk(uint8_t *chunk_buf, uint32_t chunk_len, uint32_t *actual_len)
{
	if (!chunk_buf || (chunk_len == 0U)) {
		return -EINVAL;
	}

	int ret = spi_read_blocking(&hspim, chunk_buf, chunk_len, false);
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

	int sock_fd = -1;
	uint32_t frame_count = 0U;

#ifdef TCP_TX_EN
	while (sock_fd < 0) {
		sock_fd = tcp_connect_blocking();
		if (sock_fd < 0) {
			k_sleep(K_MSEC(300));
		}
	}
#endif

	for (;;) {

		/* Step 1: Receive frame header to get image size */
		uint32_t image_size = 0U;
		ret = spi_recv_header(&image_size);
		if (ret < 0) {
			k_sleep(K_MSEC(5));
			continue;
		}

#ifdef TCP_TX_EN
		/* Step 2: Send header (image size) to TCP server */
		uint8_t header[FRAME_SIZE_BYTES];
		header[0] = (uint8_t)((image_size >> 16) & 0xFFU);
		header[1] = (uint8_t)((image_size >> 8) & 0xFFU);
		header[2] = (uint8_t)(image_size & 0xFFU);
		
		ret = send_all(sock_fd, header, FRAME_SIZE_BYTES);
		if (ret < 0) {
			LOG_WRN("TCP header send failed: %d, reconnecting", ret);
			close(sock_fd);
			sock_fd = -1;
			continue;
		}
#endif

		/* Step 3: Calculate number of chunks */
		uint32_t remaining = image_size;
		uint32_t chunk_idx = 0U;
		uint32_t chunks_received = 0U;
		uint32_t prev_chunk_size = 0U;
		
		/* Step 4: Loop through chunks - receive chunk N while sending chunk N-1 */
		while (remaining > 0U) {
			uint8_t rx_id = (uint8_t)(chunk_idx & 0x1U);
			uint8_t tx_id = rx_id ^ 0x1U;
			
			uint32_t this_chunk_size = (remaining > CHUNK_SIZE) ? CHUNK_SIZE : remaining;
			
			/* Receive current chunk into buffer[rx_id] */
			memset(pipe_buf[rx_id], 0xAA, CHUNK_SIZE);
			ret = spi_recv_chunk(pipe_buf[rx_id], this_chunk_size, NULL);
			if (ret < 0) {
				LOG_ERR("Chunk %u reception failed", chunk_idx);
				break;
			}
			
			chunks_received++;
			LOG_DBG("Chunk %u received: %u bytes", chunk_idx, this_chunk_size);
			
#ifdef TCP_TX_EN
			/* Send previous chunk from buffer[tx_id] (if not first chunk) */
			if (chunk_idx > 0U && prev_chunk_size > 0U) {
				ret = send_all(sock_fd, pipe_buf[tx_id], prev_chunk_size);
				if (ret < 0) {
					LOG_WRN("TCP chunk %u send failed: %d", chunk_idx - 1, ret);
					close(sock_fd);
					sock_fd = -1;
					break;
				}
				
				LOG_DBG("Chunk %u sent: %u bytes", chunk_idx - 1, prev_chunk_size);
			}
#endif
			
			prev_chunk_size = this_chunk_size;
			remaining -= this_chunk_size;
			chunk_idx++;
		}
		
		if (ret < 0) {
			LOG_WRN("Frame %u incomplete, skipping", frame_count);
			continue;
		}
		
#ifdef TCP_TX_EN
		/* Step 5: Send the last chunk (still in buffer) */
		if (chunks_received > 0U && prev_chunk_size > 0U) {
			uint8_t last_id = (uint8_t)((chunk_idx - 1U) & 0x1U);
			
			ret = send_all(sock_fd, pipe_buf[last_id], prev_chunk_size);
			if (ret < 0) {
				LOG_WRN("TCP last chunk send failed: %d", ret);
				close(sock_fd);
				sock_fd = -1;
				continue;
			}
			
			LOG_DBG("Last chunk %u sent: %u bytes", chunk_idx - 1, prev_chunk_size);
		}
#endif

		frame_count++;
		LOG_INF("Frame %u complete: %u bytes in %u chunks", frame_count, image_size, chunks_received);
		// k_sleep(K_MSEC(10));
	}
}
