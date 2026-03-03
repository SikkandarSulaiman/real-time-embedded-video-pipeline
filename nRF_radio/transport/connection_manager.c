#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include "connection_manager.h"
#include "wifi_manager.h"
#include "channel_api.h"

LOG_MODULE_REGISTER(connection_manager, LOG_LEVEL_INF);

static atomic_t cm_wifi_up = ATOMIC_INIT(0);
static atomic_t cm_tcp_connected = ATOMIC_INIT(0);

void connection_manager_refresh_state(void)
{
	atomic_set(&cm_wifi_up, wifi_manager_is_up() ? 1 : 0);
	atomic_set(&cm_tcp_connected, tcp_channel_is_connected() ? 1 : 0);
}

int connection_manager_init(void)
{
	connection_manager_refresh_state();
	return 0;
}

int connection_manager_request_wifi(bool enable)
{
	if (enable) {
		return wifi_manager_request_up();
	}
	return wifi_manager_request_down();
}

bool connection_manager_control_link_ready(void)
{
	return (atomic_get(&cm_wifi_up) != 0) &&
	       (atomic_get(&cm_tcp_connected) != 0);
}

bool connection_manager_tcp_connected(void)
{
	return atomic_get(&cm_tcp_connected) != 0;
}

bool connection_manager_wifi_up(void)
{
	return atomic_get(&cm_wifi_up) != 0;
}
