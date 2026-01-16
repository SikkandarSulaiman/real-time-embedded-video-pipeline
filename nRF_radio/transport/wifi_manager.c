#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/wifi_mgmt.h>
#include <string.h>

#include "wifi_manager.h"

LOG_MODULE_REGISTER(wifi_manager, LOG_LEVEL_INF);

static struct net_mgmt_event_callback wifi_mgmt_cb;
static struct net_mgmt_event_callback net_mgmt_cb;
static struct k_sem wifi_ready_sem;
static bool wifi_up = false;

static void wifi_mgmt_event_handler(struct net_mgmt_event_callback *cb,
				    uint32_t mgmt_event, struct net_if *iface)
{
	switch (mgmt_event) {
	case NET_EVENT_WIFI_CONNECT_RESULT:
		LOG_INF("WiFi connect result");
		break;
	case NET_EVENT_WIFI_DISCONNECT_RESULT:
		LOG_INF("WiFi disconnected");
		wifi_up = false;
		k_sem_reset(&wifi_ready_sem);
		break;
	default:
		break;
	}
}

static void net_event_handler(struct net_mgmt_event_callback *cb,
			      uint32_t mgmt_event, struct net_if *iface)
{
	if (mgmt_event != NET_EVENT_IPV4_DHCP_BOUND) {
		return;
	}
	LOG_INF("DHCP bound");
	wifi_up = true;
	k_sem_give(&wifi_ready_sem);
}

int wifi_manager_request_up(void)
{
	/* Get WiFi interface and wait for it to be ready */
	struct net_if *iface = net_if_get_first_wifi();
	if (!iface) {
		LOG_ERR("No WiFi interface");
		return -ENODEV;
	}
	
	/* Bring up interface if not already up */
	if (!net_if_is_up(iface)) {
		LOG_INF("Bringing WiFi interface up...");
		net_if_up(iface);
		k_sleep(K_MSEC(500));  /* Wait for interface to initialize */
	}
	
	/* Use static credentials from prj.conf */
	struct wifi_connect_req_params cnx_params = {0};
	cnx_params.ssid = CONFIG_WIFI_CREDENTIALS_STATIC_SSID;
	cnx_params.ssid_length = strlen(CONFIG_WIFI_CREDENTIALS_STATIC_SSID);
	cnx_params.psk = CONFIG_WIFI_CREDENTIALS_STATIC_PASSWORD;
	cnx_params.psk_length = strlen(CONFIG_WIFI_CREDENTIALS_STATIC_PASSWORD);
	cnx_params.channel = WIFI_CHANNEL_ANY;
	cnx_params.band = WIFI_FREQ_BAND_UNKNOWN;  /* Auto-select 2.4GHz or 5GHz */
	cnx_params.security = WIFI_SECURITY_TYPE_PSK;  /* WPA2-PSK */
	cnx_params.mfp = WIFI_MFP_DISABLE;  /* Disable MFP for compatibility */
	cnx_params.timeout = SYS_FOREVER_MS;

	LOG_INF("Connecting to WiFi: SSID=%s", CONFIG_WIFI_CREDENTIALS_STATIC_SSID);

	int err = net_mgmt(NET_REQUEST_WIFI_CONNECT, iface, &cnx_params, sizeof(cnx_params));
	if (err) {
		LOG_ERR("WiFi connect failed: %d", err);
		return err;
	}
	return 0;
}

int wait_for_wifi_up(k_timeout_t timeout)
{
	if (k_sem_take(&wifi_ready_sem, timeout) == 0) {
		return 0;
	}
	return -ETIMEDOUT;
}

int wifi_manager_request_down(void)
{
	struct net_if *iface = net_if_get_first_wifi();
	if (!iface) {
		return -ENODEV;
	}
	int err = net_mgmt(NET_REQUEST_WIFI_DISCONNECT, iface, NULL, 0);
	if (err) {
		LOG_ERR("WiFi disconnect failed: %d", err);
	}
	wifi_up = false;
	k_sem_reset(&wifi_ready_sem);
	return err;
}

bool wifi_manager_is_up(void)
{
	return wifi_up;
}

int wifi_manager_init(void)
{
	k_sem_init(&wifi_ready_sem, 0, 1);

	net_mgmt_init_event_callback(&wifi_mgmt_cb, wifi_mgmt_event_handler,
				     NET_EVENT_WIFI_CONNECT_RESULT |
				     NET_EVENT_WIFI_DISCONNECT_RESULT);
	net_mgmt_add_event_callback(&wifi_mgmt_cb);

	net_mgmt_init_event_callback(&net_mgmt_cb, net_event_handler,
				     NET_EVENT_IPV4_DHCP_BOUND);
	net_mgmt_add_event_callback(&net_mgmt_cb);

	return 0;
}
