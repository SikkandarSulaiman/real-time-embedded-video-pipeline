#include "message_router.h"
#include "serial_log.h"
#include <stdbool.h>

/* External queue declarations - defined in threads */
extern osMessageQueueId_t master_task_queue;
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
        case TASK_MAIN:
            return master_task_queue;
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

/**
 * @brief Get channel queue by device ID for external messages
 * @param dev Device identifier (SRC_DEV_xxx or DEST_DEV_xxx)
 * @param is_dest_mask True if dev is a destination mask
 * @return osMessageQueueId_t Queue handle, or NULL if invalid
 */
static osMessageQueueId_t get_channel_queue_by_device(uint8_t dev, bool is_dest_mask) {
    if (is_dest_mask) {
        /* dest_dev uses bit masks */
        if (dev & DEST_DEV_RADIO) return spi_channel_queue;
        /* Add other channels as needed */
        return NULL;
    }
    
    /* src_dev uses direct values */
    if (dev == SRC_DEV_RADIO) return spi_channel_queue;
    /* Add other channels as needed */
    return NULL;
}

int route_message(const MSG_T *msg) {
    if ((!msg) || (!is_valid_msg(msg))) {
        return -1;
    }

    osMessageQueueId_t target_queue = NULL;

    /* Check if this is an internal (SCOPE_PRIVATE) or external (SCOPE_SHARED) message */
    if (msg->scope == SCOPE_PRIVATE) {
        /* Internal message: route by task ID */
        uint8_t target_task = (msg->ack != 0) ? msg->src_task : msg->dest_task;
        target_queue = get_task_queue_by_id(target_task);
        
        if (!target_queue) {
            uprintf("Router: no queue for task 0x%02X\r\n", target_task);
            return -1;
        }
    } else {
        /* External message (SCOPE_SHARED): route by device ID to channel */
        uint8_t target_dev = (msg->ack != 0) ? msg->src_dev : msg->dest_dev;
        target_queue = get_channel_queue_by_device(target_dev, msg->ack == 0);
        
        if (!target_queue) {
            uprintf("Router: no queue for device 0x%02X\r\n", target_dev);
            return -1;
        }
    }

    /* Route message to queue */
    osStatus_t status = osMessageQueuePut(target_queue, msg, msg->priority, osWaitForever);
    if (status != osOK) {
        uprintf("Router: failed to route msg (status=%d)\r\n", status);
        return -1;
    }

    return 0;
}
