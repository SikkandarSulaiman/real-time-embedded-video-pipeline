#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/socket.h>
#include <string.h>
#include <errno.h>
#include "channel_api.h"

LOG_MODULE_REGISTER(udp_channel, LOG_LEVEL_INF);

#define UDP_PORT 60010
#define UDP_MAX_PAYLOAD 1472

struct udp_channel_state {
	struct k_msgq *q;
	int sock;
	struct sockaddr_in peer;
	bool peer_set;
};

K_MSGQ_DEFINE(udp_chan_q, sizeof(struct chan_msg), 8, 4);
static struct udp_channel_state udp_state = {
	.q = &udp_chan_q,
	.sock = -1,
	.peer_set = false,
};

static int udp_send(void *ctx, struct chan_msg *msg)
{
	struct udp_channel_state *s = ctx;
	if (!s->peer_set) {
		return -ENOTCONN;
	}
	if (!msg || !msg->buf || msg->len == 0) {
		return -EINVAL;
	}
	
	/* Initialize status */
	atomic_set(&msg->status, CHAN_MSG_PENDING);
	
	return k_msgq_put(s->q, msg, K_NO_WAIT);
}

static void udp_channel_thread(void *, void *, void *)
{
	struct chan_msg msg;
	int ret;

	udp_state.sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (udp_state.sock < 0) {
		LOG_ERR("udp socket create failed (%d)", errno);
		return;
	}

	struct sockaddr_in local = {
		.sin_family = AF_INET,
		.sin_port = htons(UDP_PORT),
		.sin_addr.s_addr = htonl(INADDR_ANY),
	};
	ret = bind(udp_state.sock, (struct sockaddr *)&local, sizeof(local));
	if (ret < 0) {
		LOG_ERR("udp bind failed (%d)", errno);
		return;
	}

	for (;;) {
		/* RX side to learn peer address */
		if (!udp_state.peer_set) {
			struct sockaddr_in from;
			socklen_t fromlen = sizeof(from);
			uint8_t rxbuf[64];
			ssize_t r = recvfrom(udp_state.sock, rxbuf, sizeof(rxbuf), MSG_DONTWAIT,
					     (struct sockaddr *)&from, &fromlen);
			if (r > 0) {
				udp_state.peer = from;
				udp_state.peer_set = true;
				char ipbuf[32];
				inet_ntop(AF_INET, &from.sin_addr, ipbuf, sizeof(ipbuf));
				LOG_INF("udp peer set %s:%d", ipbuf, ntohs(from.sin_port));
			}
		}

		if (k_msgq_get(udp_state.q, &msg, K_NO_WAIT) == 0) {
			if (!udp_state.peer_set) {
				LOG_WRN("udp peer not set; drop tx");
				atomic_set(&msg.status, CHAN_MSG_FAILED);
			} else if (msg.buf && msg.len) {
				atomic_set(&msg.status, CHAN_MSG_SENDING);
				
				ssize_t sent = sendto(udp_state.sock, msg.buf, msg.len, 0,
						   (struct sockaddr *)&udp_state.peer, sizeof(udp_state.peer));
				if (sent < 0) {
					LOG_ERR("udp send failed (%d)", errno);
					atomic_set(&msg.status, CHAN_MSG_FAILED);
				} else if ((uint16_t)sent == msg.len) {
					LOG_INF("udp sent %d bytes", (int)sent);
					atomic_set(&msg.status, CHAN_MSG_COMPLETE);
					if (msg.send_cb != NULL) {
						msg.send_cb(&msg, CHAN_MSG_COMPLETE);
					}
					if (msg.send_done != NULL) {
						k_sem_give(msg.send_done);
					}
				}
			} else {
				/* UDP partial send (shouldn't happen) */
				// LOG_WRN("udp partial send: %d/%d", (int)sent, msg.len);
				atomic_set(&msg.status, CHAN_MSG_FAILED);

				if (msg.send_cb != NULL) {
					msg.send_cb(&msg, CHAN_MSG_FAILED);
				}
				if (msg.send_done != NULL) {
					k_sem_give(msg.send_done);
				}
			}
		} else {
			k_sleep(K_MSEC(1));
		}
	}
}

static const struct channel_ops udp_ops = {
	.send = udp_send,
	.read = NULL,
	.register_cmd_rx = NULL,
};

struct channel udp_channel = {
	.kind = CH_UDP,
	.caps = CAP_IMG_TX,
	.ops = &udp_ops,
	.ctx = &udp_state,
};

// K_THREAD_DEFINE(udp_channel_thread_id, 2048, udp_channel_thread, NULL, NULL, NULL,
// 		K_PRIO_PREEMPT(K_LOWEST_APPLICATION_THREAD_PRIO), 0, 0);
