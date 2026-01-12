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
    bool started;           /* Track if coordinator has been started */
    bool wcepcb_connected;  /* Track if WCEPCB responded to PING */
    bool ping_sent;         /* Track if PING was sent */
    time_t ping_send_time;  /* When PING was sent */
    bool send_pending;      /* Track if SPI send is in progress */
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

/**
 * Called by external_message_handler when PING is acknowledged
 */
void set_wcepcb_connected(bool connected) {
    control_flow_state.wcepcb_connected = connected;
    if (connected) {
        LOG_INFO("CFC: WCEPCB connection established");
    } else {
        LOG_WARN("CFC: WCEPCB connection lost");
    }
}

static void send_ping_message(void) {
    control_flow_state_t *state = &control_flow_state;
    
    /* Don't send if previous send still pending */
    if (state->send_pending) {
        return;
    }
    
    /* Create PING message in shared TX buffer */
    uint8_t *ctrl_buf = shared_buf_get(SHARED_BUF_CTRL_TX);
    MSG_T *ping_msg = (MSG_T *)ctrl_buf;
    
    /* Build PING request message */
    msg_init(ping_msg);
    ping_msg->msg_id = MSG_RADIO_WCEPCB_PING;
    ping_msg->ack = 0;  /* Request, not response */
    
    /* Send via SPI channel */
    MSG_T req;
    msg_init(&req);
    req.src_task = TASK_CONTROL_FLOW_COORD;
    req.dest_task = TASK_SPI_CHANNEL;
    req.cmd = CMD_EXEC;
    req.param = PARAM_EXEC_SEND;
    req.shared_buf.index = SHARED_BUF_CTRL_TX;
    req.shared_buf.size = sizeof(MSG_T);
    
    if (msg_queue_put(g_spi_channel_task_queue, &req, PRIO_NORMAL, 100) == 0) {
        state->send_pending = true;
        LOG_INFO("CFC: Sent PING to check WCEPCB availability");
    } else {
        LOG_ERROR("CFC: Failed to send PING");
    }
}

static void send_test_control_message(void) {
    control_flow_state_t *state = &control_flow_state;
    time_t now = time(NULL);
    
    /* Don't send anything until coordinator is started */
    if (!state->started) {
        return;
    }
    
    /* If not connected, handle PING cycle */
    if (!state->wcepcb_connected) {
        /* Check if we're waiting for PING response */
        if (state->ping_sent) {
            /* Check for 2-second timeout */
            if (difftime(now, state->ping_send_time) >= 2) {
                LOG_WARN("PING timeout (2s), retrying...");
                state->ping_sent = false;  /* Reset to allow retry */
            } else {
                /* Still waiting for response, don't send yet */
                return;
            }
        }
        
        /* Send PING if not already waiting */
        if (!state->ping_sent) {
            send_ping_message();
            state->ping_sent = true;
            state->ping_send_time = now;
        }
        return;
    }
    
    /* Connected - send GET_UPTIME every 5 seconds */
    if (difftime(now, state->last_test_msg_time) < 5) {
        /* Not yet time for next message */
        return;
    }
    
    /* Don't send if previous send still pending */
    if (state->send_pending) {
        return;
    }
    
    state->last_test_msg_time = now;
    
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
    req.shared_buf.index = SHARED_BUF_CTRL_TX;
    req.shared_buf.size = sizeof(MSG_T);
    
    if (msg_queue_put(g_spi_channel_task_queue, &req, PRIO_NORMAL, 100) == 0) {
        state->send_pending = true;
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
                /* Clear send pending flag */
                control_flow_state.send_pending = false;
                
                /* Check if we sent from RX buffer (response) or TX buffer (request) */
                if (msg->shared_buf.index == SHARED_BUF_CTRL_RX) {
                    /* Sent a response, now re-arm for next control message */
                    LOG_DEBUG("CFC: Response sent successfully, re-arming RX");
                    request_16b_control();
                } else {
                    /* Sent a request from TX buffer (PING or GET_UPTIME) */
                    uptime_sent = true;
                    LOG_DEBUG("CFC: TX buffer sent successfully");
                }
            } else {
                control_flow_state.send_pending = false;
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
    state->started = false;
    state->ping_sent = false;
    state->ping_send_time = 0;
    state->send_pending = false;
    state->wcepcb_connected = false;  /* Not connected initially */
    
    LOG_INFO("CFC: Thread ready, waiting for START command...");
    
    while (state->running) {
        MSG_T msg = {0};
        uint8_t prio = 0;
        int ret = msg_queue_get(g_control_flow_task_queue, &msg, &prio, 100);

        if (ret < 0) {
            /* Timeout - no message received */
            /* If started, handle PING/test message cycle */
            if (state->started) {
                send_test_control_message();
            }
            continue;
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
                LOG_INFO("Control flow: START - Beginning PING handshake with WCEPCB...");
                state->started = true;  /* Activate PING cycle */
                request_16b_control();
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
