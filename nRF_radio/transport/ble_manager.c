#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/byteorder.h>

#include "ble_manager.h"
#include "its.h"
#include "coordinators.h"

LOG_MODULE_REGISTER(ble_manager, LOG_LEVEL_INF);

static struct bt_conn *current_conn;
static atomic_t ble_connected = ATOMIC_INIT(0);
static atomic_t notify_ready = ATOMIC_INIT(0);

static void on_its_ready(void)
{
	atomic_set(&notify_ready, 1);
}

bool ble_manager_notify_ready(void)
{
	return atomic_get(&notify_ready) != 0;
}
static void ble_rssi_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(rssi_work, ble_rssi_work_handler);

static int read_conn_rssi(struct bt_conn *conn, int8_t *rssi_out)
{
	struct net_buf *buf;
	struct net_buf *rsp = NULL;
	struct bt_hci_cp_read_rssi *cp;
	struct bt_hci_rp_read_rssi *rp;
	uint16_t handle;
	int err;

	err = bt_hci_get_conn_handle(conn, &handle);
	if (err) {
		return err;
	}

	buf = bt_hci_cmd_create(BT_HCI_OP_READ_RSSI, sizeof(*cp));
	if (!buf) {
		return -ENOBUFS;
	}

	cp = net_buf_add(buf, sizeof(*cp));
	cp->handle = sys_cpu_to_le16(handle);

	err = bt_hci_cmd_send_sync(BT_HCI_OP_READ_RSSI, buf, &rsp);
	if (err) {
		if (rsp) {
			net_buf_unref(rsp);
		}
		return err;
	}

	rp = (void *)rsp->data;
	if (!rp->status) {
		*rssi_out = rp->rssi;
	} else {
		err = -EIO;
	}
	net_buf_unref(rsp);
	return err;
}

static void ble_rssi_work_handler(struct k_work *work)
{
	ARG_UNUSED(work);

	if (!current_conn || !ble_manager_is_connected()) {
		return;
	}

	int8_t rssi = 0;
	if (read_conn_rssi(current_conn, &rssi) == 0) {
		bt_its_send_rssi(rssi);
		/* Also push into control plane so the PC gets RSSI over its active channel (BLE/TCP). */
		control_flow_coordinator_post_rssi(rssi);
	}

	k_work_reschedule(&rssi_work, K_SECONDS(1));
}

static void mtu_exchange_cb(struct bt_conn *conn, uint8_t err,
			    struct bt_gatt_exchange_params *params)
{
	if (err) {
		LOG_WRN("MTU exchange failed (err %u)", err);
	} else {
		LOG_INF("MTU exchange done: %u", bt_gatt_get_mtu(conn));
	}
}

static struct bt_gatt_exchange_params exchange_params = {
	.func = mtu_exchange_cb,
};

static void connected(struct bt_conn *conn, uint8_t err)
{
	char addr[BT_ADDR_LE_STR_LEN];

	if (err) {
		LOG_ERR("BLE connection failed (err %u)", err);
		return;
	}

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
	LOG_INF("BLE connected %s", addr);
	current_conn = bt_conn_ref(conn);
	atomic_set(&ble_connected, 1);
	atomic_set(&notify_ready, 0);

	/* Optional: MTU exchange and data length update for throughput */
	bt_gatt_exchange_mtu(conn, &exchange_params);
	bt_conn_le_data_len_update(conn, BT_LE_DATA_LEN_PARAM_MAX);
	bt_conn_le_phy_update(conn, BT_CONN_LE_PHY_PARAM_2M);

	k_work_reschedule(&rssi_work, K_SECONDS(1));
}

static const struct bt_data ad[] = {
	BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
	BT_DATA_BYTES(BT_DATA_UUID128_ALL, BT_UUID_ITS_VAL),
};

static const struct bt_data sd[] = {
	BT_DATA(BT_DATA_NAME_COMPLETE, CONFIG_BT_DEVICE_NAME, sizeof(CONFIG_BT_DEVICE_NAME) - 1),
};

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
	char addr[BT_ADDR_LE_STR_LEN];
	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
	LOG_INF("BLE disconnected: %s (reason %u)", addr, reason);
	if (current_conn) {
		bt_conn_unref(current_conn);
		current_conn = NULL;
	}
	atomic_set(&ble_connected, 0);
	atomic_set(&notify_ready, 0);
	k_work_cancel_delayable(&rssi_work);
	/* Restart advertising to allow host reconnect */
	bt_le_adv_start(BT_LE_ADV_CONN, ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
}

BT_CONN_CB_DEFINE(conn_cbs) = {
	.connected = connected,
	.disconnected = disconnected,
};

static struct bt_its_cb its_cb = {
	.ready_cb = on_its_ready,
	.rx_cb = NULL,
};

int ble_manager_init(void)
{
	int err;

	err = bt_enable(NULL);
	if (err) {
		LOG_ERR("BLE enable failed (%d)", err);
		return err;
	}

	if (IS_ENABLED(CONFIG_SETTINGS)) {
		settings_load();
	}

	err = bt_its_init(&its_cb);
	if (err) {
		LOG_ERR("ITS init failed (%d)", err);
		return err;
	}

	err = bt_le_adv_start(BT_LE_ADV_CONN, ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
	if (err) {
		LOG_ERR("BLE advertising start failed (%d)", err);
		return err;
	}

	LOG_INF("BLE manager initialized");
	return 0;
}

int ble_manager_send_img_header(uint32_t frame_size)
{
	if (!ble_manager_notify_ready()) {
		return -EAGAIN;
	}
	struct its_img_info_t info = {.file_size_bytes = frame_size};
	return bt_its_send_img_info(&info);
}

int ble_manager_send_img_data(const uint8_t *buf, uint16_t len)
{
	if (!current_conn) {
		return -ENOTCONN;
	}
	if (!ble_manager_is_connected()) {
		return -ENOTCONN;
	}
	if (!ble_manager_notify_ready()) {
		return -EAGAIN;
	}
	uint16_t mtu = bt_gatt_get_mtu(current_conn);
	/* ATT notification payload max = MTU - 3 */
	uint16_t max_chunk = (mtu > 3) ? (mtu - 3) : len;
	const uint8_t *p = buf;
	uint16_t remaining = len;
	int ret = 0;

	while (remaining > 0) {
		uint16_t chunk = remaining > max_chunk ? max_chunk : remaining;
		ret = bt_its_send_img_data(current_conn, p, chunk, max_chunk);
		if (ret < 0) {
			return ret;
		}
		p += chunk;
		remaining -= chunk;
	}
	return ret;
}

int ble_manager_send_client_status(uint8_t cam_model, uint8_t resolution)
{
	struct its_client_status_t status = {
		.camera_type = cam_model,
		.selected_resolution_index = resolution,
	};
	return bt_its_send_client_status(&status);
}

bool ble_manager_is_connected(void)
{
	return atomic_get(&ble_connected) != 0;
}
