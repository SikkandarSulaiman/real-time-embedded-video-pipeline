/*
 * Simplified entry point wiring channel- and controller-based design.
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#if defined(CLOCK_FEATURE_HFCLK_DIVIDE_PRESENT) || NRF_CLOCK_HAS_HFCLK192M
#include <nrfx_clock.h>
#endif

#include "coordinators.h"
#include "channel_api.h"
#include "connection_manager.h"
#include "ble_manager.h"
#include "wifi_manager.h"

LOG_MODULE_REGISTER(app_main, LOG_LEVEL_INF);


int main(void)
{
#if defined(CLOCK_FEATURE_HFCLK_DIVIDE_PRESENT) || NRF_CLOCK_HAS_HFCLK192M
	nrfx_clock_divider_set(NRF_CLOCK_DOMAIN_HFCLK, NRF_CLOCK_HFCLK_DIV_1);
#endif

	LOG_INF("Starting %s (channel/controller architecture)", CONFIG_BOARD);
	k_sleep(K_SECONDS(1)); /* Allow time for WPA SUPPLICANT init */

	wifi_manager_init();
	image_flow_coordinator.init();

	/* Bring up Wi-Fi (needed for TCP) */
	while (!wifi_manager_is_up()) {
		if (wifi_manager_request_up() < 0) {
			k_sleep(K_SECONDS(1));
			continue;
		}
		k_sleep(K_MSEC(200));
		wait_for_wifi_up(K_FOREVER);
	}

	image_flow_coordinator.set_rx_channel(&spi_channel);

	bool is_tcp_chan_set = false;
	bool tcp_connect_started = false;
	while (1) {
		if (wifi_manager_is_up() && !tcp_connect_started) {
			tcp_channel_connect();
			tcp_connect_started = true;
			LOG_INF("WiFi up, starting TCP connect to %s:%d", CONFIG_APP_TCP_SERVER_IP, CONFIG_APP_TCP_SERVER_PORT);
		}
		if (!is_tcp_chan_set && tcp_channel_is_connected()) {
			image_flow_coordinator.set_tx_channel(&tcp_channel);
			is_tcp_chan_set = true;
			LOG_INF("Capture channel bound to TCP after TCP connect");
		}

		k_sleep(K_SECONDS(1));
	}

	return 0;
}
