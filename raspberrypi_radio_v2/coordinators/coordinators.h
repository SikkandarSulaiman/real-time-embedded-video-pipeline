#ifndef COORDINATORS_H
#define COORDINATORS_H

#include <stdint.h>
#include <stdbool.h>
#include "../channels/channel_api.h"

/* Application command types for control flow */
enum app_command_type {
    APP_CMD_START_STREAM = 0,
    APP_CMD_STOP_STREAM,
    APP_CMD_SET_RESOLUTION,
    APP_CMD_HEARTBEAT,
    APP_CMD_HANDSHAKE,
    APP_CMD_STATUS_REQUEST,
    APP_CMD_CAMERA_CONFIG,
    APP_CMD_CUSTOM,
};

/* Application command structure */
struct app_command {
    enum app_command_type type;
    uint8_t payload[64];
    uint32_t payload_len;
};

/* Control Flow Coordinator API */
struct control_flow_coordinator_ops {
    int (*init)(void);
    int (*start)(void);
    int (*stop)(void);
    int (*set_spi_channel)(const channel_t *chan);
    int (*set_network_channel)(const channel_t *chan);
    int (*send_command)(const struct app_command *cmd);
    int (*process_rx_data)(const uint8_t *data, uint32_t len);
};
extern const struct control_flow_coordinator_ops control_flow_coordinator;

/* Image Flow Coordinator API */
struct image_flow_coordinator_ops {
    int (*init)(void);
    int (*start)(void);
    int (*stop)(void);
};
extern const struct image_flow_coordinator_ops image_flow_coordinator;

#endif /* COORDINATORS_H */
