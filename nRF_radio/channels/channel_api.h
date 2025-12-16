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

struct channel_ops {
	int (*send)(void *ctx, const uint8_t *buf, uint16_t len,
		    enum channel_payload_type type, uint8_t priority);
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

struct chan_msg {
	const uint8_t *buf;
	uint16_t len;
	enum channel_payload_type payload_type;
	uint8_t priority;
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

#endif /* CHANNEL_API_H */
