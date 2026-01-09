#include "message_router.h"
#include "serial_log.h"

/* External queue declarations - defined in threads */
extern osMessageQueueId_t ifc_msg_queue;
extern osMessageQueueId_t cfc_msg_queue;
extern osMessageQueueId_t capture_msg_queue;
extern osMessageQueueId_t jpeg_msg_queue;
extern osMessageQueueId_t spi_channel_queue;

/**
 * @brief Get task queue by task ID
 * @param task_id Task identifier (TASK_xxx)
 * @return osMessageQueueId_t Queue handle, or NULL if invalid
 */
static osMessageQueueId_t get_task_queue_by_id(uint8_t task_id) {
    switch (task_id) {
        case TASK_IMAGE_FLOW_COORD:
            return ifc_msg_queue;
        case TASK_CONTROL_FLOW_COORD:
            return cfc_msg_queue;
        case TASK_DCMI_CAPTURE:
            return capture_msg_queue;
        case TASK_JPEG_CONVERT:
            return jpeg_msg_queue;
        case TASK_SPI_CHANNEL:
            return spi_channel_queue;
        default:
            return NULL;
    }
}

int route_message(const MSG_T *msg) {
    if (!msg) {
        return -1;
    }

    /* Determine target task: if ack != 0, route to src_task, else dest_task */
    uint8_t target_task = (msg->ack != 0) ? msg->src_task : msg->dest_task;

    /* Get destination queue */
    osMessageQueueId_t target_queue = get_task_queue_by_id(target_task);
    if (!target_queue) {
        uprintf("Router: no queue for task 0x%02X\r\n", target_task);
        return -1;
    }

    /* Route message to queue */
    osStatus_t status = osMessageQueuePut(target_queue, msg, 0, osWaitForever);
    if (status != osOK) {
        uprintf("Router: failed to route msg to task 0x%02X (status=%d)\r\n", target_task, status);
        return -1;
    }

    return 0;
}
