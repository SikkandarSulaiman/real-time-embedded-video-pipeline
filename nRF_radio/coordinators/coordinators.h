#ifndef COORDINATORS_H
#define COORDINATORS_H

#include <stdint.h>
#include <stdbool.h>
#include "channel_api.h"

enum app_command_type {
	APP_CMD_START_STREAM = 0,
	APP_CMD_STOP_STREAM,
	APP_CMD_SET_RESOLUTION,
	APP_CMD_HEARTBEAT,
	APP_CMD_INTERNAL_RSSI,
	APP_CMD_CUSTOM,
};

struct app_command {
	enum channel_kind src;
	enum app_command_type type;
	uint8_t payload[16];
	uint8_t len;
};

struct control_flow_coordinator_ops {
	int (*init)(void);
	int (*set_tx_channels)(const struct channel *chan0, const struct channel *chan1);
	int (*set_rx_channels)(const struct channel *chan0, const struct channel *chan1);
};
extern const struct control_flow_coordinator_ops control_flow_coordinator;

/* Internal helper to push RSSI telemetry into the control plane. */
int control_flow_coordinator_post_rssi(int8_t rssi_dbm);

struct image_flow_coordinator_ops {
	int (*init)(void);
	int (*set_tx_channel)(const struct channel *chan);
	int (*set_rx_channel)(const struct channel *chan);
	int (*enable_capture)(bool enable);
};
extern const struct image_flow_coordinator_ops image_flow_coordinator;

#endif /* COORDINATORS_H */
