#ifndef TASK_QUEUES_H
#define TASK_QUEUES_H

#include <stdint.h>
#include "msg_queue.h"

/* Task/Entity message queues */
extern msg_queue_t g_main_task_queue;
extern msg_queue_t g_image_flow_task_queue;
extern msg_queue_t g_control_flow_task_queue;
extern msg_queue_t g_spi_channel_task_queue;
extern msg_queue_t g_tcp_channel_task_queue;

/* External message queues for CFC (queue-based vs buffer-based) */
extern msg_queue_t g_external_rx_queue;  /* Messages received from WCEPCB */
extern msg_queue_t g_external_tx_queue;  /* Messages to send to WCEPCB */

/* Initialize all task message queues */
int task_queues_init(void);

/* Cleanup all task message queues */
void task_queues_cleanup(void);

/* Helper function to get task queue by task ID */
msg_queue_t get_task_queue_by_id(uint8_t task_id);

#endif /* TASK_QUEUES_H */
