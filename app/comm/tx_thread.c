#include "tx_thread.h"
#include "serial_log.h"
#include "cmsis_os2.h"
#include "stm32h743xx.h"
#include "cam_hal.h"

extern SPI_HandleTypeDef hspi2;

static uint8_t tx_on_flag = 0;
static osMessageQueueId_t tx_msgq = NULL;
typedef struct {
    uint8_t *addr;
    uint32_t size;
} tx_thread_msg_t;

static HAL_StatusTypeDef tx_spi_wrapper(SPI_HandleTypeDef *hspi, uint8_t *pData, uint32_t Size);

HAL_StatusTypeDef tx_spi_wrapper(SPI_HandleTypeDef *hspi, uint8_t *pData, uint32_t Size)
{
    HAL_StatusTypeDef ret = HAL_OK;
    uint8_t frame_size[3] = {0};
    uint32_t offset = 0U, chunk_size = (4*1024U);
    
    frame_size[0] = (Size >> 16) & 0xFF;
    frame_size[1] = (Size >> 8) & 0xFF;
    frame_size[2] = Size & 0xFF;
    delay_us(10);
    SPI_SIGNAL_PIN_LOW();
    ret = HAL_SPI_Transmit(hspi, frame_size, 3, HAL_MAX_DELAY);
    SPI_SIGNAL_PIN_HIGH();
    while (offset < Size)
    {
        if ((Size - offset) < chunk_size)
        {
            chunk_size = Size - offset;
        }
        delay_us(10);
        SPI_SIGNAL_PIN_LOW();
        ret = HAL_SPI_Transmit(hspi, pData + offset, chunk_size, HAL_MAX_DELAY);
        SPI_SIGNAL_PIN_HIGH();
        offset += chunk_size;
    }
    
    return ret;
}

void tx_thread_entry(void* argument)
{
    tx_thread_msg_t msg;

    tx_msgq = osMessageQueueNew(4, sizeof(tx_thread_msg_t), NULL);
    if (tx_msgq == NULL) {
        uprintf("%s:%d, Failed to create capture queue\r\n", __func__, __LINE__);
        return;
    }

    while (1) {
        if (osMessageQueueGet(tx_msgq, &msg, NULL, osWaitForever) == osOK) {
            tx_spi_wrapper(&hspi2, msg.addr, msg.size);
            tx_on_flag = 0;
        }
    }

}

void request_frame_tx(uint8_t *addr, uint32_t size)
{
    tx_thread_msg_t msg;
    osStatus_t status;

    msg.addr = addr;
    msg.size = size;
    status = osMessageQueuePut(tx_msgq, &msg, 0, 0);
    if (osOK != status) {
        uprintf("%s:%d, Failed to post message to tx queue\r\n", __func__, __LINE__);
        return;
    }

    tx_on_flag = 1;
}

void wait_for_tx_complete(void)
{
    while (tx_on_flag) {
        osDelay(1);
    }
}
