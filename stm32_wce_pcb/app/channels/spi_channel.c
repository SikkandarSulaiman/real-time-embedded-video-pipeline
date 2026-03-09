#include "image_flow_coordinator.h"
#include "control_flow_coordinator.h"
#include "../coordinators/control_flow/gpio_handler.h"
#include "serial_log.h"
#include "cam_hal.h"
#include "utils.h"
#include "message.h"
#include "cache_utils.h"
#include "shared_buffers.h"
#include "message_router.h"
#include <string.h>
#include "spi.h"

/* SPI_TX_MODE: 0 - Blocking Mode, 1 - DMA Mode */
#define SPI_TX_MODE             1
#define SPI_TX_COMPLETE_FLAG    0x01U
#define SPI_CHUNK_WAIT_TIME_US  10U
#define GATE_SPI_TX             0

static osEventFlagsId_t g_spi_tx_event_flags = NULL;
osMessageQueueId_t spi_channel_queue = NULL;

static HAL_StatusTypeDef HAL_SPI_Transmit_Wrapper(SPI_HandleTypeDef *hspi, const uint8_t *pData, uint16_t Size, uint32_t Timeout)
{
#if SPI_TX_MODE == 1
    HAL_StatusTypeDef ret;
    uint32_t flags;

    osEventFlagsClear(g_spi_tx_event_flags, SPI_TX_COMPLETE_FLAG);

    ret = HAL_SPI_Transmit_DMA(hspi, (uint8_t *)pData, Size);
    if (ret != HAL_OK)
    {
        uprintf("%s:%d, SPI DMA start failed: %d\r\n", __FILE__, __LINE__, ret);
        return ret;
    }

    flags = osEventFlagsWait(g_spi_tx_event_flags, SPI_TX_COMPLETE_FLAG, osFlagsWaitAny, Timeout);

    if ((flags & osFlagsError) || !(flags & SPI_TX_COMPLETE_FLAG))
    {
        uprintf("%s:%d, SPI TX timeout\r\n", __FILE__, __LINE__);
        HAL_SPI_DMAStop(hspi);
        return HAL_TIMEOUT;
    }

    return HAL_OK;
#else
    return HAL_SPI_Transmit(hspi, (uint8_t *)pData, Size, Timeout);
#endif
}

static HAL_StatusTypeDef tx_spi_wrapper(SPI_HandleTypeDef *hspi, uint8_t *pData, uint32_t Size)
{
    HAL_StatusTypeDef ret = HAL_OK;

    if (Size == 16)
    {
        SPI_CTRL_PIN_READY();
        ret = HAL_SPI_Transmit(hspi, pData, Size, HAL_MAX_DELAY);
        SPI_CTRL_PIN_RELEASE();
        return ret;
    }

    MSG_T msg;
    msg_init(&msg);
    msg.msg_id = MSG_WCEPCB_RADIO_EXEC_IMAGE_READY;
    msg.type = TYPE_NOTIFY_MESSAGE;
    msg.val1_u32 = Size;

    delay_us(SPI_CHUNK_WAIT_TIME_US);
    uprintf("%s:%d, Transmitting control message %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\r\n", __FILE__, __LINE__,
        ((uint8_t*)&msg)[0], ((uint8_t*)&msg)[1], ((uint8_t*)&msg)[2], ((uint8_t*)&msg)[3],
        ((uint8_t*)&msg)[4], ((uint8_t*)&msg)[5], ((uint8_t*)&msg)[6], ((uint8_t*)&msg)[7],
        ((uint8_t*)&msg)[8], ((uint8_t*)&msg)[9], ((uint8_t*)&msg)[10], ((uint8_t*)&msg)[11],
        ((uint8_t*)&msg)[12], ((uint8_t*)&msg)[13], ((uint8_t*)&msg)[14], ((uint8_t*)&msg)[15]);
    ret = HAL_SPI_Transmit(hspi, (uint8_t*)&msg, sizeof(MSG_T), HAL_MAX_DELAY);
    SPI_CTRL_PIN_RELEASE();

    uprintf("%s:%d, Control message sent, now transmitting image data\r\n", __FILE__, __LINE__);

    /* Transmit entire frame continuously without chunking */
    delay_us(SPI_CHUNK_WAIT_TIME_US);
    SPI_IMG_PIN_READY();
    ret = HAL_SPI_Transmit_Wrapper(hspi, pData, Size, HAL_MAX_DELAY);
    SPI_IMG_PIN_RELEASE();

    return ret;
}

void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef *hspi)
{
    if (hspi->Instance == SPI2 && g_spi_tx_event_flags != NULL) {
        osEventFlagsSet(g_spi_tx_event_flags, SPI_TX_COMPLETE_FLAG);
    }
}

/* GPIO EXTI Callback - called from HAL_GPIO_EXTI_IRQHandler */
void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
    /* PD13 - Radio TX Ready signal - delegate to gpio_handler */
    if (GPIO_Pin == SPI_CTRL_FRAME_RX_READY_PIN) {
        ctrl_frame_rx_available_isr();
    }
}

/* Handle CMD_EXEC operations */
static void handle_exec_cmd(MSG_T *msg)
{
    uint32_t start_time;

    switch (msg->param) { 
        case PARAM_EXEC_SEND_QUEUE:
            /* Dequeue and transmit control message from external_tx_queue */
            {
                extern osMessageQueueId_t external_tx_queue;
                MSG_T ctrl_msg;
                
                if (osMessageQueueGet(external_tx_queue, &ctrl_msg, NULL, 0) != osOK) {
                    uprintf("%s:%d, SPI: SEND_QUEUE - TX queue empty\r\n", __FILE__, __LINE__);
                    msg->ack = -1;
                    break;
                }
                
                uprintf("%s:%d, SPI: Transmitting control message msg_id=0x%08X\r\n", __FILE__, __LINE__, ctrl_msg.msg_id);
                
                SPI_CTRL_PIN_READY();
                if (HAL_SPI_Transmit(&hspi2, (uint8_t*)&ctrl_msg, sizeof(MSG_T), HAL_MAX_DELAY) == HAL_OK) {
                    msg->ack = 1;
                    uprintf("%s:%d, SPI: Control TX successful\r\n", __FILE__, __LINE__);
                } else {
                    uprintf("%s:%d, SPI: Control TX failed\r\n", __FILE__, __LINE__);
                    msg->ack = -1;
                }
                SPI_CTRL_PIN_RELEASE();
            }
            break;

        case PARAM_EXEC_RECV_QUEUE:
            /* Receive control message and enqueue to external_rx_queue */
            {
                extern osMessageQueueId_t external_rx_queue;
                MSG_T ctrl_msg;
                
                uprintf("%s:%d, SPI: RECV_QUEUE triggered by GPIO interrupt\r\n", __FILE__, __LINE__);
                
                if (HAL_SPI_Receive(&hspi2, (uint8_t*)&ctrl_msg, sizeof(MSG_T), HAL_MAX_DELAY) == HAL_OK)
                {
                    uprintf("%s:%d, SPI: Control RX successful, msg_id=0x%08X\r\n", __FILE__, __LINE__, ctrl_msg.msg_id);
                    ctrl_msg.origin = ORIGIN_EXTERNAL;
                    print_msg(&ctrl_msg);
                    
                    /* Enqueue to external_rx_queue */
                    if (osMessageQueuePut(external_rx_queue, &ctrl_msg, PRIO_NORMAL, 100) == osOK) {
                        msg->ack = 1;
                        uprintf("%s:%d, SPI: Control message enqueued to external_rx_queue\r\n", __FILE__, __LINE__);
                    } else {
                        uprintf("%s:%d, SPI: Failed to enqueue to external_rx_queue\r\n", __FILE__, __LINE__);
                        msg->ack = -1;
                    }
                } else {
                    uprintf("%s:%d, SPI: Control RX failed\r\n", __FILE__, __LINE__);
                    msg->ack = -1;
                }
            }
            break;

        case PARAM_EXEC_SEND:
            /* Transmit inline payload (≤4 bytes) from message payload field */
            start_time = HAL_GetTick();
            {
                uint16_t payload_size = msg->p2;

                if (payload_size == 0 || payload_size > 4) {
                    uprintf("%s:%d, SEND: Invalid payload size %u (must be 1-4 bytes)\r\n", __FILE__, __LINE__, payload_size);
                    msg->ack = -1;
                    break;
                }

                uprintf("%s:%d, SPI: Transmitting %u bytes (inline payload)\r\n", __FILE__, __LINE__, payload_size);
                if (HAL_OK != HAL_SPI_Transmit(&hspi2, msg->payload, payload_size, HAL_MAX_DELAY)) {
                    uprintf("%s:%d, SEND: Failed\r\n", __FILE__, __LINE__);
                    msg->ack = -1;
                    break;
                }
                uprintf("%s:%d, SPI: SEND successful\r\n", __FILE__, __LINE__);
                uprintf("   [TX] %lums\r\n", HAL_GetTick() - start_time);
                msg->ack = 1;
            }
            break;

        case PARAM_EXEC_SEND_BUFFER:
            /* Transmit large buffer (> 4 bytes) */
            start_time = HAL_GetTick();
            {
                uint8_t buf_idx = msg->shared_buf.index;
                uint8_t *tx_buffer;
                uint32_t tx_size;

                if ((buf_idx - SHARED_BUF_JPEG0) >= JPEG_BUFFER_COUNT) {
                    uprintf("%s:%d, SEND_BUFFER: Invalid buffer index %u\r\n", __FILE__, __LINE__, buf_idx);
                    msg->ack = -1;
                    break;
                }

                tx_buffer = shared_buf_get(buf_idx);
                tx_size = msg->shared_buf.size;

                if (tx_buffer == NULL) {
                    uprintf("%s:%d, SEND_BUFFER: Invalid buffer address\r\n", __FILE__, __LINE__);
                    msg->ack = -1;
                    break;
                }

                if (tx_size == 0 || tx_size > JPEG_BUFFER_SIZE) {
                    uprintf("%s:%d, SEND_BUFFER: Invalid buffer size %lu\r\n", __FILE__, __LINE__, tx_size);
                    msg->ack = -1;
                    break;
                }
#if GATE_SPI_TX == 0
                uprintf("%s:%d, SPI: Transmitting %lu bytes from buffer %u\r\n", __FILE__, __LINE__, tx_size, buf_idx);
                if (HAL_OK != tx_spi_wrapper(&hspi2, tx_buffer, tx_size)) {
                    uprintf("%s:%d, SEND_BUFFER: Failed\r\n", __FILE__, __LINE__);
                    msg->ack = -1;
                    break;
                }
                uprintf("%s:%d, SPI: SEND_BUFFER successful\r\n", __FILE__, __LINE__);
#else
                osDelay(12);
#endif
                uprintf("   [TX] %lums\r\n", HAL_GetTick() - start_time);
                msg->ack = 1;
            }
            break;

        case PARAM_EXEC_RECV:
            /* Receive inline payload (≤4 bytes) into message payload field */
            {
                uint16_t payload_size = msg->p2;

                if (payload_size == 0 || payload_size > 4) {
                    uprintf("%s:%d, RECV: Invalid payload size %u (must be 1-4 bytes)\r\n", __FILE__, __LINE__, payload_size);
                    msg->ack = -1;
                    break;
                }

                uprintf("%s:%d, SPI: Receiving %u bytes (inline payload)\r\n", __FILE__, __LINE__, payload_size);
                if (HAL_OK == HAL_SPI_Receive(&hspi2, msg->payload, payload_size, HAL_MAX_DELAY)) {
                    msg->ack = 1;
                    uprintf("%s:%d, SPI: RECV successful\r\n", __FILE__, __LINE__);
                } else {
                    uprintf("%s:%d, RECV: Failed\r\n", __FILE__, __LINE__);
                    msg->ack = -1;
                }
            }
            break;

        default:
            uprintf("%s:%d, SPI: Unknown EXEC param 0x%02X\r\n", __FILE__, __LINE__, msg->param);
            msg->ack = -1;
            break;
    }
}

void SpiChannelThread(void *argument)
{
    uprintf("%s:%d, SPI: Thread created - waiting for INIT\r\n", __FILE__, __LINE__);

    while (1) {
        MSG_T msg;
        if (osMessageQueueGet(spi_channel_queue, &msg, NULL, osWaitForever) != osOK) {
            continue;
        }

        /* Filter: Only process messages destined for this task */
        if (msg.dest_task != TASK_SPI_CHANNEL) {
            continue;
        }

        /* Process message based on command */
        switch (msg.cmd) {
            case CMD_INIT:
                /* Initialize SPI channel */
                uprintf("%s:%d, SPI: INIT - Creating event flags\r\n", __FILE__, __LINE__);
                g_spi_tx_event_flags = osEventFlagsNew(NULL);
                uprintf("%s:%d, SPI: INIT complete\r\n", __FILE__, __LINE__);
                msg.ack = 1;
                route_message(&msg);  /* Send ACK back to master */
                break;

            case CMD_START:
                /* Start SPI operations */
                uprintf("%s:%d, SPI: START\r\n", __FILE__, __LINE__);
                msg.ack = 1;
                route_message(&msg);  /* Send ACK back to master */
                break;

            case CMD_STOP:
                /* Stop SPI operations */
                uprintf("%s:%d, SPI: STOP\r\n", __FILE__, __LINE__);
                msg.ack = 1;
                break;

            case CMD_EXEC:
                /* Execute specific operations */
                handle_exec_cmd(&msg);
                break;

            default:
                uprintf("%s:%d, SPI: Unknown CMD 0x%02X\r\n", __FILE__, __LINE__, msg.cmd);
                msg.ack = -1;
                break;
        }

        /* Route message if acknowledged and has a source task */
        if (msg.ack != 0 && msg.src_task != TASK_NONE) {
            route_message(&msg);
        }
    }
}
