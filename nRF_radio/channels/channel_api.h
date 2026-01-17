#ifndef CHANNEL_API_H
#define CHANNEL_API_H

#include <zephyr/kernel.h>
#include <stdint.h>
#include <stdbool.h>

enum channel_kind {
	CH_SPI = 0,
	CH_TCP,
	CH_UDP,
	CH_BLE,
};

enum channel_caps {
	CAP_IMG_TX = BIT(0), /* supports image transmit */
	CAP_IMG_RX = BIT(1), /* supports image receive */
	CAP_CMD_TX = BIT(2), /* supports command transmit */
	CAP_CMD_RX = BIT(3), /* supports command receive via callback */
};

enum channel_payload_type {
	CH_PAYLOAD_IMG = 0,
	CH_PAYLOAD_CMD,
};

typedef void (*channel_cmd_rx_cb_t)(enum channel_kind src,
				    const uint8_t *data,
				    uint16_t len,
				    void *user);

/* Message send completion status */
enum chan_msg_status {
	CHAN_MSG_PENDING = 0,    /* Queued, not sent yet */
	CHAN_MSG_SENDING = 1,    /* Currently being transmitted */
	CHAN_MSG_COMPLETE = 2,   /* Successfully sent all data */
	CHAN_MSG_FAILED = 3      /* Send failed (error) */
};

/* Forward declaration for callback typedef */
struct chan_msg;

/* Completion callback: called when send completes (async mode) */
typedef void (*chan_send_complete_cb)(struct chan_msg *msg, int status);

/* Message structure with hybrid synchronization (blocking, async, or polling) */
struct chan_msg {
	const uint8_t *buf;
	uint16_t len;
	enum channel_payload_type payload_type;
	uint8_t priority;
	
	/* BLOCKING mode: Use semaphore for synchronous waits */
	/* Set to NULL for non-blocking operation */
	struct k_sem *send_done;
	
	/* ASYNC mode: Use callback for event notification */
	/* Called by channel thread when send completes (optional) */
	/* If set, called instead of just signaling semaphore */
	chan_send_complete_cb send_cb;
	
	/* User context for callback: passed as-is to send_cb */
	void *user_data;
	
	/* STATUS mode: Poll for non-blocking send status */
	atomic_t status;       /* PENDING, SENDING, COMPLETE, FAILED (chan_msg_status) */
};

struct channel_ops {
	int (*send)(void *ctx, struct chan_msg *msg);
	int (*read)(void *ctx, uint8_t *buf, uint16_t len,
		    enum channel_payload_type type, uint8_t priority);
	void (*register_cmd_rx)(void *ctx, channel_cmd_rx_cb_t cb, void *user);
};

struct channel {
	enum channel_kind kind;
	uint8_t caps;
	const struct channel_ops *ops;
	void *ctx;
};

/* Channel instances */
extern struct channel tcp_channel;
extern struct channel udp_channel;
extern struct channel ble_channel;
extern struct channel spi_channel;

/* Channel control helpers (transport-specific) */
int tcp_channel_set_enabled(bool enable);
bool tcp_channel_is_connected(void);
void tcp_channel_set_rx_enabled(bool enable);
int tcp_channel_connect(void);

/* SPI channel early initialization */
int spi_tx_ready_gpio_early_init(void);

#endif /* CHANNEL_API_H */
