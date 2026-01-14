#include "message_router.h"
#include "task_queues.h"
#include "msg_queue.h"
#include "log.h"

static msg_queue_t route_by_device(uint8_t dev, bool is_dest_mask) {
    if (is_dest_mask) {
        if (dev & DEST_DEV_WCEPCB) return g_spi_channel_task_queue;
        if (dev & DEST_DEV_RECVR) return g_tcp_channel_task_queue;
        if (dev & DEST_DEV_RADIO) return g_control_flow_task_queue;
        return NULL;
    }

    if (dev == SRC_DEV_WCEPCB) return g_spi_channel_task_queue;
    if (dev == SRC_DEV_RECVR) return g_tcp_channel_task_queue;
    if (dev == SRC_DEV_RADIO) return g_control_flow_task_queue;
    return NULL;
}

int route_message(MSG_PTR msg) {
    if (!msg) {
        return -1;
    }

    if (msg->origin == ORIGIN_INTERNAL) {
        uint8_t target_id = (msg->ack == 0) ? msg->dest_task : msg->src_task;
        msg_queue_t q = get_task_queue_by_id(target_id);
        if (!q) {
            LOG_ERROR("Router: no queue for task_id=0x%02X", target_id);
            return -1;
        }
        return msg_queue_put(q, msg, msg->priority, 100);
    }

    /* Shared/external: route by device ID */
    uint8_t target_dev = (msg->ack == 0) ? msg->dest_dev : msg->src_dev;
    msg_queue_t q = route_by_device(target_dev, msg->ack == 0);
    if (!q) {
        LOG_ERROR("Router: no queue for dev_id=0x%02X", target_dev);
        return -1;
    }
    return msg_queue_put(q, msg, msg->priority, 100);
}
