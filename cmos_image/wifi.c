#include <stdbool.h>
#include <zephyr/kernel.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/wifi_mgmt.h>
#include <net/wifi_credentials.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(app_wifi, LOG_LEVEL_INF);

#define EVENT_MASK (NET_EVENT_L4_CONNECTED | NET_EVENT_L4_DISCONNECTED)
#define CONFIG_WIFI_CREDENTIALS_STATIC_SSID "DARELAB1"
#define CONFIG_WIFI_CREDENTIALS_STATIC_PASSWORD "DARELAB1"

K_SEM_DEFINE(wifi_sem, 0, 1);
static bool wifi_connected;
static struct net_mgmt_event_callback mgmt_cb;

static void net_mgmt_event_handler(struct net_mgmt_event_callback *cb,
			  uint32_t mgmt_event, struct net_if *iface)
{
	switch (mgmt_event) {
	case NET_EVENT_L4_CONNECTED:
		LOG_INF("Connected to WiFi Access Point");
		wifi_connected = true;
		k_sem_give(&wifi_sem);
		break;
	case NET_EVENT_L4_DISCONNECTED:
		if (wifi_connected == false) {
			LOG_INF("Waiting for network to be connected");
		} else {
			LOG_INF("Network disconnected");
			wifi_connected = false;
		}
		k_sem_reset(&wifi_sem);
		break;
	}

	return;
}

static int wifi_args_to_params(struct wifi_connect_req_params *params) {
	params->ssid = CONFIG_WIFI_CREDENTIALS_STATIC_SSID;
	params->ssid_length = strlen(CONFIG_WIFI_CREDENTIALS_STATIC_SSID);
	params->psk = CONFIG_WIFI_CREDENTIALS_STATIC_PASSWORD;
	params->psk_length = strlen(CONFIG_WIFI_CREDENTIALS_STATIC_PASSWORD);

	params->channel = WIFI_CHANNEL_ANY;
	params->security = WIFI_SECURITY_TYPE_PSK;
	params->mfp = WIFI_MFP_OPTIONAL;
	params->timeout = SYS_FOREVER_MS;
	params->band = WIFI_FREQ_BAND_UNKNOWN;
	memset(params->bssid, 0, sizeof(params->bssid));

	return 0;
}

char *connect_to_wifi(void) {
    int err;

    net_mgmt_init_event_callback(&mgmt_cb, net_mgmt_event_handler, EVENT_MASK);
	net_mgmt_add_event_callback(&mgmt_cb);
	
	struct wifi_connect_req_params cnx_params;
	struct net_if *iface = net_if_get_first_wifi();
	if (NULL == iface) {
		LOG_ERR("Returned network interface is NULL");
		return NULL;
	}
	wifi_args_to_params(&cnx_params);
	err = net_mgmt(NET_REQUEST_WIFI_CONNECT, iface, &cnx_params, sizeof(struct wifi_connect_req_params));
	if (err) {
		LOG_ERR("Connecting to WiFi failed, err: %d\n", err);
		return NULL;
	}

    return NULL;
}
