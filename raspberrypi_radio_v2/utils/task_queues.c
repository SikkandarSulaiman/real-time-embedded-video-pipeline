#include "task_queues.h"
#include "msg_queue.h"
#include "log.h"
#include "message.h"

/* Global task message queues */
msg_queue_t g_main_task_queue = NULL;
msg_queue_t g_image_flow_task_queue = NULL;
msg_queue_t g_control_flow_task_queue = NULL;
msg_queue_t g_spi_channel_task_queue = NULL;
msg_queue_t g_tcp_channel_task_queue = NULL;

/* External message queues for control flow */
msg_queue_t g_external_rx_queue = NULL;  /* Messages from WCEPCB */
msg_queue_t g_external_tx_queue = NULL;  /* Messages to WCEPCB */

/* Initialize all task message queues */
int task_queues_init(void) {
    LOG_INFO("Initializing task message queues...");
    
    /* Create message queues for each task/entity (32 slots, MSG_T sized messages) */
    g_main_task_queue = msg_queue_new(32, sizeof(MSG_T));
    if (!g_main_task_queue) {
        LOG_ERROR("Failed to create main task queue");
        return -1;
    }
    
    g_image_flow_task_queue = msg_queue_new(32, sizeof(MSG_T));
    if (!g_image_flow_task_queue) {
        LOG_ERROR("Failed to create image_flow task queue");
        goto cleanup;
    }

    g_control_flow_task_queue = msg_queue_new(32, sizeof(MSG_T));
    if (!g_control_flow_task_queue) {
        LOG_ERROR("Failed to create control_flow task queue");
        goto cleanup;
    }
    
    g_spi_channel_task_queue = msg_queue_new(32, sizeof(MSG_T));
    if (!g_spi_channel_task_queue) {
        LOG_ERROR("Failed to create SPI channel task queue");
        goto cleanup;
    }
    
    g_tcp_channel_task_queue = msg_queue_new(32, sizeof(MSG_T));
    if (!g_tcp_channel_task_queue) {
        LOG_ERROR("Failed to create TCP channel task queue");
        goto cleanup;
    }
    
    /* Create external message queues for control flow (8 slots) */
    g_external_rx_queue = msg_queue_new(8, sizeof(MSG_T));
    if (!g_external_rx_queue) {
        LOG_ERROR("Failed to create external RX queue");
        goto cleanup;
    }
    
    g_external_tx_queue = msg_queue_new(16, sizeof(MSG_T));
    if (!g_external_tx_queue) {
        LOG_ERROR("Failed to create external TX queue");
        goto cleanup;
    }
    
    LOG_INFO("Task message queues initialized successfully");
    return 0;

cleanup:
    if (g_main_task_queue) msg_queue_delete(g_main_task_queue);
    if (g_image_flow_task_queue) msg_queue_delete(g_image_flow_task_queue);
    if (g_control_flow_task_queue) msg_queue_delete(g_control_flow_task_queue);
    if (g_spi_channel_task_queue) msg_queue_delete(g_spi_channel_task_queue);
    if (g_tcp_channel_task_queue) msg_queue_delete(g_tcp_channel_task_queue);
    if (g_external_rx_queue) msg_queue_delete(g_external_rx_queue);
    if (g_external_tx_queue) msg_queue_delete(g_external_tx_queue);
    return -1;
}

/* Cleanup all task message queues */
void task_queues_cleanup(void) {
    LOG_INFO("Cleaning up task message queues...");
    
    if (g_main_task_queue) {
        msg_queue_delete(g_main_task_queue);
        g_main_task_queue = NULL;
    }
    if (g_image_flow_task_queue) {
        msg_queue_delete(g_image_flow_task_queue);
        g_image_flow_task_queue = NULL;
    }
    if (g_control_flow_task_queue) {
        msg_queue_delete(g_control_flow_task_queue);
        g_control_flow_task_queue = NULL;
    }
    if (g_spi_channel_task_queue) {
        msg_queue_delete(g_spi_channel_task_queue);
        g_spi_channel_task_queue = NULL;
    }
    if (g_tcp_channel_task_queue) {
        msg_queue_delete(g_tcp_channel_task_queue);
        g_tcp_channel_task_queue = NULL;
    }
    if (g_external_rx_queue) {
        msg_queue_delete(g_external_rx_queue);
        g_external_rx_queue = NULL;
    }
    if (g_external_tx_queue) {
        msg_queue_delete(g_external_tx_queue);
        g_external_tx_queue = NULL;
    }
    
    LOG_INFO("Task message queues cleaned up");
}

/* Helper function to get task queue by task ID */
msg_queue_t get_task_queue_by_id(uint8_t task_id) {
    switch (task_id) {
        case TASK_MAIN:
            return g_main_task_queue;
        case TASK_IMAGE_FLOW_COORD:
            return g_image_flow_task_queue;
        case TASK_CONTROL_FLOW_COORD:
            return g_control_flow_task_queue;
        case TASK_SPI_CHANNEL:
            return g_spi_channel_task_queue;
        case TASK_TCP_CHANNEL:
            return g_tcp_channel_task_queue;
    default:
        return NULL;
    }
}
