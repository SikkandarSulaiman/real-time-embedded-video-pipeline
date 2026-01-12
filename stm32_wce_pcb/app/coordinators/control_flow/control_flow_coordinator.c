#include "control_flow_coordinator.h"
#include "external_message_handler.h"
#include "serial_log.h"
#include "shared_buffers.h"
#include "message_router.h"
#include "stm32h7xx_hal.h"
#include <string.h>

osMessageQueueId_t cfc_msg_queue = NULL;

static void expect_control_msg_rx(void)
{
    MSG_T req = {0};

    /* Prepare message to request control message RX via SPI channel */
    msg_init(&req);
    req.src_task = TASK_CONTROL_FLOW_COORD;
    req.dest_task = TASK_SPI_CHANNEL;
    req.cmd = CMD_EXEC;
    req.param = PARAM_EXEC_EXPECT_RECV;
    req.shared_buf.index = SHARED_BUF_CTRL_RX;
    req.shared_buf.size = sizeof(MSG_T);
    req.p2 = 1;  /* Indicate first chunk */

    /* Send request to SPI channel task queue */
    route_message(&req);
}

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
        case PARAM_EXEC_RECV:
            /* Control message received from SPI channel */
            if (msg->ack > 0) {
                /* RX is now disarmed (ISR disabled after message received) */
                set_rx_armed_state(false);
                
                uprintf("%s:%d, CFC: Control message received from SPI\r\n", __FILE__, __LINE__);

                /* Get external message from shared buffer */
                MSG_T *ext_msg = (MSG_T *)shared_buf_get(msg->shared_buf.index);
                if (ext_msg && is_valid_msg(ext_msg)) {
                    uprintf("%s:%d, CFC: Valid external message:\r\n", __FILE__, __LINE__);
                    print_msg(ext_msg);

                    /* Process external message and generate response in same buffer */
                    int needs_response = process_external_msg(ext_msg);

                    if (needs_response) {
                        /* Send response back through SPI */
                        send_response_via_spi(msg->shared_buf.index);
                        /* Don't re-arm yet - wait for TX completion */
                    } else {
                        /* No response needed, re-arm immediately */
                        expect_control_msg_rx();
                    }
                } else {
                    uprintf("%s:%d, CFC: Invalid control message format\r\n", __FILE__, __LINE__);
                    /* Re-arm on error */
                    expect_control_msg_rx();
                }
            } else {
                uprintf("%s:%d, CFC: Control RX failed\r\n", __FILE__, __LINE__);
                /* Re-arm on failure */
                expect_control_msg_rx();
            }
            break;

        case PARAM_EXEC_SEND:
            /* TX completed */
            if (msg->ack > 0) {
                uprintf("%s:%d, CFC: Send successful (buffer %u)\r\n", __FILE__, __LINE__, msg->shared_buf.index);
            } else {
                uprintf("%s:%d, CFC: Send failed (buffer %u)\r\n", __FILE__, __LINE__, msg->shared_buf.index);
            }
            
            /* Only re-arm RX if we sent a response (CTRL_RX buffer) */
            /* If we sent a request (CTRL_TX buffer), RX should already be armed */
            if (msg->shared_buf.index == SHARED_BUF_CTRL_RX) {
                /* Response sent, now re-arm to receive next control message */
                expect_control_msg_rx();
            }
            break;

        case PARAM_EXEC_EXPECT_RECV:
            /* Configure SPI RX expectation */
            uprintf("%s:%d, CFC: EXEC EXPECT_RECV configured, payload_field=%lu\r\n", __FILE__, __LINE__, msg->val1_u32);
            msg->ack = 1;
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
    /* Arm RX for control messages from Radio at startup */
    expect_control_msg_rx();  

    while (1) {
        MSG_T msg;
        if (osMessageQueueGet(cfc_msg_queue, &msg, NULL, osWaitForever) != osOK) {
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
                uprintf("%s:%d, CFC: Unknown CMD 0x%02X\r\n", __FILE__, __LINE__, msg.cmd);
                msg.ack = -1;
                break;
        }

    }
}
