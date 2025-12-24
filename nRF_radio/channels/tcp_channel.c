#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/socket.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include "channel_api.h"

LOG_MODULE_REGISTER(tcp_channel, LOG_LEVEL_INF);

#ifndef CONFIG_APP_TCP_SERVER_IP
#define CONFIG_APP_TCP_SERVER_IP "192.168.1.100"
#endif
#ifndef CONFIG_APP_TCP_SERVER_PORT
#define CONFIG_APP_TCP_SERVER_PORT 60010
#endif

#define TCP_RX_BUF_SIZE 256

struct tcp_channel_state {
	struct k_msgq *q;
	channel_cmd_rx_cb_t rx_cb;
	void *rx_user;
	int sock_fd;
	atomic_t enabled;
};

K_MSGQ_DEFINE(tcp_chan_q, sizeof(struct chan_msg), 64, 4);
static struct tcp_channel_state tcp_state = {
	.q = &tcp_chan_q,
	.rx_cb = NULL,
	.rx_user = NULL,
	.sock_fd = -1,
	.enabled = ATOMIC_INIT(0),
};

int tcp_channel_set_enabled(bool enable)
{
	atomic_set(&tcp_state.enabled, enable ? 1 : 0);
	if (!enable && tcp_state.sock_fd >= 0) {
		close(tcp_state.sock_fd);
		tcp_state.sock_fd = -1;
	}
	return 0;
}

bool tcp_channel_is_connected(void)
{
	return tcp_state.sock_fd >= 0;
}

void tcp_channel_set_rx_enabled(bool enable)
{
	if (!enable && tcp_state.sock_fd >= 0) {
		shutdown(tcp_state.sock_fd, SHUT_RD);
	}
}

int tcp_channel_connect(void)
{
	tcp_channel_set_enabled(true);
	return 0;
}

/* Forward declaration */
static int tcp_send_sync(struct tcp_channel_state *s, struct chan_msg *msg);

static int tcp_send_async(void *ctx, struct chan_msg *msg)
{
	struct tcp_channel_state *s = ctx;
	if (s->sock_fd < 0) {
		return -ENOTCONN;
	}
	if (!msg || !msg->buf || msg->len == 0) {
		return -EINVAL;
	}
	
	/* Initialize status */
	atomic_set(&msg->status, CHAN_MSG_PENDING);
	
	// return k_msgq_put(s->q, msg, K_NO_WAIT);
	return tcp_send_sync(s, msg);
}

static int tcp_send_sync(struct tcp_channel_state *s, struct chan_msg *msg)
{
	if (s->sock_fd < 0 || !msg || !msg->buf || msg->len == 0) {
		return -EINVAL;
	}

	/* Mark message as sending */
	atomic_set(&msg->status, CHAN_MSG_SENDING);
	
	/* Send all bytes (blocking socket) */
	uint16_t total_sent = 0;
	
	while (total_sent < msg->len) {
		ssize_t sent = send(s->sock_fd, msg->buf + total_sent, msg->len - total_sent, 0);

		if (sent > 0) {
			total_sent += sent;
		} else if (sent == 0) {
			/* Send returned 0, connection may be closing */
			LOG_WRN("tcp send returned 0 at %d/%d bytes", 
				total_sent, msg->len);
			break;
		} else {
			/* Send error - close connection and update state */
			LOG_ERR("tcp send failed at %d/%d bytes (%d)", 
				total_sent, msg->len, errno);
			close(s->sock_fd);
			s->sock_fd = -1;  /* Update actual state, not copy */
			break;
		}
	}
	
	/* Determine final status */
	enum chan_msg_status final_status = CHAN_MSG_FAILED;
	if (total_sent == msg->len) {
		final_status = CHAN_MSG_COMPLETE;
	}
	
	atomic_set(&msg->status, final_status);
	
	/* Signal completion via callback or semaphore */
	if (msg->send_cb != NULL) {
		msg->send_cb(msg, final_status);
	}
	if (msg->send_done != NULL) {
		k_sem_give(msg->send_done);
	}

	return total_sent;
}

static void tcp_register_cmd_rx(void *ctx, channel_cmd_rx_cb_t cb, void *user)
{
	struct tcp_channel_state *s = ctx;
	s->rx_cb = cb;
	s->rx_user = user;
}

static int tcp_try_connect(struct tcp_channel_state *s)
{
	struct sockaddr_in server = {
		.sin_family = AF_INET,
		.sin_port = htons(CONFIG_APP_TCP_SERVER_PORT),
	};
	if (inet_pton(AF_INET, CONFIG_APP_TCP_SERVER_IP, &server.sin_addr) <= 0) {
		LOG_ERR("tcp invalid server IP");
		return -EINVAL;
	}
	
	int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (fd < 0) {
		LOG_ERR("tcp socket creation failed: %d", errno);
		return -errno;
	}
	
	/* Enable TCP_NODELAY to disable Nagle's algorithm for lower latency */
	int flag = 1;
	if (setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &flag, sizeof(flag)) < 0) {
		LOG_WRN("Failed to set TCP_NODELAY: %d", errno);
	}
	
	/* Attempt to connect */
	if (connect(fd, (struct sockaddr *)&server, sizeof(server)) == 0) {
		s->sock_fd = fd;
		LOG_INF("tcp connected to %s:%d", 
			CONFIG_APP_TCP_SERVER_IP, CONFIG_APP_TCP_SERVER_PORT);
		return 0;
	}
	
	LOG_DBG("tcp connect attempt failed (%d), will retry...", errno);
	int err = -errno;
	close(fd);
	return err;
}

static void tcp_channel_thread(void *, void *, void *)
{
	struct chan_msg msg;
#if 0
	uint8_t rxbuf[TCP_RX_BUF_SIZE];
#endif
	for (;;) {
		if (tcp_state.sock_fd < 0) {
			if (tcp_try_connect(&tcp_state) < 0) {
				k_sleep(K_MSEC(100));
				continue;
			}
		}

		while (k_msgq_get(tcp_state.q, &msg, K_NO_WAIT) == 0) {
			tcp_send_sync(&tcp_state, &msg);
		}

		k_yield();

#if 0
		ssize_t r = recv(tcp_state.sock_fd, rxbuf, sizeof(rxbuf), MSG_DONTWAIT);
		if (r > 0) {
			if (tcp_state.rx_cb) {
				tcp_state.rx_cb(CH_TCP, rxbuf, (uint16_t)r, tcp_state.rx_user);
			}
		} else if (r == 0) {
			LOG_INF("tcp server closed connection");
			close(tcp_state.sock_fd);
			tcp_state.sock_fd = -1;
		} else {
			if (errno != EAGAIN && errno != EWOULDBLOCK) {
				LOG_ERR("tcp recv failed (%d)", errno);
				close(tcp_state.sock_fd);
				tcp_state.sock_fd = -1;
			}
		}
#endif

	}
}

static const struct channel_ops tcp_ops = {
	.send = tcp_send_async,
	.read = NULL,
	.register_cmd_rx = tcp_register_cmd_rx,
};

struct channel tcp_channel = {
	.kind = CH_TCP,
	.caps = CAP_IMG_TX | CAP_CMD_TX | CAP_CMD_RX,
	.ops = &tcp_ops,
	.ctx = &tcp_state,
};

K_THREAD_DEFINE(tcp_channel_thread_id, 2048, tcp_channel_thread, NULL, NULL, NULL,
		K_PRIO_PREEMPT(K_LOWEST_APPLICATION_THREAD_PRIO), 0, 0);
