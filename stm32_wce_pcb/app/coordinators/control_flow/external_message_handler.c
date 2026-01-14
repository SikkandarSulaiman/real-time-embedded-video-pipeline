#include "external_message_handler.h"
#include "control_flow_coordinator.h"
#include "serial_log.h"
#include "message.h"
#include "message_router.h"
#include "stm32h7xx_hal.h"
#include <string.h>

/* External message handler state */
typedef struct {
    bool started;              /* Handler activated */
    bool radio_connected;      /* PING ACK received */
    bool ping_sent;            /* Waiting for PING response */
    uint32_t ping_send_time;   /* When PING was sent (in ticks) */
    uint32_t test_msg_counter; /* Message counter */
    uint32_t last_test_msg_time; /* Last message timestamp (in ticks) */
} external_msg_handler_state_t;

static external_msg_handler_state_t handler_state = {0};

/**
 * Process external message received from Radio
 */
int process_external_msg(MSG_T *ext_msg)
{
    if (!ext_msg || !is_valid_msg(ext_msg)) {
        uprintf("%s:%d, EXT_MSG: Invalid message pointer or format\r\n", __FILE__, __LINE__);
        return -1;
    }
    
    uprintf("%s:%d, EXT_MSG: Processing msg_id 0x%08X, ack=%d\r\n", __FILE__, __LINE__, ext_msg->msg_id, ext_msg->ack);
    uprintf("%s:%d, MSG_RADIO_WCEPCB_PING %08X\r\n", __FILE__, __LINE__, MSG_RADIO_WCEPCB_PING);

    /* Check if this is a PING request from RADIO */
    if (ext_msg->msg_id == MSG_RADIO_WCEPCB_PING && ext_msg->ack == 0) {
        ext_msg->ack = 1;  /* Mark as response */        
        uprintf("%s:%d, EXT_MSG: Responding to PING request\r\n", __FILE__, __LINE__);
        handler_state.radio_connected = true;
        handler_state.ping_sent = false;
        return 2;
    }

    /* Check if this is a PING ack from RADIO */
    if (ext_msg->msg_id == MSG_WCEPCB_RADIO_PING && ext_msg->ack > 0) {
        uprintf("%s:%d, >>> RADIO CONNECTED - PING acknowledged <<<\r\n", __FILE__, __LINE__);
        handler_state.radio_connected = true;
        handler_state.ping_sent = false;
        return 1;  /* Handled */
    }
    
    /* Check if this is a MSG_RADIO_WCEPCB_GET_UPTIME request (ack == 0) */
    if (ext_msg->msg_id == MSG_RADIO_WCEPCB_GET_UPTIME && ext_msg->ack == 0) {
        static uint32_t uptime_req_count = 0;
        uptime_req_count++;
        
        /* Log every 10th request to avoid spam */
        if (uptime_req_count % 10 == 0) {
            uprintf("%s:%d, EXT_MSG: GET_UPTIME request #%lu from Radio\r\n", __FILE__, __LINE__, uptime_req_count);
        }
        
        /* Set response data */
        ext_msg->val1_u32 = HAL_GetTick();
        ext_msg->ack = 1;  /* Mark as response */
        ext_msg->priority = PRIO_HIGH;  /* High priority to ensure delivery during image transmission */
        
        /* Return 2 to indicate response needs to be sent */
        return 2;
    }
    
    /* Check if this is a GET_UPTIME response (ack != 0) */
    if (ext_msg->msg_id == MSG_WCEPCB_RADIO_GET_UPTIME && ext_msg->ack != 0) {
        uint32_t uptime_ms = ext_msg->val1_u32;
        uint32_t uptime_sec = uptime_ms / 1000;
        uint32_t hours = uptime_sec / 3600;
        uint32_t minutes = (uptime_sec % 3600) / 60;
        uint32_t seconds = uptime_sec % 60;
        
        uprintf("%s:%d, >>> RADIO UPTIME: %luh %lum %lus (%lu ms) <<<\r\n", 
                __FILE__, __LINE__, hours, minutes, seconds, uptime_ms);
        
        return 1;  /* Handled */
    }
    
    /* Check if this is a STREAM_ON request from RADIO */
    if (ext_msg->msg_id == MSG_RADIO_WCEPCB_EXEC_STREAM_ON && ext_msg->ack == 0) {
        uprintf("%s:%d, EXT_MSG: STREAM_ON received from Radio - Enabling IFC pipeline\r\n", __FILE__, __LINE__);
        
        /* Send CMD_START to IFC to enable image capture pipeline */
        extern osMessageQueueId_t ifc_msg_queue;
        MSG_T start_msg;
        msg_init(&start_msg);
        start_msg.src_task = TASK_CONTROL_FLOW_COORD;
        start_msg.dest_task = TASK_IMAGE_FLOW_COORD;
        start_msg.cmd = CMD_START;
        start_msg.param = PARAM_NONE;
        
        if (osMessageQueuePut(ifc_msg_queue, &start_msg, PRIO_NORMAL, 100) == osOK) {
            uprintf("%s:%d, EXT_MSG: IFC CMD_START sent successfully\r\n", __FILE__, __LINE__);
            ext_msg->ack = 1;  /* Acknowledge STREAM_ON */
            return 2;  /* Send acknowledgment back to Radio */
        } else {
            uprintf("%s:%d, EXT_MSG: Failed to send CMD_START to IFC\r\n", __FILE__, __LINE__);
            ext_msg->ack = -1;
            return 2;
        }
    }
    
    /* Unknown or unhandled message type */
    uprintf("%s:%d, EXT_MSG: Unhandled message type\r\n", __FILE__, __LINE__);
    return 1;
}

/**
 * Handle external RX queue processing
 */
int handle_external_rx_queue(void) {
    extern osMessageQueueId_t external_rx_queue;
    extern osMessageQueueId_t external_tx_queue;
    extern osMessageQueueId_t spi_channel_queue;
    
    MSG_T ext_msg = {0};
    
    /* Dequeue from external_rx_queue */
    if (osMessageQueueGet(external_rx_queue, &ext_msg, NULL, 0) != osOK) {
        uprintf("%s:%d, EXT_MSG: RX queue empty\r\n", __FILE__, __LINE__);
        return 0;  /* Queue empty */
    }
    
    if (!is_valid_msg(&ext_msg)) {
        uprintf("%s:%d, EXT_MSG: Invalid message dequeued\r\n", __FILE__, __LINE__);
        return -1;
    }

    uprintf("%s:%d, EXT_MSG: Processing msg_id=0x%08X\r\n", __FILE__, __LINE__, ext_msg.msg_id);
    
    /* Process external message */
    int result = process_external_msg(&ext_msg);
    
    if (result == 2) {
        /* Response needs to be sent back */
        
        /* Gate responses until Radio connection established (except PING responses) */
        if (!handler_state.radio_connected && ext_msg.msg_id != MSG_RADIO_WCEPCB_PING) {
            uprintf("%s:%d, EXT_MSG: Dropping response (not connected yet)\r\n", __FILE__, __LINE__);
            return 1;
        }
        
        uprintf("%s:%d, EXT_MSG: Sending response via external_tx_queue\r\n", __FILE__, __LINE__);
        
        /* Use priority from message (GET_UPTIME uses PRIO_HIGH) */
        uint32_t msg_priority = (ext_msg.priority != 0) ? ext_msg.priority : PRIO_NORMAL;
        
        if (osMessageQueuePut(external_tx_queue, &ext_msg, msg_priority, 100) == osOK) {
            /* Trigger SPI to send response */
            MSG_T tx_req;
            msg_init(&tx_req);
            tx_req.src_task = TASK_CONTROL_FLOW_COORD;
            tx_req.dest_task = TASK_SPI_CHANNEL;
            tx_req.cmd = CMD_EXEC;
            tx_req.param = PARAM_EXEC_SEND_QUEUE;
            tx_req.priority = PRIO_NORMAL;  /* Normal priority for consistent FIFO ordering */
            osMessageQueuePut(spi_channel_queue, &tx_req, PRIO_NORMAL, 100);
            return 2;  /* Response queued */
        } else {
            uprintf("%s:%d, EXT_MSG: Failed to enqueue response\r\n", __FILE__, __LINE__);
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
    handler_state.last_test_msg_time = HAL_GetTick();
    uprintf("%s:%d, External message handler initialized\r\n", __FILE__, __LINE__);
}

/**
 * Set started state for external message handler
 */
void external_msg_handler_set_started(bool started) {
    handler_state.started = started;
    if (started) {
        uprintf("%s:%d, External message handler started - beginning PING cycle\r\n", __FILE__, __LINE__);
    }
}

/**
 * Send PING message to Radio
 */
static void send_ping_message(void) {
    extern osMessageQueueId_t external_tx_queue;
    extern osMessageQueueId_t spi_channel_queue;
    
    /* Create PING message */
    MSG_T ping_msg;
    msg_init(&ping_msg);
    ping_msg.msg_id = MSG_WCEPCB_RADIO_PING;
    ping_msg.ack = 0;  /* Request, not response */
    
    /* Enqueue to external_tx_queue */
    if (osMessageQueuePut(external_tx_queue, &ping_msg, PRIO_NORMAL, 100) == osOK) {
        /* Trigger SPI channel to send from queue */
        MSG_T req;
        msg_init(&req);
        req.src_task = TASK_CONTROL_FLOW_COORD;
        req.dest_task = TASK_SPI_CHANNEL;
        req.cmd = CMD_EXEC;
        req.param = PARAM_EXEC_SEND_QUEUE;
        
        if (osMessageQueuePut(spi_channel_queue, &req, PRIO_NORMAL, 100) == osOK) {
            uprintf("%s:%d, EXT_MSG: Sent PING to check Radio availability\r\n", __FILE__, __LINE__);
        } else {
            uprintf("%s:%d, EXT_MSG: Failed to trigger SPI SEND_QUEUE for PING\r\n", __FILE__, __LINE__);
        }
    } else {
        uprintf("%s:%d, EXT_MSG: Failed to enqueue PING to external_tx_queue\r\n", __FILE__, __LINE__);
    }
}

/**
 * Periodic task to handle PING/UPTIME message cycle
 * Called every 100ms from CFC thread
 */
void external_msg_handler_periodic_task(void) {
    external_msg_handler_state_t *state = &handler_state;
    uint32_t now = HAL_GetTick();
    extern osMessageQueueId_t external_tx_queue;
    extern osMessageQueueId_t spi_channel_queue;
    
    /* Don't send anything until handler is started */
    if (!state->started) {
        return;
    }
    
    /* If not connected, handle PING cycle */
    if (!state->radio_connected) {
        /* Check if we're waiting for PING response */
        if (state->ping_sent) {
            /* Check for 2-second timeout */
            if ((now - state->ping_send_time) >= 2000) {
                // uprintf("%s:%d, PING timeout (2s), retrying...\r\n", __FILE__, __LINE__);
                // state->ping_sent = false;  /* Reset to allow retry */
            } else {
                /* Still waiting for response, don't send yet */
                return;
            }
        }
        
        /* Send PING if not already waiting */
        if (!state->ping_sent) {
            // send_ping_message();
            state->ping_sent = true;
            state->ping_send_time = now;
        }
        return;
    }
    
    /* Connected - send GET_UPTIME every 1 second */
    if ((now - state->last_test_msg_time) < 1000) {
        /* Not yet time for next message */
        return;
    }
    
    state->last_test_msg_time = now;
    
    /* Create GET_UPTIME message */
    MSG_T get_uptime_msg;
    msg_init(&get_uptime_msg);
    get_uptime_msg.msg_id = MSG_WCEPCB_RADIO_GET_UPTIME;
    get_uptime_msg.ack = 0;  /* Request, not response */
    get_uptime_msg.val1_u32 = state->test_msg_counter++;
    
    /* Enqueue to external_tx_queue */
    if (osMessageQueuePut(external_tx_queue, &get_uptime_msg, PRIO_NORMAL, 100) == osOK) {
        /* Trigger SPI channel to send from queue */
        MSG_T req;
        msg_init(&req);
        req.src_task = TASK_CONTROL_FLOW_COORD;
        req.dest_task = TASK_SPI_CHANNEL;
        req.cmd = CMD_EXEC;
        req.param = PARAM_EXEC_SEND_QUEUE;
        
        if (osMessageQueuePut(spi_channel_queue, &req, PRIO_NORMAL, 100) == osOK) {
            uprintf("%s:%d, EXT_MSG: Put GET_UPTIME request #%lu\r\n", __FILE__, __LINE__, get_uptime_msg.val1_u32);
        } else {
            uprintf("%s:%d, EXT_MSG: Failed to trigger SPI SEND_QUEUE for GET_UPTIME\r\n", __FILE__, __LINE__);
        }
    } else {
        uprintf("%s:%d, EXT_MSG: Failed to enqueue GET_UPTIME to external_tx_queue\r\n", __FILE__, __LINE__);
    }
}
