/**
 * Message Router Implementation for nRF/Zephyr
 * Centralized message routing - matches Raspberry Pi radio_v2
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include "message_router.h"
#include "message.h"

LOG_MODULE_REGISTER(message_router, LOG_LEVEL_DBG);

/* External task queues - referenced from all modules */
extern struct k_msgq main_task_queue;
extern struct k_msgq control_flow_task_queue;
extern struct k_msgq image_flow_task_queue;
extern struct k_msgq spi_channel_queue;
extern struct k_msgq tcp_channel_queue;

/**
 * Get task queue by task ID
 */
static struct k_msgq *get_task_queue(uint8_t task_id)
{
	switch (task_id) {
		case TASK_MAIN:
			return &main_task_queue;
		case TASK_CONTROL_FLOW_COORD:
			return &control_flow_task_queue;
		case TASK_IMAGE_FLOW_COORD:
			return &image_flow_task_queue;
		case TASK_SPI_CHANNEL:
			return &spi_channel_queue;
		case TASK_TCP_CHANNEL:
			return &tcp_channel_queue;
		default:
			return NULL;
	}
}

/**
 * Route message to destination queue based on ack field
 * ack == 0: route to dest_task
 * ack != 0: route back to src_task (response)
 */
int route_message(MSG_T *msg)
{
	if (!msg) {
		LOG_ERR("Router: NULL message");
		return -EINVAL;
	}

	/* Determine target based on ack */
	uint8_t target_task = (msg->ack == 0) ? msg->dest_task : msg->src_task;
	
	struct k_msgq *dest_queue = get_task_queue(target_task);
	if (!dest_queue) {
		LOG_ERR("Router: no queue for task_id=0x%02X", target_task);
		return -ENOENT;
	}

	/* Enqueue message */
	int ret = k_msgq_put(dest_queue, msg, K_NO_WAIT);
	if (ret != 0) {
		LOG_ERR("Router: failed to route to task 0x%02X", target_task);
		return ret;
	}

	LOG_DBG("Router: msg from 0x%02X to 0x%02X, cmd=0x%02X, ack=%d",
	        msg->src_task, target_task, msg->cmd, msg->ack);
	return 0;
}
