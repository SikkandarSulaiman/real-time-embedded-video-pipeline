#include "control_flow_coordinator.h"
#include "serial_log.h"
#include <string.h>

osMessageQueueId_t cfc_msg_queue = NULL;

static void handle_getcfg_cmd(MSG_T *msg)
{
    switch (msg->param) {
        case PARAM_CFG_UPTIME:
            /* Configure SPI RX settings */
            uprintf("%s:%d, CFC: GETCFG uptime\r\n", __FILE__, __LINE__);
            msg->val1_u32 = HAL_GetTick();
            msg->ack = 1;
            break;
            
        default:
            uprintf("%s:%d, CFC: Unknown GETCFG param 0x%02X\r\n", 
                    __FILE__, __LINE__, msg->param);
            msg->ack = -1;
            break;
    }
}

/* Handle CMD_EXEC operations */
static void handle_exec_cmd(MSG_T *msg)
{
    switch (msg->param) {
        case PARAM_EXEC_HANDSHAKE:
            /* Handshake message from Radio */
            uprintf("%s:%d, CFC: HANDSHAKE received\r\n", __FILE__, __LINE__);
            msg->ack = 1;
            break;
            
        default:
            uprintf("%s:%d, CFC: Unknown EXEC param 0x%02X\r\n", 
                    __FILE__, __LINE__, msg->param);
            msg->ack = -1;
            break;
    }
}

void ControlFlowCoordinator(void *argument)
{
    uprintf("%s:%d, CFC Thread Started\r\n", __FILE__, __LINE__);
    
    while (1) {
        MSG_T msg;
        if (osMessageQueueGet(cfc_msg_queue, &msg, NULL, osWaitForever) != osOK) {
            continue;
        }
        
        /* Filter: Only process messages destined for this task */
        if (msg.dest_task != TASK_CONTROL_FLOW_COORD) {
            continue;
        }
        
        /* Process message based on command */
        switch (msg.cmd) {
            case CMD_INIT:
                uprintf("%s:%d, CFC: INIT\r\n", __FILE__, __LINE__);
                msg.ack = 1;
                break;
                
            case CMD_EXEC:
                handle_exec_cmd(&msg);
                break;
            
            case CMD_GETCFG:
                handle_getcfg_cmd(&msg);
                break;
                
            default:
                uprintf("%s:%d, CFC: Unknown CMD 0x%02X\r\n", 
                        __FILE__, __LINE__, msg.cmd);
                msg.ack = -1;
                break;
        }

    }
}
