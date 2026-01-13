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
#define SPI_CHUNK_WAIT_TIME_US  20U
#define GATE_SPI_TX             0

static osEventFlagsId_t g_spi_tx_event_flags = NULL;
osMessageQueueId_t spi_channel_queue = NULL;

/* Macro for SPI signal control */
#define SPI_CTRL_TX_READY_PIN_LOW()   HAL_GPIO_WritePin(SPI_CTRL_TX_READY_PORT, SPI_CTRL_TX_READY_PIN, SPI_SIGNAL_LOW)
#define SPI_CTRL_TX_READY_PIN_HIGH()  HAL_GPIO_WritePin(SPI_CTRL_TX_READY_PORT, SPI_CTRL_TX_READY_PIN, SPI_SIGNAL_HIGH)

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
        SPI_CTRL_TX_READY_PIN_LOW();
        ret = HAL_SPI_Transmit(hspi, pData, Size, HAL_MAX_DELAY);
        SPI_CTRL_TX_READY_PIN_HIGH();
        return ret;
    }

    MSG_T msg;
    msg_init(&msg);
    msg.msg_id = MSG_WCEPCB_RADIO_EXEC_IMAGE_READY;
    msg.type = TYPE_NOTIFY_MESSAGE;
    msg.val1_u32 = Size;

    delay_us(SPI_CHUNK_WAIT_TIME_US);
    SPI_CTRL_TX_READY_PIN_LOW();
    ret = HAL_SPI_Transmit(hspi, (uint8_t*)&msg, sizeof(MSG_T), HAL_MAX_DELAY);
    SPI_CTRL_TX_READY_PIN_HIGH();

    /* Transmit entire frame continuously without chunking */
    delay_us(SPI_CHUNK_WAIT_TIME_US);
    SPI_CTRL_TX_READY_PIN_LOW();
    ret = HAL_SPI_Transmit_Wrapper(hspi, pData, Size, HAL_MAX_DELAY);
    SPI_CTRL_TX_READY_PIN_HIGH();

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
    if (GPIO_Pin == CTRL_FRAME_RX_AVAILABLE_PIN) {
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
                
                SPI_CTRL_TX_READY_PIN_LOW();
                if (HAL_SPI_Transmit(&hspi2, (uint8_t*)&ctrl_msg, sizeof(MSG_T), HAL_MAX_DELAY) == HAL_OK) {
                    msg->ack = 1;
                    uprintf("%s:%d, SPI: Control TX successful\r\n", __FILE__, __LINE__);
                } else {
                    uprintf("%s:%d, SPI: Control TX failed\r\n", __FILE__, __LINE__);
                    msg->ack = -1;
                }
                SPI_CTRL_TX_READY_PIN_HIGH();
            }
            break;

        case PARAM_EXEC_RECV_QUEUE:
            /* Receive control message and enqueue to external_rx_queue */
            {
                extern osMessageQueueId_t external_rx_queue;
                MSG_T ctrl_msg;
                
                uprintf("%s:%d, SPI: RECV_QUEUE triggered by GPIO interrupt\r\n", __FILE__, __LINE__);
                
                SPI_CTRL_TX_READY_PIN_LOW();
                if (HAL_SPI_Receive(&hspi2, (uint8_t*)&ctrl_msg, sizeof(MSG_T), HAL_MAX_DELAY) == HAL_OK) {
                    SPI_CTRL_TX_READY_PIN_HIGH();
                    
                    ctrl_msg.origin = ORIGIN_EXTERNAL;
                    print_msg_decoded(&ctrl_msg);
                    
                    /* Enqueue to external_rx_queue */
                    if (osMessageQueuePut(external_rx_queue, &ctrl_msg, PRIO_NORMAL, 100) == osOK) {
                        msg->ack = 1;
                        uprintf("%s:%d, SPI: Control message enqueued to external_rx_queue\r\n", __FILE__, __LINE__);
                    } else {
                        uprintf("%s:%d, SPI: Failed to enqueue to external_rx_queue\r\n", __FILE__, __LINE__);
                        msg->ack = -1;
                    }
                } else {
                    SPI_CTRL_TX_READY_PIN_HIGH();
                    uprintf("%s:%d, SPI: Control RX failed\r\n", __FILE__, __LINE__);
                    msg->ack = -1;
                }
            }
            break;

        case PARAM_EXEC_SEND:
            /* Transmit data */
            start_time = HAL_GetTick();
            {
                uint8_t buf_idx = msg->shared_buf.index;
                uint8_t *tx_buffer;
                uint32_t tx_size;

                if ((buf_idx - SHARED_BUF_JPEG0) >= JPEG_BUFFER_COUNT) {
                    uprintf("%s:%d, TX: Invalid buffer index %u\r\n", __FILE__, __LINE__, buf_idx);
                    msg->ack = -1;
                    break;
                }

                tx_buffer = shared_buf_get(buf_idx);
                tx_size = msg->shared_buf.size;

                if (tx_buffer == NULL) {
                    uprintf("%s:%d, TX: Invalid buffer address\r\n", __FILE__, __LINE__);
                    msg->ack = -1;
                    break;
                }

                if (tx_size == 0 || tx_size > JPEG_BUFFER_SIZE) {
                    uprintf("%s:%d, TX: Invalid buffer size %lu\r\n", __FILE__, __LINE__, tx_size);
                    msg->ack = -1;
                    break;
                }
#if GATE_SPI_TX == 0
                uprintf("%s:%d, SPI: Transmitting %lu bytes from buffer %u\r\n", __FILE__, __LINE__, tx_size, buf_idx);
                if (HAL_OK != tx_spi_wrapper(&hspi2, tx_buffer, tx_size)) {
                    uprintf("%s:%d, TX: Failed\r\n", __FILE__, __LINE__);
                    msg->ack = -1;
                    break;
                }
                uprintf("%s:%d, SPI: TX successful\r\n", __FILE__, __LINE__);
#else
                osDelay(12);
#endif
                uprintf("   [TX] %lums\r\n", HAL_GetTick() - start_time);
                msg->ack = 1;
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
    uprintf("%s:%d, SPI Channel Thread Started\r\n", __FILE__, __LINE__);

    g_spi_tx_event_flags = osEventFlagsNew(NULL);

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
                uprintf("%s:%d, SPI: INIT\r\n", __FILE__, __LINE__);
                msg.ack = 1;
                break;

            case CMD_START:
                /* Start SPI operations */
                uprintf("%s:%d, SPI: START\r\n", __FILE__, __LINE__);
                msg.ack = 1;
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
