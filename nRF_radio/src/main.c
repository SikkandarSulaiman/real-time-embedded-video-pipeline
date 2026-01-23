/*
 * WiFi + TCP + SPI test (no BLE)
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

#if defined(CLOCK_FEATURE_HFCLK_DIVIDE_PRESENT) || NRF_CLOCK_HAS_HFCLK192M
#include <nrfx_clock.h>
#endif

LOG_MODULE_REGISTER(app_main, LOG_LEVEL_INF);

/* Enable/Disable WiFi and TCP (0=disabled for SPI testing, 1=enabled) */
#define ENABLE_WIFI_TCP 1

/* SPI Configuration */
#define SPI_NODE DT_NODELABEL(stm32)
#define SPI_OPERATION (SPI_WORD_SET(8) | SPI_TRANSFER_MSB | SPI_OP_MODE_MASTER)
#define SPI_CS_DELAY_US 0
#define SPI_FREQUENCY 16000000 //DT_PROP(SPI_NODE, spi_max_frequency)

/* SPI ready GPIO (P0.30) - polling only, no interrupts */
#define SPI_READY_NODE DT_ALIAS(spisig)
#if !DT_NODE_HAS_STATUS(SPI_READY_NODE, okay)
#error "SPI ready GPIO alias 'spisig' not defined in devicetree"
#endif

/* Aligned 4K RX buffer */
static uint8_t __aligned(4) spi_rx_buffer[4096];

static const struct gpio_dt_spec spi_ready = GPIO_DT_SPEC_GET(SPI_READY_NODE, gpios);

#if ENABLE_WIFI_TCP
/* WiFi connection tracking */
static struct k_sem wifi_connected_sem;
static struct net_mgmt_event_callback wifi_cb;
static struct net_mgmt_event_callback net_cb;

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
	const struct spi_dt_spec spi = SPI_DT_SPEC_GET(SPI_NODE, SPI_OPERATION, SPI_CS_DELAY_US);
	int ret;
#if ENABLE_WIFI_TCP
	int tcp_fd = -1;
	struct net_if *iface;
	struct wifi_connect_req_params cnx_params = {0};
#endif

#if defined(CLOCK_FEATURE_HFCLK_DIVIDE_PRESENT) || NRF_CLOCK_HAS_HFCLK192M
	nrfx_clock_divider_set(NRF_CLOCK_DOMAIN_HFCLK, NRF_CLOCK_HFCLK_DIV_1);
#endif

	LOG_INF("=== SPI Test (WiFi/TCP: %s) ===", ENABLE_WIFI_TCP ? "ENABLED" : "DISABLED");

	/* Initialize SPI */
	if (!spi_is_ready_dt(&spi)) {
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
	
	while (tcp_fd < 0) {
		struct sockaddr_in server = {
			.sin_family = AF_INET,
			.sin_port = htons(CONFIG_APP_TCP_SERVER_PORT),
		};
		
		if (inet_pton(AF_INET, CONFIG_APP_TCP_SERVER_IP, &server.sin_addr) <= 0) {
			LOG_ERR("Invalid server IP");
			k_sleep(K_SECONDS(2));
			continue;
		}
		
		tcp_fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (tcp_fd < 0) {
			LOG_ERR("Socket create failed (%d)", errno);
			k_sleep(K_SECONDS(2));
			continue;
		}
		
		if (connect(tcp_fd, (struct sockaddr *)&server, sizeof(server)) == 0) {
			LOG_INF("TCP connected!");
			break;
		} else {
			LOG_ERR("Connect failed (%d), retrying...", errno);
			close(tcp_fd);
			tcp_fd = -1;
			k_sleep(K_SECONDS(2));
		}
	}

	LOG_INF("=== Setup Complete! WiFi + TCP Ready ===");
#else
	LOG_INF("=== Setup Complete! SPI Ready (WiFi/TCP disabled) ===");
#endif

	/* Main loop: Poll SPI ready, read 4K, optionally send via TCP */
	while (1) {
		struct spi_buf rx_buf = {
			.buf = spi_rx_buffer,
			.len = 4096
		};
		
		const struct spi_buf_set rx_bufs = {
			.buffers = &rx_buf,
			.count = 1
		};

		/* Poll until SPI ready goes LOW (data ready) */
		while (gpio_pin_get_dt(&spi_ready) != 0) {
			k_sleep(K_MSEC(1));
		}

		LOG_INF("SPI ready LOW - reading 4K...");

		/* Read 4K over SPI */
		ret = spi_read_dt(&spi, &rx_bufs);
		if (ret == 0) {
			LOG_INF("SPI read OK: 0x%02X 0x%02X 0x%02X 0x%02X...",
			        spi_rx_buffer[0], spi_rx_buffer[1], 
			        spi_rx_buffer[2], spi_rx_buffer[3]);

#if ENABLE_WIFI_TCP
			/* Send over TCP */
			ret = tcp_send_all(tcp_fd, spi_rx_buffer, sizeof(spi_rx_buffer));
			if (ret != 0) {
				LOG_ERR("TCP send failed: %d", ret);
			} else {
				LOG_INF("TCP sent 4096 bytes");
			}
#endif
		} else {
			LOG_ERR("SPI read failed: %d", ret);
		}

	}

	return 0;
}
