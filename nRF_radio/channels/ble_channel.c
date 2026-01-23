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

static int ble_send(void *ctx, struct chan_msg *msg)
{
	struct ble_channel_state *s = ctx;
	if (!ble_manager_is_connected()) {
		return -ENOTCONN;
	}
	if (!msg || !msg->buf || msg->len == 0) {
		return -EINVAL;
	}
	
	/* Initialize status */
	atomic_set(&msg->status, CHAN_MSG_PENDING);
	
	return k_msgq_put(s->q, msg, K_NO_WAIT);
}

static void ble_channel_thread(void *, void *, void *)
{
	struct chan_msg msg;

	for (;;) {
		if (k_msgq_get(ble_state.q, &msg, K_MSEC(50)) != 0) {
			continue;
		}
		if (!ble_manager_is_connected()) {
			k_sleep(K_MSEC(5));
			atomic_set(&msg.status, CHAN_MSG_FAILED);
			continue;
		}
		
		atomic_set(&msg.status, CHAN_MSG_SENDING);
		
		if (msg.payload_type == CH_PAYLOAD_IMG) {
			ble_manager_send_img_data(msg.buf, msg.len);
			LOG_INF("ble sent image: %u bytes", msg.len);
		} else {
			LOG_DBG("ble tx len=%u type=%d prio=%u", msg.len, msg.payload_type, msg.priority);
		}
		
		/* Mark complete and notify */
		atomic_set(&msg.status, CHAN_MSG_COMPLETE);
		
		/* BLE typically doesn't block, so notify callbacks/semaphores immediately */
		if (msg.send_cb != NULL) {
			msg.send_cb(&msg, CHAN_MSG_COMPLETE);
		}
		if (msg.send_done != NULL) {
			k_sem_give(msg.send_done);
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

// K_THREAD_DEFINE(ble_channel_thread_id, 2048, ble_channel_thread, NULL, NULL, NULL,
// 		K_PRIO_PREEMPT(K_LOWEST_APPLICATION_THREAD_PRIO), 0, 0);
