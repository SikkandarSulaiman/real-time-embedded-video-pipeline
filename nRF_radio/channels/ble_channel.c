#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include "channel_api.h"
#include "ble_manager.h"

LOG_MODULE_REGISTER(ble_channel, LOG_LEVEL_INF);

struct ble_channel_state {
	struct k_msgq *q;
};

K_MSGQ_DEFINE(ble_chan_q, sizeof(struct chan_msg), 8, 4);
static struct ble_channel_state ble_state = {
	.q = &ble_chan_q,
};

static int ble_send(void *ctx, const uint8_t *buf, uint16_t len,
		    enum channel_payload_type type, uint8_t priority)
{
	struct ble_channel_state *s = ctx;
	if (!ble_manager_is_connected()) {
		return -ENOTCONN;
	}
	struct chan_msg msg = {
		.buf = buf,
		.len = len,
		.payload_type = type,
		.priority = priority,
	};
	return k_msgq_put(s->q, &msg, K_NO_WAIT);
}

static void ble_channel_thread(void *, void *, void *)
{
	struct chan_msg msg;

	for (;;) {
		k_msgq_get(ble_state.q, &msg, K_FOREVER);
		if (!ble_manager_is_connected()) {
			k_sleep(K_MSEC(20));
			continue;
		}
		if (msg.payload_type == CH_PAYLOAD_IMG) {
			ble_manager_send_img_data(msg.buf, msg.len);
		} else {
			LOG_DBG("ble tx len=%u type=%d prio=%u", msg.len, msg.payload_type, msg.priority);
		}
	}
}

static const struct channel_ops ble_ops = {
	.send = ble_send,
	.read = NULL,
	.register_cmd_rx = NULL,
};

struct channel ble_channel = {
	.kind = CH_BLE,
	.caps = CAP_IMG_TX,
	.ops = &ble_ops,
	.ctx = &ble_state,
};

K_THREAD_DEFINE(ble_channel_thread_id, 2048, ble_channel_thread, NULL, NULL, NULL,
		K_PRIO_PREEMPT(K_LOWEST_APPLICATION_THREAD_PRIO), 0, 0);
