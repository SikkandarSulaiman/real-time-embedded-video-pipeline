#include "control_flow_coordinator.h"
#include "external_message_handler.h"
#include "gpio_handler.h"
#include "log.h"
#include "msg_queue.h"
#include "threading.h"
#include "task_queues.h"
#include "message_router.h"
#include "shared_buffers.h"
#include "message.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdbool.h>

/* Control flow state */
typedef struct {
    pthread_t thread;
    bool running;
} control_flow_state_t;

static control_flow_state_t control_flow_state = {0};

/* Handle CMD_EXEC operations */
static void handle_exec(MSG_T *msg) {
    
    switch (msg->param) {
        case PARAM_EXEC_RECV_QUEUE:
            /* GPIO interrupt triggered - external message in external_rx_queue */
            LOG_DEBUG("CFC: RECV_QUEUE notification from SPI");
            if (msg->ack > 0) {
                /* SPI successfully received and queued message */
                handle_external_rx_queue();
            } else {
                LOG_ERROR("CFC: SPI RECV_QUEUE failed");
            }
            break;
        
        case PARAM_EXEC_SEND_QUEUE:
            /* Handle SEND_QUEUE acknowledgment from SPI */
            if (msg->ack > 0) {
                LOG_DEBUG("CFC: SEND_QUEUE completed successfully");
            } else {
                LOG_ERROR("CFC: SEND_QUEUE failed");
            }
            break;

        case PARAM_EXEC_IMAGE_READY:
            /* Mark this msg internal since this msg need not be acked/returned */
            LOG_DEBUG("CFC: IMAGE_READY received from IFC");
            msg->origin = ORIGIN_INTERNAL;
            msg->src_task = TASK_IMAGE_FLOW_COORD;
            msg->dest_task = TASK_IMAGE_FLOW_COORD;
            msg->priority = PRIO_VERY_HIGH;
            route_message(msg);
            break;
        
        case PARAM_EXEC_FRAME_PASS:
            /* FRAME_PASS completion acknowledgment from IFC - ignore */
            LOG_DEBUG("CFC: FRAME_PASS ack received from IFC (ack=%d)", msg->ack);
            break;
            
        default:
            LOG_WARN("CFC: unhandled exec param 0x%02X", msg->param);
            msg->ack = -1;
            break;
    }
}

/* Control flow coordinator thread - simple message pump */
void* control_flow_coordinator_thread(void *arg) {
    (void)arg;
    control_flow_state_t *state = &control_flow_state;
    MSG_T msg = {0};
    uint8_t prio = 0;

    LOG_INFO("Control flow coordinator thread started");
    
    /* Initialize external message handler */
    external_msg_handler_init();
    LOG_INFO("CFC: Thread ready, waiting for START command...");
    
    while (state->running) {
        int ret = msg_queue_get(g_control_flow_task_queue, &msg, &prio, 10);

        if (ret < 0) {
            /* Timeout - no message received */
            /* Call periodic task for PING/UPTIME cycle */
            external_msg_handler_periodic_task();
            continue;
        }

        /* Process message based on cmd */
        switch (msg.cmd) {
            case CMD_INIT:
                LOG_DEBUG("Control flow: INIT");
                msg.ack = 1;
                break;
                
            case CMD_START:
                LOG_INFO("Control flow: START - Beginning PING handshake with WCEPCB...");
                external_msg_handler_set_started(true);
                msg.ack = 1;
                break;
                
            case CMD_STOP:
                LOG_INFO("Control flow: STOP");
                state->running = false;  /* Exit thread loop */
                msg.ack = 1;
                break;
                
            case CMD_EXEC:
                handle_exec(&msg);
                break;
                
            default:
                LOG_WARN("Control flow: unhandled cmd 0x%02X", msg.cmd);
                msg.ack = -1;
                break;
        }
        
        /* Route response if needed */
        /* Only route if CFC is NOT the originator (responses to CFC's requests stay here) */
        if (msg.ack != 0 && msg.src_task != TASK_CONTROL_FLOW_COORD) {
            route_message(&msg);
        }
    }
    
    LOG_INFO("Control flow coordinator thread stopped");
    return NULL;
}

/* API Implementation */
static int control_flow_init(void) {
    control_flow_state_t *state = &control_flow_state;
    
    memset(state, 0, sizeof(*state));
    state->running = true;
    
    /* Create and start thread */
    if (thread_create(&state->thread, control_flow_coordinator_thread, NULL, "control_flow") != 0) {
        LOG_ERROR("Failed to create control flow thread");
        state->running = false;
        return -1;
    }
    
    LOG_INFO("Control flow coordinator initialized and thread started");
    return 0;
}

/* Public API */
const struct control_flow_coordinator_ops control_flow_coordinator = {
    .init = control_flow_init,
};
