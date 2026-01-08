#include "control_flow_coordinator.h"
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

static bool ctrl_msg_valid(const MSG_T *msg) {
    return msg &&
           msg->start_byte == MSG_START_BYTE &&
           msg->end_byte == MSG_END_BYTE;
}

static void request_16b_control(void) {
    MSG_T req = msg_create_internal(TASK_CONTROL_FLOW_COORD, TASK_SPI_CHANNEL, 
                                     CMD_EXEC, PARAM_EXEC_RECV);
    req.shared_buf.index = SHARED_BUF_16B_MSGFRAME;
    req.shared_buf.size = sizeof(MSG_T);
    req.p2 = 1;  /* Indicate first chunk */
    msg_queue_put(g_spi_channel_task_queue, &req, req.priority, 100);
}

/* Handle CMD_EXEC operations */
static void handle_exec(MSG_T *msg) {
    switch (msg->param) {
        case PARAM_EXEC_RECV:
            /* Handle 16B control frame received from SPI */
            if (msg->ack > 0) {
                /* Successfully received control MSG_T from STM32 into SHARED_BUF_16B_MSGFRAME */
                uint8_t *ctrl_buf = shared_buf_get(SHARED_BUF_16B_MSGFRAME);
                MSG_T *ctrl_msg = (MSG_T *)ctrl_buf;
                
                if (!ctrl_msg_valid(ctrl_msg)) {
                    LOG_WARN("CFC: invalid 16B message, requesting next");
                    request_16b_control();
                    break;
                }
                
                LOG_DEBUG("CFC: 16B control received %08X", ctrl_msg->msg_id);
                
                /* Forward content delivery to image flow coordinator */
                if (ctrl_msg->type == TYPE_CONTENT_DELIVERY ||
                    ctrl_msg->msg_id == MSG_WCEPCB_RADIO_EXEC_IMAGE_READY) {
                    
                    LOG_DEBUG("CFC: IMAGE_READY %d bytes, FRAME_PASS to IFC", ctrl_msg->val1_u32);
                    
                    /* Generate internal FRAME_PASS message for IFC */
                    MSG_T frame_pass = msg_create_internal_ex(
                        TASK_CONTROL_FLOW_COORD, 
                        TASK_IMAGE_FLOW_COORD,
                        CMD_EXEC, 
                        PARAM_EXEC_FRAME_PASS,
                        PRIO_NORMAL,
                        TYPE_CONTENT_DELIVERY
                    );
                    frame_pass.val1_u32 = ctrl_msg->val1_u32;  /* Pass frame size */
                    frame_pass.p2 = ctrl_msg->p2;  /* Pass any additional data */
                    
                    msg_queue_put(g_image_flow_task_queue, &frame_pass, PRIO_NORMAL, 100);
                    /* Don't request next control - wait for IFC to ACK FRAME_PASS */
                } else {
                    /* Other control types - request next immediately */
                    LOG_DEBUG("CFC: non-content msg, requesting next control");
                    request_16b_control();
                }
            } else {
                /* SPI receive failed */
                LOG_ERROR("CFC: SPI receive failed, requesting next");
                request_16b_control();
            }
            break;
            
        case PARAM_EXEC_FRAME_PASS:
            /* Handle FRAME_PASS acknowledgment from IFC */
            if (msg->ack > 0) {
                LOG_DEBUG("CFC: FRAME_PASS ack, rx next control");
                request_16b_control();
            }
            break;
            
        default:
            LOG_WARN("unhandled exec param 0x%02X", msg->param);
            msg->ack = -1;
            break;
    }
}

/* Control flow coordinator thread - simple message pump */
void* control_flow_coordinator_thread(void *arg) {
    (void)arg;
    control_flow_state_t *state = &control_flow_state;
    
    LOG_INFO("Control flow coordinator thread started");
    
    while (state->running) {
        MSG_T msg = {0};
        uint8_t prio = 0;
        int ret = msg_queue_get(g_control_flow_task_queue, &msg, &prio, 500);

        if (ret < 0) {
            continue;
        }

        /* Process message based on cmd */
        switch (msg.cmd) {
            case CMD_INIT:
                LOG_DEBUG("Control flow: INIT");
                msg.ack = 1;
                break;
                
            case CMD_START:
                LOG_INFO("Control flow: START");
                request_16b_control();
                msg.ack = 1;
                break;
                
            case CMD_STOP:
                LOG_INFO("Control flow: STOP");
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
    LOG_INFO("Control flow coordinator initialized");
    return 0;
}

static int control_flow_start(void) {
    control_flow_state_t *state = &control_flow_state;

    memset(state, 0, sizeof(*state));
    state->running = true;
    
    if (thread_create(&state->thread, control_flow_coordinator_thread, NULL, "control_flow") != 0) {
        LOG_ERROR("Failed to create control flow thread");
        state->running = false;
        return -1;
    }
    
    LOG_INFO("Control flow coordinator started");
    return 0;
}

static int control_flow_stop(void) {
    control_flow_state_t *state = &control_flow_state;
    
    state->running = false;
    
    if (state->thread) {
        thread_join(state->thread);
        state->thread = 0;
    }
    
    LOG_INFO("Control flow coordinator stopped");
    return 0;
}

/* Public API */
const struct control_flow_coordinator_ops control_flow_coordinator = {
    .init = control_flow_init,
    .start = control_flow_start,
    .stop = control_flow_stop,
    .set_spi_channel = NULL,
    .set_network_channel = NULL,
    .send_command = NULL,
    .process_rx_data = NULL,
};
