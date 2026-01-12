#include "external_message_handler.h"
#include "log.h"
#include "msg_queue.h"
#include "task_queues.h"
#include "message.h"
#include <string.h>
#include <time.h>
#include <sys/sysinfo.h>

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
        set_wcepcb_connected(true);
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
    
    /* Check for content delivery / IMAGE_READY messages */
    if (ext_msg->type == TYPE_CONTENT_DELIVERY ||
        ext_msg->msg_id == MSG_WCEPCB_RADIO_EXEC_IMAGE_READY) {
        
        LOG_DEBUG("EXT_MSG: IMAGE_READY %d bytes, forwarding to IFC", ext_msg->val1_u32);
        
        /* Generate internal FRAME_PASS message for IFC */
        MSG_T frame_pass = msg_create_internal_ex(
            TASK_CONTROL_FLOW_COORD, 
            TASK_IMAGE_FLOW_COORD,
            CMD_EXEC, 
            PARAM_EXEC_FRAME_PASS,
            PRIO_NORMAL,
            TYPE_CONTENT_DELIVERY
        );
        frame_pass.val1_u32 = ext_msg->val1_u32;  /* Pass frame size */
        frame_pass.p2 = ext_msg->p2;  /* Pass any additional data */
        
        msg_queue_put(g_image_flow_task_queue, &frame_pass, PRIO_NORMAL, 100);
        
        return 0;  /* Don't request next - wait for IFC to ACK FRAME_PASS */
    }
    
    /* Unknown or unhandled message type */
    LOG_DEBUG("EXT_MSG: Unhandled message type, requesting next");
    return 1;  /* Request next control message */
}
