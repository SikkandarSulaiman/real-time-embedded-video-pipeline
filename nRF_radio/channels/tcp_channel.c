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

K_MSGQ_DEFINE(tcp_chan_q, sizeof(struct chan_msg), 32, 4);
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

static int tcp_send(void *ctx, struct chan_msg *msg)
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
	
	return k_msgq_put(s->q, msg, K_NO_WAIT);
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
		return -errno;
	}
	if (connect(fd, (struct sockaddr *)&server, sizeof(server)) == 0) {
		s->sock_fd = fd;
		LOG_INF("tcp connected to %s:%d", CONFIG_APP_TCP_SERVER_IP, CONFIG_APP_TCP_SERVER_PORT);
		return 0;
	}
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
		if (!atomic_get(&tcp_state.enabled)) {
			if (tcp_state.sock_fd >= 0) {
				close(tcp_state.sock_fd);
				tcp_state.sock_fd = -1;
			}
			k_sleep(K_MSEC(50));
			continue;
		}

		if (tcp_state.sock_fd < 0) {
			if (tcp_try_connect(&tcp_state) < 0) {
				k_sleep(K_MSEC(100));
				continue;
			}
		}

		while (k_msgq_get(tcp_state.q, &msg, K_NO_WAIT) == 0) {
			if (tcp_state.sock_fd >= 0 && msg.buf && msg.len) {
				/* Mark message as sending */
				atomic_set(&msg.status, CHAN_MSG_SENDING);
				
				/* Send all bytes, handling partial sends */
				uint16_t total_sent = 0;
				int retries = 0;
				const int MAX_RETRIES = 3;
				
				while (total_sent < msg.len) {
					ssize_t sent = send(tcp_state.sock_fd, 
							   msg.buf + total_sent, 
							   msg.len - total_sent, 0);
					
					if (sent > 0) {
						total_sent += sent;
					} else if (sent == 0) {
						/* Send returned 0, connection may be closing */
						LOG_WRN("tcp send returned 0 at %d/%d bytes", 
							total_sent, msg.len);
						break;
					} else {
						/* sent < 0: error */
						if (errno == EAGAIN || errno == EWOULDBLOCK) {
							retries++;
							if (retries > MAX_RETRIES) {
								LOG_ERR("tcp send timeout (%d retries)", retries);
								close(tcp_state.sock_fd);
								tcp_state.sock_fd = -1;
								break;
							}
							k_sleep(K_USEC(100));
						} else {
							LOG_ERR("tcp send failed at %d/%d bytes (%d)", 
								total_sent, msg.len, errno);
							close(tcp_state.sock_fd);
							tcp_state.sock_fd = -1;
							break;
						}
					}
				}
				
				/* Determine final status */
				enum chan_msg_status final_status = CHAN_MSG_FAILED;
				if (total_sent == msg.len) {
					final_status = CHAN_MSG_COMPLETE;
				}
				
				atomic_set(&msg.status, final_status);
				
				/* Signal completion via callback or semaphore */
				if (msg.send_cb != NULL) {
					msg.send_cb(&msg, final_status);
				}
				if (msg.send_done != NULL) {
					k_sem_give(msg.send_done);
				}
			}
		}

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
	.send = tcp_send,
	.read = NULL,
	.register_cmd_rx = tcp_register_cmd_rx,
};

struct channel tcp_channel = {
	.kind = CH_TCP,
	.caps = CAP_IMG_TX | CAP_CMD_TX | CAP_CMD_RX,
	.ops = &tcp_ops,
	.ctx = &tcp_state,
};

// K_THREAD_DEFINE(tcp_channel_thread_id, 2048, tcp_channel_thread, NULL, NULL, NULL,
// 		K_PRIO_PREEMPT(K_LOWEST_APPLICATION_THREAD_PRIO), 0, 0);
