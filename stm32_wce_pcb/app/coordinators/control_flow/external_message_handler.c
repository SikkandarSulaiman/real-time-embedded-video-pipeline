#include "external_message_handler.h"
#include "serial_log.h"
#include "shared_buffers.h"
#include "message_router.h"
#include "stm32h7xx_hal.h"
#include <string.h>

/* Timer for periodic uptime requests */
static osTimerId_t uptime_request_timer = NULL;
static bool timer_created = false;

/* Forward declaration */
static void uptime_request_timer_callback(void *argument);

/**
 * Send response message back through SPI channel
 */
int send_response_via_spi(uint8_t buffer_index)
{
    MSG_T tx_req;
    msg_init(&tx_req);
    tx_req.src_task = TASK_CONTROL_FLOW_COORD;
    tx_req.dest_task = TASK_SPI_CHANNEL;
    tx_req.cmd = CMD_EXEC;
    tx_req.param = PARAM_EXEC_SEND;
    tx_req.shared_buf.index = buffer_index;
    tx_req.shared_buf.size = sizeof(MSG_T);

    uprintf("%s:%d, EXT_MSG: Sending response via SPI (buffer %u)\r\n", __FILE__, __LINE__, buffer_index);
    route_message(&tx_req);
    return 0;
}

/**
 * Timer callback to send uptime request to Radio
 */
static void uptime_request_timer_callback(void *argument)
{
    (void)argument;
    
    /* Create GET_UPTIME message in shared TX buffer */
    uint8_t *ctrl_buf = shared_buf_get(SHARED_BUF_CTRL_TX);
    if (!ctrl_buf) {
        uprintf("%s:%d, EXT_MSG: Failed to get TX buffer\r\n", __FILE__, __LINE__);
        return;
    }
    
    MSG_T *get_uptime_msg = (MSG_T *)ctrl_buf;
    msg_init(get_uptime_msg);
    get_uptime_msg->msg_id = MSG_WCEPCB_RADIO_GET_UPTIME;
    get_uptime_msg->ack = 0;  /* Request, not response */
    
    /* Send via SPI channel */
    MSG_T req;
    msg_init(&req);
    req.src_task = TASK_CONTROL_FLOW_COORD;
    req.dest_task = TASK_SPI_CHANNEL;
    req.cmd = CMD_EXEC;
    req.param = PARAM_EXEC_SEND;
    req.shared_buf.index = SHARED_BUF_CTRL_TX;
    req.shared_buf.size = sizeof(MSG_T);
    
    uprintf("%s:%d, EXT_MSG: Requesting Radio uptime\r\n", __FILE__, __LINE__);
    route_message(&req);
}

/**
 * Initialize uptime request timer (create once, start on demand)
 */
void init_uptime_request_timer(void)
{
    if (!timer_created) {
        const osTimerAttr_t timer_attr = {
            .name = "UptimeReqTimer"
        };
        
        /* Create one-shot timer */
        uptime_request_timer = osTimerNew(uptime_request_timer_callback, osTimerOnce, NULL, &timer_attr);
        
        if (uptime_request_timer != NULL) {
            uprintf("%s:%d, EXT_MSG: Uptime request timer created (one-shot, 5s)\r\n", __FILE__, __LINE__);
            timer_created = true;
        } else {
            uprintf("%s:%d, EXT_MSG: Failed to create timer\r\n", __FILE__, __LINE__);
        }
    }
}

/**
 * Process external message received from Radio
 * 
 * This function handles all external messages received from the peer device
 * (Radio) and generates appropriate responses in the same buffer.
 */
int process_external_msg(MSG_T *ext_msg)
{
    if (!ext_msg || !is_valid_msg(ext_msg)) {
        uprintf("%s:%d, EXT_MSG: Invalid message pointer or format\r\n", __FILE__, __LINE__);
        return -1;
    }
    
    /* Handle based on message ID */
    switch (ext_msg->msg_id) {
        case MSG_RADIO_WCEPCB_GET_UPTIME:
            /* Radio requesting STM32 uptime */
            uprintf("%s:%d, EXT_MSG: GET_UPTIME request from Radio\r\n", __FILE__, __LINE__);
            
            /* Set response data */
            ext_msg->val1_u32 = HAL_GetTick();
            ext_msg->ack = 1;  /* Mark as response */
            uprintf("%s:%d, EXT_MSG: Responding with uptime %lu ms\r\n", __FILE__, __LINE__, ext_msg->val1_u32);
            
            /* Create timer on first call */
            init_uptime_request_timer();
            
            /* Start/restart one-shot timer for 5 seconds */
            if (uptime_request_timer != NULL) {
                osTimerStart(uptime_request_timer, 500);
            }
            
            return 1;  /* Response needs to be sent */
        
        case MSG_WCEPCB_RADIO_GET_UPTIME:
            /* Response from Radio with its uptime */
            if (ext_msg->ack != 0) {
                uint32_t uptime_ms = ext_msg->val1_u32;
                uint32_t uptime_sec = uptime_ms / 1000;
                uint32_t hours = uptime_sec / 3600;
                uint32_t minutes = (uptime_sec % 3600) / 60;
                uint32_t seconds = uptime_sec % 60;
                
                uprintf("%s:%d, >>> RADIO UPTIME: %luh %lum %lus (%lu ms) <<<\r\n", 
                        __FILE__, __LINE__, hours, minutes, seconds, uptime_ms);
                
                return 0;  /* No response needed */
            }
            break;
            
        default:
            /* Unknown message ID */
            uprintf("%s:%d, EXT_MSG: Unknown msg_id 0x%08X\r\n", 
                    __FILE__, __LINE__, ext_msg->msg_id);
            return 0;  /* No response */
    }
    
    return 0;
}
