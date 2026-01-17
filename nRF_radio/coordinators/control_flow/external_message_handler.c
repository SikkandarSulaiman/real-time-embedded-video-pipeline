/**
 * External Message Handler for nRF/Zephyr
 * Handles control messages between Radio and WCEPCB
 * Migrated from Raspberry Pi radio_v2
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include "message.h"
#include "coordinators.h"

LOG_MODULE_REGISTER(external_msg_handler, LOG_LEVEL_INF);

/* Configuration macros */
#define ENABLE_GET_UPTIME_PERIODIC      0  /* 1=Enable periodic GET_UPTIME requests, 0=Disable */
#define GET_UPTIME_INTERVAL_MS          10000  /* Interval for GET_UPTIME requests (10 seconds) */
#define SEND_PING_ON_INIT               1  /* 1=Send PING once after init, 0=Disable PING */

/* External message handler state */
typedef struct {
    bool wcepcb_connected;
    bool ping_sent;
    uint32_t last_get_uptime_time;
} ext_msg_handler_state_t;

static ext_msg_handler_state_t handler_state = {
    .wcepcb_connected = false,
    .ping_sent = false,
    .last_get_uptime_time = 0,
};

/* External RX/TX queues (defined in control_flow_coordinator.c) */
extern struct k_msgq external_rx_queue;
extern struct k_msgq external_tx_queue;
extern struct k_msgq spi_channel_queue;

/**
 * Send PING message to WCEPCB
 */
static void send_ping_message(void) {
    MSG_T ping_msg;
    msg_init(&ping_msg);
    ping_msg.msg_id = MSG_RADIO_WCEPCB_PING;
    ping_msg.ack = 0;  /* Request */
    
    /* Enqueue to external_tx_queue */
    if (k_msgq_put(&external_tx_queue, &ping_msg, K_NO_WAIT) == 0) {
        /* Trigger SPI channel to send from queue */
        MSG_T req;
        msg_init(&req);
        req.src_task = TASK_CONTROL_FLOW_COORD;
        req.dest_task = TASK_SPI_CHANNEL;
        req.cmd = CMD_EXEC;
        req.param = PARAM_EXEC_SEND_QUEUE;
        
        if (k_msgq_put(&spi_channel_queue, &req, K_NO_WAIT) == 0) {
            LOG_INF("EXT_MSG: >>> PING sent to WCEPCB <<<");
            handler_state.ping_sent = true;
        } else {
            LOG_ERR("EXT_MSG: Failed to trigger SPI SEND_QUEUE for PING");
        }
    } else {
        LOG_ERR("EXT_MSG: Failed to enqueue PING to external_tx_queue");
    }
}

/**
 * Initialize external message handler
 */
void external_msg_handler_init(void) {
    handler_state.wcepcb_connected = false;
    handler_state.ping_sent = false;
    handler_state.last_get_uptime_time = 0;
    LOG_INF("EXT_MSG: Handler initialized");
}

/**
 * Get system uptime in milliseconds
 */
static uint32_t get_system_uptime_ms(void) {
    return k_uptime_get_32();
}

/**
 * Process received external message from WCEPCB
 * Returns:
 *   -1 = error
 *    0 = ignored/no action
 *    1 = handled, request next message
 *    2 = handled, response needs to be sent
 */
int external_msg_handler_process_msg(MSG_T *ext_msg) {
    if (!ext_msg) {
        LOG_WRN("EXT_MSG: Invalid message pointer");
        return -1;
    }
    
    LOG_DBG("EXT_MSG: Processing msg_id 0x%08X, ack=%d", ext_msg->msg_id, ext_msg->ack);
    
    /* Check if this is a PING response (ack != 0) */
    if (ext_msg->msg_id == MSG_RADIO_WCEPCB_PING && ext_msg->ack > 0) {
        LOG_INF(">>> WCEPCB CONNECTED - PING acknowledged <<<");
        handler_state.wcepcb_connected = true;
        return 1;  /* Handled, request next control message */
    }
    
    /* Check if this is a MSG_WCEPCB_RADIO_GET_UPTIME request (ack == 0) */
    if (ext_msg->msg_id == MSG_WCEPCB_RADIO_GET_UPTIME && ext_msg->ack == 0) {
        LOG_INF("EXT_MSG: GET_UPTIME request from STM32");
        
        /* Set response data */
        ext_msg->val1_u32 = get_system_uptime_ms();
        ext_msg->ack = 1;  /* Mark as response */
        
        LOG_INF("EXT_MSG: Responding with uptime %u ms", ext_msg->val1_u32);
        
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
        
        LOG_INF(">>> WCEPCB UPTIME: %uh %um %us (%u ms) <<<", 
                 hours, minutes, seconds, uptime_ms);
        
        return 1;  /* Handled, request next control message */
    }
    
    /* Check if this is a STREAM_ON acknowledgment (ack != 0) */
    if (ext_msg->msg_id == MSG_RADIO_WCEPCB_EXEC_STREAM_ON && ext_msg->ack != 0) {
        if (ext_msg->ack > 0) {
            LOG_INF(">>> STREAM_ON ACKNOWLEDGED - WCEPCB IFC pipeline activated <<<");
        } else {
            LOG_ERR("EXT_MSG: STREAM_ON failed on WCEPCB side (ack=%d)", ext_msg->ack);
        }
        return 1;  /* Handled */
    }
    
    /* Unknown message */
    LOG_WRN("EXT_MSG: Unknown message 0x%08X with ack=%d", ext_msg->msg_id, ext_msg->ack);
    return 0;
}

/**
 * Handle messages in external_rx_queue
 * Called when SPI channel receives control message from WCEPCB
 */
void handle_external_rx_queue(void) {
    MSG_T ext_msg;
    
    while (k_msgq_get(&external_rx_queue, &ext_msg, K_NO_WAIT) == 0) {
        int result = external_msg_handler_process_msg(&ext_msg);
        
        if (result == 2) {
            /* Response needs to be sent - enqueue to TX and trigger SPI */
            if (k_msgq_put(&external_tx_queue, &ext_msg, K_NO_WAIT) == 0) {
                /* Trigger SPI channel to send */
                MSG_T tx_req;
                msg_init(&tx_req);
                tx_req.src_task = TASK_CONTROL_FLOW_COORD;
                tx_req.dest_task = TASK_SPI_CHANNEL;
                tx_req.cmd = CMD_EXEC;
                tx_req.param = PARAM_EXEC_SEND_QUEUE;
                
                k_msgq_put(&spi_channel_queue, &tx_req, K_NO_WAIT);
            } else {
                LOG_ERR("EXT_MSG: Failed to enqueue response to external_tx_queue");
            }
        }
    }
}

#if ENABLE_GET_UPTIME_PERIODIC
/**
 * Send GET_UPTIME request to WCEPCB
 */
static void send_get_uptime_request(void) {
    MSG_T get_uptime_msg;
    msg_init(&get_uptime_msg);
    get_uptime_msg.msg_id = MSG_RADIO_WCEPCB_GET_UPTIME;
    get_uptime_msg.ack = 0;  /* Request */
    
    /* Enqueue to external_tx_queue */
    if (k_msgq_put(&external_tx_queue, &get_uptime_msg, K_NO_WAIT) == 0) {
        /* Trigger SPI channel to send from queue */
        MSG_T req;
        msg_init(&req);
        req.src_task = TASK_CONTROL_FLOW_COORD;
        req.dest_task = TASK_SPI_CHANNEL;
        req.cmd = CMD_EXEC;
        req.param = PARAM_EXEC_SEND_QUEUE;
        
        if (k_msgq_put(&spi_channel_queue, &req, K_NO_WAIT) == 0) {
            LOG_INF("EXT_MSG: Sent GET_UPTIME request");
        } else {
            LOG_ERR("EXT_MSG: Failed to trigger SPI SEND_QUEUE for GET_UPTIME");
        }
    } else {
        LOG_ERR("EXT_MSG: Failed to enqueue GET_UPTIME to external_tx_queue");
    }
}
#endif /* ENABLE_GET_UPTIME_PERIODIC */

/**
 * Periodic task to handle PING/UPTIME message cycle
 * Called every 100ms from CFC thread
 */
void external_msg_handler_periodic_task(void) {
#if SEND_PING_ON_INIT
    /* Send PING once after system initialization */
    if (!handler_state.ping_sent && handler_state.wcepcb_connected == false) {
        send_ping_message();
    }
#endif

#if ENABLE_GET_UPTIME_PERIODIC
    /* Send GET_UPTIME periodically if enabled */
    uint32_t now = get_system_uptime_ms();
    if ((now - handler_state.last_get_uptime_time) >= GET_UPTIME_INTERVAL_MS) {
        send_get_uptime_request();
        handler_state.last_get_uptime_time = now;
    }
#endif
}
