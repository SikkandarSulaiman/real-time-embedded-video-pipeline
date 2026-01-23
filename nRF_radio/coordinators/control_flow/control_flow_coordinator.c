#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <string.h>
#include "coordinators.h"
#include "message.h"

LOG_MODULE_REGISTER(control_flow_coordinator, LOG_LEVEL_INF);

K_MSGQ_DEFINE(cmd_controller_q, sizeof(struct app_command), 8, 4);

static const struct channel *rx_channels[2];
static const struct channel *tx_channels[2];

static const struct channel *pc_tx_channel(void)
{
	return tx_channels[0];
}

static void on_channel_cmd_rx(enum channel_kind src,
			      const uint8_t *data,
			      uint16_t len,
			      void *user)
{
	ARG_UNUSED(user);
	struct app_command cmd = {0};
	cmd.src = src;
	cmd.type = APP_CMD_CUSTOM;
	cmd.len = (len > sizeof(cmd.payload)) ? sizeof(cmd.payload) : len;
	if (cmd.len > 0 && data) {
		memcpy(cmd.payload, data, cmd.len);
	}
	if (k_msgq_put(&cmd_controller_q, &cmd, K_NO_WAIT) != 0) {
		LOG_WRN("cmd queue full, dropping");
	}
}

static void command_controller_thread(void *, void *, void *)
{
	struct app_command cmd;

	for (;;) {
		k_msgq_get(&cmd_controller_q, &cmd, K_FOREVER);
		LOG_DBG("cmd: src=%d type=%d len=%u", cmd.src, cmd.type, cmd.len);
		if (cmd.type == APP_CMD_INTERNAL_RSSI) {
			const struct channel *pc_tx = pc_tx_channel();
			if (pc_tx && pc_tx->ops && pc_tx->ops->send && (pc_tx->caps & CAP_CMD_TX)) {
				struct chan_msg msg = {
					.buf = cmd.payload,
					.len = cmd.len,
					.payload_type = CH_PAYLOAD_CMD,
					.priority = MSG_PRIO_HIGH,
					.send_done = NULL,
					.send_cb = NULL,
					.user_data = NULL,
				};
				atomic_set(&msg.status, CHAN_MSG_PENDING);

				pc_tx->ops->send(pc_tx->ctx, &msg);
			}
			continue;
		}

		/* Enable capture on any received command */
		image_flow_coordinator.enable_capture(true);
		/* Forward to all TX channels except the origin */
		for (int i = 0; i < 2; i++) {
			const struct channel *tx = tx_channels[i];
			if (!tx || !tx->ops || !tx->ops->send || !(tx->caps & CAP_CMD_TX)) {
				continue;
			}
			if (tx->kind == cmd.src) {
				continue;
			}
			struct chan_msg msg = {
				.buf = cmd.payload,
				.len = cmd.len,
				.payload_type = CH_PAYLOAD_CMD,
				.priority = 0x80,
				.send_done = NULL,
				.send_cb = NULL,
				.user_data = NULL,
			};
			atomic_set(&msg.status, CHAN_MSG_PENDING);

			tx->ops->send(tx->ctx, &msg);
		}
	}
}

static int command_controller_init(void)
{
	return 0;
}

static int command_controller_set_rx_channels(const struct channel *rx0, const struct channel *rx1)
{
	rx_channels[0] = rx0;
	rx_channels[1] = rx1;
	for (int i = 0; i < 2; i++) {
		const struct channel *c = rx_channels[i];
		if (c && (c->caps & CAP_CMD_RX) && c->ops->register_cmd_rx) {
			c->ops->register_cmd_rx(c->ctx, on_channel_cmd_rx, NULL);
		}
	}
	return 0;
}

static int command_controller_set_tx_channels(const struct channel *tx0, const struct channel *tx1)
{
	tx_channels[0] = tx0;
	tx_channels[1] = tx1;
	return 0;
}

const struct control_flow_coordinator_ops control_flow_coordinator = {
	.init = command_controller_init,
	.set_tx_channels = command_controller_set_tx_channels,
	.set_rx_channels = command_controller_set_rx_channels,
};

// K_THREAD_DEFINE(control_flow_thread_id, 2048, command_controller_thread,
// 		NULL, NULL, NULL,
// 		K_PRIO_PREEMPT(K_LOWEST_APPLICATION_THREAD_PRIO), 0, 0);

int control_flow_coordinator_post_rssi(int8_t rssi_dbm)
{
	struct app_command cmd = {0};
	MSG_T msg;

	msg_init(&msg);
	msg.msg_id = MSG_NOTIFY_RSSI;
	msg.priority = MSG_PRIO_HIGH;
	msg.val_s8 = rssi_dbm;

	cmd.src = CH_BLE;
	cmd.type = APP_CMD_INTERNAL_RSSI;
	cmd.len = sizeof(MSG_T);
	memcpy(cmd.payload, &msg, sizeof(MSG_T));

	return k_msgq_put(&cmd_controller_q, &cmd, K_NO_WAIT);
}
