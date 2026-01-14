#include "external_message_handler.h"
#include "log.h"
#include "msg_queue.h"
#include "task_queues.h"
#include "message.h"
#include <string.h>
#include <time.h>
#include <sys/time.h>
#include <sys/sysinfo.h>

#define UPTIME_REQUEST_INTERVAL_MS   60000.0F

/* External message handler state */
typedef struct {
    bool started;              /* Handler activated */
    bool wcepcb_connected;     /* PING ACK received */
    bool ping_sent;            /* Waiting for PING response */
    bool stream_on_sent;       /* STREAM_ON sent to WCEPCB */
    time_t ping_send_time;     /* When PING was sent */
    uint32_t test_msg_counter; /* Message counter */
    struct timespec last_test_msg_time; /* Last message timestamp (ms precision) */
} external_msg_handler_state_t;

static external_msg_handler_state_t handler_state = {0};

/* Forward declaration for connection state update */
extern void set_wcepcb_connected(bool connected);

/**
 * Get system uptime in milliseconds
 */
static uint32_t get_system_uptime_ms(void)
{
    struct sysinfo info;
    if (sysinfo(&info) == 0) {
        return (uint32_t)(info.uptime * 1000);
    }
    return 0;
}

/**
 * Process external message received from STM32
 * 
 * This function handles all external messages received from the peer device
 * (STM32 WCE PCB) and routes them appropriately or processes responses.
 */
int process_external_msg(MSG_T *ext_msg)
{
    if (!ext_msg || !is_valid_msg(ext_msg)) {
        LOG_WARN("EXT_MSG: Invalid message pointer or format");
        return -1;
    }
    
    LOG_DEBUG("EXT_MSG: Processing msg_id 0x%08X, ack=%d", ext_msg->msg_id, ext_msg->ack);
    
    /* Check if this is a PING response (ack != 0) */
    if (ext_msg->msg_id == MSG_RADIO_WCEPCB_PING && ext_msg->ack > 0) {
        LOG_INFO(">>> WCEPCB CONNECTED - PING acknowledged <<<");
        handler_state.wcepcb_connected = true;
        return 1;  /* Handled, request next control message */
    }
    
    /* Check if this is a MSG_WCEPCB_RADIO_GET_UPTIME request (ack == 0) */
    if (ext_msg->msg_id == MSG_WCEPCB_RADIO_GET_UPTIME && ext_msg->ack == 0) {
        LOG_INFO("EXT_MSG: GET_UPTIME request from STM32");
        
        /* Set response data */
        ext_msg->val1_u32 = get_system_uptime_ms();
        ext_msg->ack = 1;  /* Mark as response */
        
        LOG_INFO("EXT_MSG: Responding with uptime %u ms", ext_msg->val1_u32);
        
        /* Return 2 to indicate response needs to be sent */
        return 2;
    }
    
    /* Check if this is a GET_UPTIME response (ack != 0) */
    if (ext_msg->msg_id == MSG_RADIO_WCEPCB_GET_UPTIME && ext_msg->ack != 0) {
        uint32_t uptime_ms = ext_msg->val1_u32;
        uint32_t uptime_sec = uptime_ms / 1000;
        uint32_t hours = uptime_sec / 3600;
        uint32_t minutes = (uptime_sec % 3600) / 60;
        uint32_t seconds = uptime_sec % 60;
        
        LOG_INFO(">>> WCEPCB UPTIME: %uh %um %us (%u ms) <<<", 
                 hours, minutes, seconds, uptime_ms);
        
        return 1;  /* Handled, request next control message */
    }
    
    /* Check if this is a STREAM_ON acknowledgment (ack != 0) */
    if (ext_msg->msg_id == MSG_RADIO_WCEPCB_EXEC_STREAM_ON && ext_msg->ack != 0) {
        if (ext_msg->ack > 0) {
            LOG_INFO(">>> STREAM_ON ACKNOWLEDGED - WCEPCB IFC pipeline activated <<<");
        } else {
            LOG_ERROR("EXT_MSG: STREAM_ON failed on WCEPCB side (ack=%d)", ext_msg->ack);
        }
        return 1;  /* Handled */
    }
    
    /* Check for content delivery / IMAGE_READY messages */
    if (ext_msg->type == TYPE_CONTENT_DELIVERY ||
        ext_msg->msg_id == MSG_WCEPCB_RADIO_EXEC_IMAGE_READY) {
        
        /* Gate image processing until WCEPCB connection established */
        if (!handler_state.wcepcb_connected) {
            LOG_WARN("EXT_MSG: Dropping IMAGE_READY (not connected yet)");
            return 1;
        }
        
        LOG_DEBUG("EXT_MSG: IMAGE_READY %d bytes, forwarding to IFC", ext_msg->val1_u32);
        
        /* Forward IMAGE_READY message to IFC to prepare for image reception */
        MSG_T image_ready = msg_create_internal_ex(
            TASK_CONTROL_FLOW_COORD, 
            TASK_IMAGE_FLOW_COORD,
            CMD_EXEC, 
            PARAM_EXEC_IMAGE_READY,
            PRIO_HIGH,
            TYPE_CONTENT_DELIVERY
        );
        image_ready.val1_u32 = ext_msg->val1_u32;  /* Pass frame size */
        image_ready.p2 = ext_msg->p2;  /* Pass any additional data */
        
        msg_queue_put(g_image_flow_task_queue, &image_ready, PRIO_HIGH, 100);
        
        return 0;  /* Don't request next - wait for IFC to ACK FRAME_PASS */
    }
    
    /* Unknown or unhandled message type */
    LOG_DEBUG("EXT_MSG: Unhandled message type, requesting next");
    return 1;  /* Request next control message */
}

/**
 * Handle external RX queue processing
 * Dequeues message from external_rx_queue and processes it
 */
int handle_external_rx_queue(void) {
    extern msg_queue_t g_external_rx_queue;
    extern msg_queue_t g_external_tx_queue;
    extern msg_queue_t g_spi_channel_task_queue;
    
    MSG_T ext_msg = {0};
    uint8_t ext_prio = 0;
    
    /* Dequeue from external_rx_queue */
    if (msg_queue_get(g_external_rx_queue, &ext_msg, &ext_prio, 0) != 0) {
        LOG_WARN("EXT_MSG: RX queue empty");
        return 0;  /* Queue empty */
    }
    
    if (!is_valid_msg(&ext_msg)) {
        LOG_WARN("EXT_MSG: Invalid message dequeued");
        return -1;
    }
    
    LOG_DEBUG("EXT_MSG: Processing msg_id=0x%08X", ext_msg.msg_id);
    
    /* Process external message */
    int result = process_external_msg(&ext_msg);
    
    if (result == 2) {
        /* Response needs to be sent back */
        
        /* Gate responses until WCEPCB connection established (except PING responses) */
        if (!handler_state.wcepcb_connected && ext_msg.msg_id != MSG_RADIO_WCEPCB_PING) {
            LOG_WARN("EXT_MSG: Dropping response (not connected yet)");
            return 1;
        }
        
        LOG_DEBUG("EXT_MSG: Sending response via external_tx_queue");
        
        if (msg_queue_put(g_external_tx_queue, &ext_msg, PRIO_NORMAL, 100) == 0) {
            /* Trigger SPI to send response */
            MSG_T tx_req;
            msg_init(&tx_req);
            tx_req.src_task = TASK_CONTROL_FLOW_COORD;
            tx_req.dest_task = TASK_SPI_CHANNEL;
            tx_req.cmd = CMD_EXEC;
            tx_req.param = PARAM_EXEC_SEND_QUEUE;
            msg_queue_put(g_spi_channel_task_queue, &tx_req, PRIO_NORMAL, 100);
            return 2;  /* Response queued */
        } else {
            LOG_ERROR("EXT_MSG: Failed to enqueue response");
            return -1;
        }
    }
    
    /* For result == 0 or 1, no response needed */
    return 1;  /* Message processed */
}

/**
 * Initialize external message handler state
 */
void external_msg_handler_init(void) {
    memset(&handler_state, 0, sizeof(handler_state));
    clock_gettime(CLOCK_MONOTONIC, &handler_state.last_test_msg_time);
    LOG_INFO("External message handler initialized");
}

/**
 * Set started state for external message handler
 */
void external_msg_handler_set_started(bool started) {
    handler_state.started = started;
    if (started) {
        LOG_INFO("External message handler started - beginning PING cycle");
    }
}

/**
 * Send PING message to WCEPCB
 */
static void send_ping_message(void) {
    extern msg_queue_t g_external_tx_queue;
    extern msg_queue_t g_spi_channel_task_queue;
    
    /* Create PING message */
    MSG_T ping_msg;
    msg_init(&ping_msg);
    ping_msg.msg_id = MSG_RADIO_WCEPCB_PING;
    ping_msg.ack = 0;  /* Request, not response */
    
    /* Enqueue to external_tx_queue */
    if (msg_queue_put(g_external_tx_queue, &ping_msg, PRIO_NORMAL, 100) == 0) {
        /* Trigger SPI channel to send from queue */
        MSG_T req;
        msg_init(&req);
        req.src_task = TASK_CONTROL_FLOW_COORD;
        req.dest_task = TASK_SPI_CHANNEL;
        req.cmd = CMD_EXEC;
        req.param = PARAM_EXEC_SEND_QUEUE;
        
        if (msg_queue_put(g_spi_channel_task_queue, &req, PRIO_NORMAL, 100) == 0) {
            LOG_INFO("EXT_MSG: Sent PING to check WCEPCB availability 0x%08X", MSG_RADIO_WCEPCB_PING);
        } else {
            LOG_ERROR("EXT_MSG: Failed to trigger SPI SEND_QUEUE for PING");
        }
    } else {
        LOG_ERROR("EXT_MSG: Failed to enqueue PING to external_tx_queue");
    }
}

/**
 * Periodic task to handle PING/UPTIME message cycle
 */
void external_msg_handler_periodic_task(void) {
    external_msg_handler_state_t *state = &handler_state;
    time_t now_sec = time(NULL);
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    extern msg_queue_t g_external_tx_queue;
    extern msg_queue_t g_spi_channel_task_queue;
    
    /* Don't send anything until handler is started */
    if (!state->started) {
        return;
    }
    
    /* If not connected, handle PING cycle */
    if (!state->wcepcb_connected) {
        /* Check if we're waiting for PING response */
        if (state->ping_sent) {
            /* Check for 2-second timeout */
            if (difftime(now_sec, state->ping_send_time) >= 2) {
                // LOG_WARN("PING timeout (2s), retrying...");
                // state->ping_sent = false;  /* Reset to allow retry */
            } else {
                /* Still waiting for response, don't send yet */
                return;
            }
        }
        
        /* Send PING if not already waiting */
        if (!state->ping_sent) {
            send_ping_message();
            state->ping_sent = true;
            state->ping_send_time = now_sec;
        }
        return;
    }
    
    /* Connected but haven't sent STREAM_ON yet */
    if (!state->stream_on_sent) {
        LOG_INFO("EXT_MSG: Sending STREAM_ON to activate WCEPCB IFC pipeline");
        
        /* Create STREAM_ON message */
        MSG_T stream_on_msg;
        msg_init(&stream_on_msg);
        stream_on_msg.msg_id = MSG_RADIO_WCEPCB_EXEC_STREAM_ON;
        stream_on_msg.ack = 0;  /* Request, not response */

        /* Enqueue to external_tx_queue */
        if (msg_queue_put(g_external_tx_queue, &stream_on_msg, PRIO_NORMAL, 100) == 0) {
            /* Trigger SPI channel to send */
            MSG_T req;
            msg_init(&req);
            req.src_task = TASK_CONTROL_FLOW_COORD;
            req.dest_task = TASK_SPI_CHANNEL;
            req.cmd = CMD_EXEC;
            req.param = PARAM_EXEC_SEND_QUEUE;
            
            if (msg_queue_put(g_spi_channel_task_queue, &req, PRIO_NORMAL, 100) == 0) {
                LOG_INFO("EXT_MSG: STREAM_ON sent to WCEPCB (msg_id=0x%08X)", stream_on_msg.msg_id);
                state->stream_on_sent = true;
            } else {
                LOG_ERROR("EXT_MSG: Failed to trigger SPI SEND_QUEUE for STREAM_ON");
            }
        } else {
            LOG_ERROR("EXT_MSG: Failed to enqueue STREAM_ON");
        }
        return;
    }
    
    /* Connected - send GET_UPTIME every 100ms */
    /* Calculate elapsed time in milliseconds */
    long elapsed_ms = (now.tv_sec - state->last_test_msg_time.tv_sec) * 1000L +
                      (now.tv_nsec - state->last_test_msg_time.tv_nsec) / 1000000L;
    
    if (elapsed_ms < (long)UPTIME_REQUEST_INTERVAL_MS) {
        /* Not yet time for next message */
        return;
    }
    
    state->last_test_msg_time = now;
    
    /* Create GET_UPTIME message */
    MSG_T get_uptime_msg;
    msg_init(&get_uptime_msg);
    get_uptime_msg.msg_id = MSG_RADIO_WCEPCB_GET_UPTIME;
    get_uptime_msg.ack = 0;  /* Request, not response */
    get_uptime_msg.val1_u32 = state->test_msg_counter++;
    get_uptime_msg.priority = PRIO_HIGH;  /* High priority to ensure delivery during image transmission */
    
    /* Enqueue to external_tx_queue with high priority */
    if (msg_queue_put(g_external_tx_queue, &get_uptime_msg, PRIO_HIGH, 100) == 0) {
        /* Trigger SPI channel to send from queue */
        MSG_T req;
        msg_init(&req);
        req.src_task = TASK_CONTROL_FLOW_COORD;
        req.dest_task = TASK_SPI_CHANNEL;
        req.cmd = CMD_EXEC;
        req.param = PARAM_EXEC_SEND_QUEUE;
        
        if (msg_queue_put(g_spi_channel_task_queue, &req, PRIO_NORMAL, 100) == 0) {
            LOG_INFO("EXT_MSG: Put GET_UPTIME request #%u", get_uptime_msg.val1_u32);
        } else {
            LOG_ERROR("EXT_MSG: Failed to trigger SPI SEND_QUEUE for GET_UPTIME");
        }
    } else {
        LOG_ERROR("EXT_MSG: Failed to enqueue GET_UPTIME to external_tx_queue");
    }
}
