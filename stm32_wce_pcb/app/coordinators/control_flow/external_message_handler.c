#include "external_message_handler.h"
#include "serial_log.h"
#include "shared_buffers.h"
#include "message_router.h"
#include "stm32h7xx_hal.h"
#include <string.h>

/* Track RX armed state */
static volatile bool rx_is_armed = false;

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
 * Set RX armed state (called by CFC when RX is armed/disarmed)
 */
void set_rx_armed_state(bool armed)
{
    rx_is_armed = armed;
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
        case MSG_RADIO_WCEPCB_PING:
            /* Radio checking if STM32 is available (handshake) */
            uprintf("%s:%d, EXT_MSG: PING from Radio - responding\r\n", __FILE__, __LINE__);
            
            /* Simply acknowledge the ping */
            ext_msg->ack = 1;  /* Mark as response */
            
            return 1;  /* Response needs to be sent */
        
        case MSG_RADIO_WCEPCB_GET_UPTIME:
            /* Radio requesting STM32 uptime */
            uprintf("%s:%d, EXT_MSG: GET_UPTIME request from Radio\r\n", __FILE__, __LINE__);
            
            /* Set response data */
            ext_msg->val1_u32 = HAL_GetTick();
            ext_msg->ack = 1;  /* Mark as response */
            uprintf("%s:%d, EXT_MSG: Responding with uptime %lu ms\r\n", __FILE__, __LINE__, ext_msg->val1_u32);
            
            return 1;  /* Response needs to be sent */
            
        default:
            /* Unknown message ID */
            uprintf("%s:%d, EXT_MSG: Unknown msg_id 0x%08X\r\n", 
                    __FILE__, __LINE__, ext_msg->msg_id);
            return 0;  /* No response */
    }
    
    return 0;
}
