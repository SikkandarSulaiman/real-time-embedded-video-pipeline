#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include "connection_manager.h"
#include "ble_manager.h"
#include "wifi_manager.h"

LOG_MODULE_REGISTER(connection_manager, LOG_LEVEL_INF);

static atomic_t ble_ready = ATOMIC_INIT(0);

static void connection_manager_thread(void *, void *, void *)
{
	int ret;

	/* BLE init with retry; wait for host-initiated connection */
	do {
		ret = ble_manager_init();
		if (ret) {
			LOG_ERR("BLE init failed (%d), retrying...", ret);
			k_sleep(K_SECONDS(2));
		}
	} while (ret);

	while (!ble_manager_is_connected()) {
		k_sleep(K_MSEC(100));
	}
	atomic_set(&ble_ready, 1);
	LOG_INF("BLE connected");

	/* WiFi bring-up with infinite retry */
	wifi_manager_init();
	while (!wifi_manager_is_up()) {
		ret = wifi_manager_request_up();
		if (ret && ret != -EALREADY) {
			LOG_ERR("WiFi connect failed (%d), retrying...", ret);
		}
		k_sleep(K_SECONDS(2));
	}
	LOG_INF("WiFi up");
}

int connection_manager_init(void)
{
	return 0;
}

int connection_manager_request_wifi(bool enable)
{
	if (enable) {
		return wifi_manager_request_up();
	}
	return wifi_manager_request_down();
}

bool connection_manager_ble_ready(void)
{
	return atomic_get(&ble_ready) != 0 && ble_manager_is_connected();
}

K_THREAD_DEFINE(connection_manager_thread_id, 2048, connection_manager_thread,
		NULL, NULL, NULL,
		K_PRIO_PREEMPT(K_LOWEST_APPLICATION_THREAD_PRIO), 0, 0);
