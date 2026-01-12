#include "control_flow_coordinator.h"
#include "external_message_handler.h"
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
    uint32_t test_msg_counter;
    time_t last_test_msg_time;
} control_flow_state_t;

static control_flow_state_t control_flow_state = {0};
static bool uptime_sent = true;

static void request_16b_control(void) {
    MSG_T req = msg_create_internal(TASK_CONTROL_FLOW_COORD, TASK_SPI_CHANNEL, 
                                     CMD_EXEC, PARAM_EXEC_EXPECT_RECV);
    req.shared_buf.index = SHARED_BUF_CTRL_RX;
    req.shared_buf.size = sizeof(MSG_T);
    req.p2 = 1;  /* Indicate first chunk */
    msg_queue_put(g_spi_channel_task_queue, &req, req.priority, 100);
}

static void send_test_control_message(void) {
    control_flow_state_t *state = &control_flow_state;
    
    /* Create GET_UPTIME message in shared TX buffer */
    uint8_t *ctrl_buf = shared_buf_get(SHARED_BUF_CTRL_TX);
    MSG_T *get_uptime_msg = (MSG_T *)ctrl_buf;
    
    /* Build GET_UPTIME request message */
    msg_init(get_uptime_msg);
    get_uptime_msg->msg_id = MSG_RADIO_WCEPCB_GET_UPTIME;
    get_uptime_msg->ack = 0;  /* Request, not response */
    get_uptime_msg->val1_u32 = state->test_msg_counter++;
    
    /* Send via SPI channel */
    MSG_T req;
    msg_init(&req);
    req.src_task = TASK_CONTROL_FLOW_COORD;
    req.dest_task = TASK_SPI_CHANNEL;
    req.cmd = CMD_EXEC;
    req.param = PARAM_EXEC_SEND; 
    req.shared_buf.index = SHARED_BUF_CTRL_TX;  /* Buffer ID */
    req.shared_buf.size = sizeof(MSG_T);  /* Size */
    
    if (msg_queue_put(g_spi_channel_task_queue, &req, PRIO_NORMAL, 100) == 0) {
        LOG_INFO("CFC: Put GET_UPTIME request #%u", get_uptime_msg->val1_u32);
    } else {
        LOG_ERROR("CFC: Failed to put GET_UPTIME request");
    }
}

/* Handle CMD_EXEC operations */
static void handle_exec(MSG_T *msg) {
    switch (msg->param) {
        case PARAM_EXEC_RECV:
            /* Handle 16B control frame received from SPI */
            if (msg->ack > 0) {
                /* Successfully received control MSG_T from STM32 into SHARED_BUF_CTRL_RX */
                uint8_t *ctrl_buf = shared_buf_get(SHARED_BUF_CTRL_RX);
                MSG_T *ctrl_msg = (MSG_T *)ctrl_buf;
                
                if (!is_valid_msg(ctrl_msg)) {
                    LOG_WARN("CFC: invalid 16B message, requesting next");
                    request_16b_control();
                    break;
                }
                
                LOG_DEBUG("CFC: 16B control received %08X", ctrl_msg->msg_id);
                
                /* Process external message */
                int result = process_external_msg(ctrl_msg);
                
                if (result == 1) {
                    /* Message handled, request next control */
                    request_16b_control();
                } else if (result == 2) {
                    /* Response needs to be sent back */
                    LOG_DEBUG("CFC: Sending response via SPI");
                    MSG_T tx_req;
                    msg_init(&tx_req);
                    tx_req.src_task = TASK_CONTROL_FLOW_COORD;
                    tx_req.dest_task = TASK_SPI_CHANNEL;
                    tx_req.cmd = CMD_EXEC;
                    tx_req.param = PARAM_EXEC_SEND;
                    tx_req.shared_buf.index = SHARED_BUF_CTRL_RX;  /* Send from RX buffer */
                    tx_req.shared_buf.size = sizeof(MSG_T);
                    msg_queue_put(g_spi_channel_task_queue, &tx_req, PRIO_NORMAL, 100);
                    /* Don't request next - wait for send ACK */
                } else if (result == 0) {
                    /* Waiting for more processing (e.g., IFC ACK), don't request next yet */
                    LOG_DEBUG("CFC: Waiting for downstream processing");
                } else {
                    /* Error, request next */
                    LOG_ERROR("CFC: External message processing error, requesting next");
                    request_16b_control();
                }
            } else {
                /* SPI receive failed */
                LOG_ERROR("CFC: SPI receive failed, requesting next");
                request_16b_control();
            }
            break;
            
        case PARAM_EXEC_SEND:
            /* Handle SEND acknowledgment */
            if (msg->ack > 0) {
                /* Check if we sent from RX buffer (response) or TX buffer (request) */
                if (msg->shared_buf.index == SHARED_BUF_CTRL_RX) {
                    /* Sent a response, now re-arm for next control message */
                    LOG_DEBUG("CFC: Response sent successfully, re-arming RX");
                    request_16b_control();
                } else {
                    /* Sent a request (GET_UPTIME), just mark as sent */
                    uptime_sent = true;
                    LOG_DEBUG("CFC: GET_UPTIME request sent successfully");
                }
            } else {
                LOG_ERROR("CFC: Send failed");
                /* Re-arm on error */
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
        
        case PARAM_EXEC_EXPECT_RECV:
            /* SPI channel configured to expect control RX */
            LOG_DEBUG("CFC: SPI channel ready for control RX");
            msg->ack = 1;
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
    
    LOG_INFO("Control flow coordinator thread started");
    
    /* Initialize test message timing */
    state->test_msg_counter = 0;
    state->last_test_msg_time = time(NULL);
    
    while (state->running) {
        MSG_T msg = {0};
        uint8_t prio = 0;
        int ret = msg_queue_get(g_control_flow_task_queue, &msg, &prio, 500);
        
        /* Send periodic GET_UPTIME requests every 5 seconds */
        time_t now = time(NULL);
        if (difftime(now, state->last_test_msg_time) >= 1) {
            if (uptime_sent) {
                uptime_sent = false;
                send_test_control_message();
            }
            state->last_test_msg_time = now;
        }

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
