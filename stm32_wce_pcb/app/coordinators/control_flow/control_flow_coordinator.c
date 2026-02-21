#include "control_flow_coordinator.h"
#include "external_message_handler.h"
#include "gpio_handler.h"
#include "serial_log.h"
#include "message_router.h"
#include "stm32h7xx_hal.h"
#include <string.h>

osMessageQueueId_t cfc_msg_queue = NULL;

static void handle_getcfg_cmd(MSG_T *msg)
{
    switch (msg->param) {
        case PARAM_CFG_UPTIME:
            /* Return STM32 uptime */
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
        case PARAM_EXEC_RECV_QUEUE:
            /* Control message received and enqueued by SPI channel */
            if (msg->ack > 0) {
                uprintf("%s:%d, CFC: Control message enqueued, processing external_rx_queue\r\n", __FILE__, __LINE__);
                handle_external_rx_queue();
            } else {
                uprintf("%s:%d, CFC: Control RX failed\r\n", __FILE__, __LINE__);
            }
            break;

        case PARAM_EXEC_SEND_QUEUE:
            /* TX completed */
            if (msg->ack > 0) {
                uprintf("%s:%d, CFC: Control send successful\r\n", __FILE__, __LINE__);
            } else {
                uprintf("%s:%d, CFC: Control send failed\r\n", __FILE__, __LINE__);
            }
            break;

        case PARAM_EXEC_HANDSHAKE:
            /* Handshake message from Radio */
            uprintf("%s:%d, CFC: HANDSHAKE received, counter=%lu\r\n", __FILE__, __LINE__, msg->val1_u32);
            msg->ack = 1;
            break;

        default:
            uprintf("%s:%d, CFC: Unknown EXEC param 0x%02X\r\n", __FILE__, __LINE__, msg->param);
            msg->ack = -1;
            break;
    }
}

void ControlFlowCoordinator(void *argument)
{
    uprintf("%s:%d, CFC Thread Started\r\n", __FILE__, __LINE__);

    /* Initialize GPIO handler for control frame interrupts */
    gpio_ctrl_frame_handler_init();

    /* Initialize external message handler */
    external_msg_handler_init();

    /* Auto-start CFC - activate external message handler immediately */
    uprintf("%s:%d, CFC: Auto-starting - activating external message handler\r\n", __FILE__, __LINE__);
    external_msg_handler_set_started(true);

    while (1) {
        MSG_T msg;

        /* Wait for message with 100ms timeout for periodic tasks */
        if (osMessageQueueGet(cfc_msg_queue, &msg, NULL, 100) == osOK) {
            /* Process message based on command */
            switch (msg.cmd) {
                case CMD_INIT:
                    uprintf("%s:%d, CFC: INIT\r\n", __FILE__, __LINE__);
                    msg.ack = 1;
                    break;

                case CMD_START:
                    uprintf("%s:%d, CFC: START - activating external message handler\r\n", __FILE__, __LINE__);
                    external_msg_handler_set_started(true);
                    msg.ack = 1;
                    break;

                case CMD_EXEC:
                    handle_exec_cmd(&msg);
                    break;

                case CMD_GETCFG:
                    handle_getcfg_cmd(&msg);
                    break;

                default:
                    uprintf("%s:%d, CFC: Unknown CMD 0x%02X\r\n", __FILE__, __LINE__, msg.cmd);
                    msg.ack = -1;
                    break;
            }
        } else {
            /* Timeout - run periodic tasks */
            external_msg_handler_periodic_task();
        }
    }
}
