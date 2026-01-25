/*
 * WiFi + TCP + SPI test with double buffering
 * Architecture: Master thread coordinates SPI RX and TCP TX threads
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/socket.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/wifi_mgmt.h>
#include <zephyr/net/net_event.h>
#include <zephyr/sys/util.h>
#include <net/wifi_mgmt_ext.h>
#include <zephyr/net/wifi.h>

#if defined(CLOCK_FEATURE_HFCLK_DIVIDE_PRESENT) || NRF_CLOCK_HAS_HFCLK192M
#include <nrfx_clock.h>
#endif

LOG_MODULE_REGISTER(app_main, LOG_LEVEL_DBG);

/* Enable/Disable WiFi and TCP (0=disabled for SPI testing, 1=enabled) */
#define ENABLE_WIFI_TCP 0

/* SPI Configuration */
#define SPI_NODE DT_NODELABEL(stm32)
#define SPI_OPERATION (SPI_WORD_SET(8) | SPI_TRANSFER_MSB | SPI_OP_MODE_MASTER)
#define SPI_CS_DELAY_US 0
#define SPI_FREQUENCY DT_PROP(SPI_NODE, spi_max_frequency)  /* Use devicetree value (32MHz) */

/* SPI ready GPIO (P0.30) - polling only, no interrupts */
#define SPI_READY_NODE DT_ALIAS(spisig)
#if !DT_NODE_HAS_STATUS(SPI_READY_NODE, okay)
#error "SPI ready GPIO alias 'spisig' not defined in devicetree"
#endif

/* Event flags for thread coordination */
#define EVT_SPI_START    BIT(0)
#define EVT_SPI_DONE     BIT(1)
#define EVT_TCP_START    BIT(2)
#define EVT_TCP_DONE     BIT(3)

/* Double buffer for simultaneous RX/TX */
#define BUFFER_SIZE 20480
#define BUFFER_COUNT 2
static uint8_t __aligned(4) data_buffer[BUFFER_COUNT][BUFFER_SIZE];
#define CHUNK_SIZE 4096

/* Pointers to buffers currently being used by workers */
static volatile uint8_t *current_spi_rx_buf = NULL;
static volatile uint8_t *current_tcp_tx_buf = NULL;
static volatile uint32_t current_tcp_size = 0;

/* Event flags and GPIO */
static struct k_event master_event;
static const struct gpio_dt_spec spi_ready = GPIO_DT_SPEC_GET(SPI_READY_NODE, gpios);

/* Global SPI device spec */
static const struct spi_dt_spec spi_dev = SPI_DT_SPEC_GET(SPI_NODE, SPI_OPERATION, SPI_CS_DELAY_US);

#if ENABLE_WIFI_TCP
/* WiFi connection tracking */
static struct k_sem wifi_connected_sem;
static struct net_mgmt_event_callback wifi_cb;
static struct net_mgmt_event_callback net_cb;
static int global_tcp_fd = -1;

static void wifi_mgmt_event_handler(struct net_mgmt_event_callback *cb,
                                     uint32_t mgmt_event, struct net_if *iface)
{
	if (mgmt_event == NET_EVENT_WIFI_CONNECT_RESULT) {
		LOG_INF("WiFi connected");
	} else if (mgmt_event == NET_EVENT_WIFI_DISCONNECT_RESULT) {
		LOG_INF("WiFi disconnected");
	}
}

static void net_mgmt_event_handler(struct net_mgmt_event_callback *cb,
                                    uint32_t mgmt_event, struct net_if *iface)
{
	if (mgmt_event == NET_EVENT_IPV4_DHCP_BOUND) {
		LOG_INF("DHCP bound");
		k_sem_give(&wifi_connected_sem);
	}
}

static int tcp_send_all(int fd, const uint8_t *data, size_t len)
{
	size_t offset = 0;

	while (offset < len) {
		int sent = send(fd, data + offset, len - offset, 0);

		if (sent < 0) {
			return -errno;
		}

		offset += (size_t)sent;
	}

	return 0;
}
#endif /* ENABLE_WIFI_TCP */

int main(void)
{
	int ret;
	uint32_t cycle_num = 0;
	uint32_t flags, expected_flags;
	uint64_t cycle_start, cycle_time;

#if ENABLE_WIFI_TCP
	struct net_if *iface;
	struct wifi_connect_req_params cnx_params = {0};
#endif

#if defined(CLOCK_FEATURE_HFCLK_DIVIDE_PRESENT) || NRF_CLOCK_HAS_HFCLK192M
	nrfx_clock_divider_set(NRF_CLOCK_DOMAIN_HFCLK, NRF_CLOCK_HFCLK_DIV_1);
#endif

	LOG_INF("=== Master Thread Init (WiFi/TCP: %s) ===", ENABLE_WIFI_TCP ? "ENABLED" : "DISABLED");

	/* Initialize event flags */
	k_event_init(&master_event);

	/* Initialize SPI */
	if (!spi_is_ready_dt(&spi_dev)) {
		LOG_ERR("SPI device not ready");
		return -1;
	}
	LOG_INF("SPI initialized @ %u Hz", SPI_FREQUENCY);

	/* Initialize SPI ready GPIO - polling only */
	if (!gpio_is_ready_dt(&spi_ready)) {
		LOG_ERR("SPI ready GPIO not ready");
		return -1;
	}

	ret = gpio_pin_configure_dt(&spi_ready, GPIO_INPUT);
	if (ret != 0) {
		LOG_ERR("SPI ready GPIO config failed: %d", ret);
		return -1;
	}
	LOG_INF("SPI ready GPIO configured (polling mode)");

#if ENABLE_WIFI_TCP
	/* Initialize WiFi */
	k_sem_init(&wifi_connected_sem, 0, 1);
	
	k_sleep(K_SECONDS(2)); /* Wait for WPA supplicant */

	net_mgmt_init_event_callback(&wifi_cb, wifi_mgmt_event_handler,
	                             NET_EVENT_WIFI_CONNECT_RESULT | NET_EVENT_WIFI_DISCONNECT_RESULT);
	net_mgmt_add_event_callback(&wifi_cb);

	net_mgmt_init_event_callback(&net_cb, net_mgmt_event_handler,
	                             NET_EVENT_IPV4_DHCP_BOUND);
	net_mgmt_add_event_callback(&net_cb);

	iface = net_if_get_first_wifi();
	if (!iface) {
		LOG_ERR("No WiFi interface");
		return -1;
	}

	/* Connect to WiFi */
	cnx_params.ssid = CONFIG_WIFI_CREDENTIALS_STATIC_SSID;
	cnx_params.ssid_length = strlen(CONFIG_WIFI_CREDENTIALS_STATIC_SSID);
	cnx_params.psk = CONFIG_WIFI_CREDENTIALS_STATIC_PASSWORD;
	cnx_params.psk_length = strlen(CONFIG_WIFI_CREDENTIALS_STATIC_PASSWORD);
	cnx_params.channel = WIFI_CHANNEL_ANY;
	// cnx_params.band = WIFI_FREQ_BAND_5_GHZ;  /* Force 5GHz band */
	cnx_params.security = WIFI_SECURITY_TYPE_PSK;
	cnx_params.mfp = WIFI_MFP_OPTIONAL;
	cnx_params.timeout = SYS_FOREVER_MS;

	LOG_INF("Connecting to WiFi SSID: %s", cnx_params.ssid);
	ret = net_mgmt(NET_REQUEST_WIFI_CONNECT, iface, &cnx_params, sizeof(cnx_params));
	if (ret < 0) {
		LOG_ERR("WiFi connect failed: %d", ret);
		return -1;
	}

	/* Wait for DHCP */
	k_sem_take(&wifi_connected_sem, K_FOREVER);
	LOG_INF("WiFi connected with IP!");

	/* Connect to TCP server */
	LOG_INF("Connecting to TCP %s:%d...", CONFIG_APP_TCP_SERVER_IP, CONFIG_APP_TCP_SERVER_PORT);
	
	while (global_tcp_fd < 0) {
		struct sockaddr_in server = {
			.sin_family = AF_INET,
			.sin_port = htons(CONFIG_APP_TCP_SERVER_PORT),
		};
		
		if (inet_pton(AF_INET, CONFIG_APP_TCP_SERVER_IP, &server.sin_addr) <= 0) {
			LOG_ERR("Invalid server IP");
			k_sleep(K_SECONDS(2));
			continue;
		}
		
		global_tcp_fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (global_tcp_fd < 0) {
			LOG_ERR("Socket create failed (%d)", errno);
			k_sleep(K_SECONDS(2));
			continue;
		}

		/* Optimize TCP for low latency */
		int nodelay = 1;
		if (setsockopt(global_tcp_fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay)) < 0) {
			LOG_WRN("Failed to set TCP_NODELAY (%d)", errno);
		}

		/* Increase send buffer to 64KB for better throughput */
		int sndbuf = 65536;
		if (setsockopt(global_tcp_fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf)) < 0) {
			LOG_WRN("Failed to set SO_SNDBUF (%d)", errno);
		}
		
		if (connect(global_tcp_fd, (struct sockaddr *)&server, sizeof(server)) == 0) {
			LOG_INF("TCP connected with low-latency optimizations!");
			break;
		} else {
			LOG_ERR("Connect failed (%d), retrying...", errno);
			close(global_tcp_fd);
			global_tcp_fd = -1;
			k_sleep(K_SECONDS(2));
		}
	}

	LOG_INF("=== Setup Complete! WiFi + TCP Ready ===");
#else
	LOG_INF("=== Setup Complete! SPI Ready (WiFi/TCP disabled) ===");
#endif

	LOG_INF("=== Master Thread: Starting Pipeline ===");

	/* Master loop: coordinate double-buffered SPI RX and TCP TX */
	while (1) {
		cycle_start = k_uptime_get();

		/* Calculate buffer indices for this cycle (double buffering) */
		uint8_t spi_rx_buf_idx = cycle_num % BUFFER_COUNT;
		uint8_t tcp_tx_buf_idx = (cycle_num + BUFFER_COUNT - 1) % BUFFER_COUNT;

		/* Assign buffers to workers */
		current_spi_rx_buf = data_buffer[spi_rx_buf_idx];
		expected_flags = EVT_SPI_DONE;

#if ENABLE_WIFI_TCP
		/* Start TCP TX from cycle 1 onwards (1-cycle lag) */
		if (cycle_num > 0) {
			current_tcp_tx_buf = data_buffer[tcp_tx_buf_idx];
			current_tcp_size = BUFFER_SIZE;
			expected_flags |= EVT_TCP_DONE;
		}
#endif

		/* Clear previous cycle flags and trigger SPI immediately */
		k_event_set(&master_event, EVT_SPI_START);

#if ENABLE_WIFI_TCP
		if (cycle_num > 0) {
			k_event_set(&master_event, EVT_TCP_START);
		}
#endif

		/* Wait for all workers to complete */
		flags = k_event_wait_all(&master_event, expected_flags, false, K_FOREVER);
		
		/* Clear done flags for next cycle */
		k_event_clear(&master_event, EVT_SPI_DONE | EVT_TCP_DONE);

		cycle_time = k_uptime_get() - cycle_start;

		if ((flags & expected_flags) == expected_flags) {
			LOG_INF("Cycle %u OK: %llu ms", cycle_num, cycle_time);
		} else {
			LOG_WRN("Cycle %u incomplete: flags=0x%x expected=0x%x", 
			        cycle_num, flags, expected_flags);
		}

		cycle_num++;
	}

	return 0;
}

/* SPI RX Thread - waits for trigger, polls GPIO, reads data */
static void spi_thread_main(void *arg1, void *arg2, void *arg3)
{
	ARG_UNUSED(arg1);
	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);

	LOG_INF("SPI thread started");

	/* 4KB chunk buffer setup */
	struct spi_buf rx_buf = {
		.len = CHUNK_SIZE
	};
	
	const struct spi_buf_set rx_bufs = {
		.buffers = &rx_buf,
		.count = 1
	};

	while (1) {
		/* Wait for master to trigger SPI read */
		uint32_t events = k_event_wait(&master_event, EVT_SPI_START, false, K_FOREVER);
		(void)events;  /* Suppress unused warning */
		
		
		/* Read 5 chunks of 4KB each (total 20KB) */
		for (size_t offset = 0; offset < BUFFER_SIZE; offset += CHUNK_SIZE) {

			/* Poll until SPI ready goes LOW (data ready) */
			while (gpio_pin_get_dt(&spi_ready) != 0) {
				k_busy_wait(10);
			}

			/* Read 4KB chunk */
			uint8_t *buf_start = (uint8_t *)current_spi_rx_buf + offset;
			rx_buf.buf = (void *)buf_start;
			int ret = spi_read_dt(&spi_dev, &rx_bufs);
			if (ret == 0) {
				LOG_DBG("SPI RX chunk %u OK: 0x%02X 0x%02X 0x%02X 0x%02X",
				        offset / CHUNK_SIZE,
				        buf_start[0], buf_start[1],
				        buf_start[2], buf_start[3]);
			} else {
				LOG_ERR("SPI read failed at offset %u: %d", offset, ret);
				break;
			}
		}

		/* Signal completion to master immediately */
		k_event_post(&master_event, EVT_SPI_DONE);
	}
}

#if ENABLE_WIFI_TCP
/* TCP TX Thread - waits for trigger, sends buffer over TCP */
static void tcp_thread_main(void *arg1, void *arg2, void *arg3)
{
	ARG_UNUSED(arg1);
	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);

	LOG_INF("TCP thread started");

	while (1) {
		/* Wait for master to trigger TCP send */
		k_event_wait(&master_event, EVT_TCP_START, false, K_FOREVER);
		k_event_clear(&master_event, EVT_TCP_START);

		/* Send assigned buffer over TCP */
		int ret = tcp_send_all(global_tcp_fd, current_tcp_tx_buf, current_tcp_size);
		if (ret != 0) {
			LOG_ERR("TCP send failed: %d", ret);
		} else {
			LOG_DBG("TCP TX OK: %u bytes", current_tcp_size);
		}

		/* Signal completion to master */
		k_event_post(&master_event, EVT_TCP_DONE);
	}
}
#endif

/* Define worker threads */
K_THREAD_DEFINE(app_spi_thread_id, 4096, spi_thread_main, NULL, NULL, NULL, 7, 0, 0);
#if ENABLE_WIFI_TCP
K_THREAD_DEFINE(app_tcp_thread_id, 4096, tcp_thread_main, NULL, NULL, NULL, 7, 0, 0);
#endif

