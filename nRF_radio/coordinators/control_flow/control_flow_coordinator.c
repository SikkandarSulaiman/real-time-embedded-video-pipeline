/**
 * Control Flow Coordinator for nRF/Zephyr
 * Migrated from Raspberry Pi radio_v2
 * Handles control messages and external message routing
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include "coordinators.h"
#include "external_message_handler.h"
#include "../utils/message_router.h"
#include "gpio_handler.h"
#include "message.h"
#include <stdbool.h>
#include <string.h>

LOG_MODULE_REGISTER(control_flow_coord, LOG_LEVEL_DBG);

/* Thread stack size */
#define CFC_THREAD_STACK_SIZE 2560
#define CFC_THREAD_PRIORITY 5
#define CFC_PERIODIC_TICK_MS 100

/* Message queues */
#define QUEUE_SIZE 32
#define MSG_SIZE sizeof(MSG_T)

/* Control Flow Coordinator task queue */
K_MSGQ_DEFINE(control_flow_task_queue, MSG_SIZE, QUEUE_SIZE, 4);

/* External message queues (for SPI control messages) */
K_MSGQ_DEFINE(external_rx_queue, MSG_SIZE, QUEUE_SIZE, 4);
K_MSGQ_DEFINE(external_tx_queue, MSG_SIZE, QUEUE_SIZE, 4);

/* SPI channel queue (forward declared - defined in spi_channel.c) */
extern struct k_msgq spi_channel_queue;

/* Thread control */
static struct k_thread cfc_thread_data;
static K_THREAD_STACK_DEFINE(cfc_thread_stack, CFC_THREAD_STACK_SIZE);
static bool cfc_running = false;
static bool cfc_external_gate_open = false;
static struct k_timer cfc_periodic_timer;

static void cfc_periodic_timer_handler(struct k_timer *timer_id)
{
    ARG_UNUSED(timer_id);

    if (cfc_external_gate_open) {
        external_msg_handler_periodic_task();
    }
}


/**
 * Handle CMD_EXEC operations
 */
static void handle_exec(MSG_T *msg) {
    if (!msg) return;
    
    switch (msg->param) {
        case PARAM_EXEC_RECV_QUEUE:
            /* GPIO interrupt triggered - external message in external_rx_queue */
            LOG_DBG("CFC: RECV_QUEUE notification from SPI");
            if (msg->ack > 0) {
                /* SPI successfully received and queued message */
                handle_external_rx_queue();
            } else {
                LOG_ERR("CFC: SPI RECV_QUEUE failed");
            }
            break;
        
        case PARAM_EXEC_SEND_QUEUE:
            /* Handle SEND_QUEUE acknowledgment from SPI */
            if (msg->ack > 0) {
                LOG_DBG("CFC: SEND_QUEUE completed successfully");
            } else {
                LOG_ERR("CFC: SEND_QUEUE failed");
            }
            break;

        case PARAM_EXEC_IMAGE_READY:
            /* Mark this msg internal since this msg need not be acked/returned */
            LOG_DBG("CFC: IMAGE_READY received from IFC");
            msg->origin = ORIGIN_INTERNAL;
            msg->src_task = TASK_IMAGE_FLOW_COORD;
            msg->dest_task = TASK_IMAGE_FLOW_COORD;
            msg->priority = PRIO_VERY_HIGH;
            route_message(msg);
            break;
        
        case PARAM_EXEC_FRAME_PASS:
            /* FRAME_PASS completion acknowledgment from IFC */
            LOG_DBG("CFC: FRAME_PASS ack received from IFC (ack=%d)", msg->ack);
            break;

        case PARAM_EXEC_STREAM_ON:
            /* STREAM_ON acknowledgment from WCEPCB via SPI */
            LOG_DBG("CFC: generating STREAM_ON to WCEPCB");
            cfc_external_gate_open = true;
            break;
            
        default:
            LOG_WRN("CFC: unhandled exec param 0x%02X", msg->param);
            msg->ack = -1;
            break;
    }
}

/**
 * Control flow coordinator thread - message pump
 */
static void control_flow_coordinator_thread(void *arg1, void *arg2, void *arg3) {
    ARG_UNUSED(arg1);
    ARG_UNUSED(arg2);
    ARG_UNUSED(arg3);
    
    MSG_T msg;
    
    LOG_INF("CFC: Control flow coordinator thread started");
    
    /* Initialize external message handler */
    external_msg_handler_init();
    
    LOG_INF("CFC: Thread ready, waiting for messages...");
    
    while (cfc_running) {
        /* Periodic work is timer-driven; queue wait can block indefinitely. */
        int ret = k_msgq_get(&control_flow_task_queue, &msg, K_FOREVER);
        if (ret != 0) {
            continue;
        }
        
        /* Process message based on cmd */
        switch (msg.cmd) {
            case CMD_INIT:
                LOG_DBG("CFC: INIT");
                msg.ack = 1;
                break;
                
            case CMD_START:
                LOG_INF("CFC: START - Enabling GPIO interrupts after all init stages complete...");
                if (gpio_ctrl_frame_handler_init() == 0) {
                    LOG_INF("CFC: GPIO interrupts enabled (P0.2, P0.3)");
                    LOG_INF("CFC: Beginning PING handshake with WCEPCB...");
                    k_timer_start(&cfc_periodic_timer, K_MSEC(CFC_PERIODIC_TICK_MS), K_MSEC(CFC_PERIODIC_TICK_MS));
                    msg.ack = 1;
                } else {
                    LOG_ERR("CFC: GPIO interrupt enable failed");
                    msg.ack = -1;
                }
                break;
                
            case CMD_STOP:
                LOG_INF("CFC: STOP");
                k_timer_stop(&cfc_periodic_timer);
                cfc_running = false;  /* Exit thread loop */
                msg.ack = 1;
                break;
                
            case CMD_EXEC:
                handle_exec(&msg);
                break;
                
            default:
                LOG_WRN("CFC: unhandled cmd 0x%02X", msg.cmd);
                msg.ack = -1;
                break;
        }
        
        /* Route response if needed */
        /* Only route if CFC is NOT the originator (responses to CFC's requests stay here) */
        if (msg.ack != 0 && msg.src_task != TASK_CONTROL_FLOW_COORD) {
            route_message(&msg);
        }
    }
    
    LOG_INF("CFC: Control flow coordinator thread stopped");
}

/**
 * Initialize control flow coordinator
 */
int control_flow_coordinator_init(void) {
    cfc_running = true;
    cfc_external_gate_open = false;
    k_timer_init(&cfc_periodic_timer, cfc_periodic_timer_handler, NULL);
    
    /* Create thread */
    k_thread_create(&cfc_thread_data, cfc_thread_stack,
                    K_THREAD_STACK_SIZEOF(cfc_thread_stack),
                    control_flow_coordinator_thread,
                    NULL, NULL, NULL,
                    CFC_THREAD_PRIORITY, 0, K_NO_WAIT);
    
    k_thread_name_set(&cfc_thread_data, "control_flow");
    
    LOG_INF("CFC: Control flow coordinator initialized");
    return 0;
}

/**
 * Get CFC task queue (for other modules to send messages)
 */
struct k_msgq* control_flow_coordinator_get_queue(void) {
    return &control_flow_task_queue;
}
