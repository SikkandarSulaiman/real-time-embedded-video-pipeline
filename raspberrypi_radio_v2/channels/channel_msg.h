#ifndef CHANNEL_MSG_H
#define CHANNEL_MSG_H

#include "channel_api.h"
#include "../utils/msg_queue.h"
#include "../../common/message/message.h"
#include <pthread.h>

/* Channel worker interface - channels process messages asynchronously */

/**
 * Channel message queue interface:
 * - Channels have internal TX message queue for requests
 * - Coordinators send requests to channel TX queue
 * - Channels process and respond to coordinator RX queues
 * - Each channel owns RX/TX worker threads internally
 */

/* Get the message queue for sending requests to a channel */
msg_queue_t channel_get_tx_queue(const channel_t *chan);

/* Register a coordinator's RX queue with the channel */
int channel_register_rx_queue(const channel_t *chan, uint8_t coordinator_id, msg_queue_t rx_queue);

/* Unregister a coordinator's RX queue from the channel */
int channel_unregister_rx_queue(const channel_t *chan, uint8_t coordinator_id);

/* Start channel worker threads (called after setup) */
int channel_start_workers(const channel_t *chan);

/* Stop channel worker threads (graceful shutdown) */
int channel_stop_workers(const channel_t *chan);

/* Check if channel workers are running */
int channel_workers_running(const channel_t *chan);

#endif /* CHANNEL_MSG_H */
