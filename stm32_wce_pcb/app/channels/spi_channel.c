#include "image_flow_coordinator.h"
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
#define USE_CONTROL_FRAME_TX

static osEventFlagsId_t g_spi_tx_event_flags = NULL;
osMessageQueueId_t spi_channel_queue = NULL;

/* RX expectation configuration */
typedef struct {
    uint8_t requested_task;         /* Where to route received data */
    uint32_t payload_field;         /* payload field snapshot */
    uint8_t enabled;                /* ISR enabled flag */
} rx_config_t;

static rx_config_t rx_config = {0};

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
        SPI_SIGNAL_PIN_LOW();
        ret = HAL_SPI_Transmit(hspi, pData, Size, HAL_MAX_DELAY);
        SPI_SIGNAL_PIN_HIGH();
        return ret;
    }

#ifndef USE_CONTROL_FRAME_TX
    uint8_t frame_size[3] = {0};
    frame_size[0] = (Size >> 16) & 0xFF;
    frame_size[1] = (Size >> 8) & 0xFF;
    frame_size[2] = Size & 0xFF;
#else
    MSG_T msg;
    msg_init(&msg);
    msg.msg_id = MSG_WCEPCB_RADIO_EXEC_IMAGE_READY;
    msg.type = TYPE_NOTIFY_MESSAGE;
    msg.val1_u32 = Size;
#endif

    delay_us(SPI_CHUNK_WAIT_TIME_US);
    SPI_SIGNAL_PIN_LOW();
#ifndef USE_CONTROL_FRAME_TX
    ret = HAL_SPI_Transmit(hspi, frame_size, 3, HAL_MAX_DELAY);
#else
    ret = HAL_SPI_Transmit(hspi, (uint8_t*)&msg, sizeof(MSG_T), HAL_MAX_DELAY);
#endif
    SPI_SIGNAL_PIN_HIGH();

#if 0
    uprintf("%s:%d, TX Message: ", __FILE__, __LINE__);
    for (uint8_t i = 0; i < 16; i++) {
        uprintf("%02X ", msg[i]);
    }
    uprintf("\r\n");
#endif

    /* Transmit entire frame continuously without chunking */
    delay_us(SPI_CHUNK_WAIT_TIME_US);
    SPI_SIGNAL_PIN_LOW();
    ret = HAL_SPI_Transmit_Wrapper(hspi, pData, Size, HAL_MAX_DELAY);
    SPI_SIGNAL_PIN_HIGH();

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
    /* PD13 - Radio RX Ready signal */
    if (rx_config.enabled && GPIO_Pin == GPIO_PIN_13 && spi_channel_queue != NULL)
    {
        /* Create RECV message to trigger immediate reception */
        MSG_T recv_msg;
        msg_init(&recv_msg);
        recv_msg.src_task = rx_config.requested_task;  /* From ISR context */
        recv_msg.dest_task = TASK_SPI_CHANNEL;
        recv_msg.cmd = CMD_EXEC;
        recv_msg.param = PARAM_EXEC_RECV;
        recv_msg.val1_u32 = rx_config.payload_field;
        recv_msg.priority = PRIO_HIGH;
        recv_msg.p2 = 1;  /* First chunk */

        /* High priority insert (from ISR) */
        SPI_SIGNAL_PIN_LOW();
        osMessageQueuePut(spi_channel_queue, &recv_msg, recv_msg.priority, 0);

        HAL_NVIC_DisableIRQ(EXTI15_10_IRQn);
        rx_config.enabled = 0;  /* Disable until re-armed */
    }
}

/* Handle CMD_EXEC operations */
static void handle_exec_cmd(MSG_T *msg)
{
    uint32_t start_time;

    switch (msg->param) { 
        case PARAM_EXEC_EXPECT_RECV:
            /* Configure RX expectation - arms GPIO interrupt */
            rx_config.requested_task = msg->src_task;
            rx_config.payload_field = msg->val1_u32;
            rx_config.enabled = 1;
            HAL_NVIC_EnableIRQ(EXTI15_10_IRQn);
            msg->ack = 1;  /* Immediate ACK */
            uprintf("%s:%d, SPI: EXPECT_RECV armed\r\n", __FILE__, __LINE__);
            break;

        case PARAM_EXEC_RECV:
            /* Receive data (triggered by ISR) */
            {
                uprintf("%s:%d, SPI: RECV triggered by EXPECT_RECV configured ISR\r\n", __FILE__, __LINE__);
                uint32_t size = sizeof(MSG_T);  /* Always 16 bytes for control messages */
                uint8_t *ctrl_buf = shared_buf_get(SHARED_BUF_CTRL_RX);

                if (!ctrl_buf) {
                    uprintf("%s:%d, RX: Invalid control buffer\r\n", __FILE__, __LINE__);
                    msg->ack = -1;
                    break;
                }

                /* Receive into shared control buffer */
                if (HAL_SPI_Receive(&hspi2, ctrl_buf, size, HAL_MAX_DELAY) == HAL_OK) {
                    msg->ack = 1;
                    msg->shared_buf.index = SHARED_BUF_CTRL_RX;
                    msg->shared_buf.size = size;
                } else {
                    uprintf("%s:%d, RX: Failed\r\n", __FILE__, __LINE__);
                    msg->ack = -1;
                }
                SPI_SIGNAL_PIN_HIGH();
                ((MSG_T*)ctrl_buf)->origin = ORIGIN_EXTERNAL;
                print_msg_decoded((MSG_T *)ctrl_buf);
                uprintf("%s:%d, SPI: RECV completed\r\n", __FILE__, __LINE__);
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
