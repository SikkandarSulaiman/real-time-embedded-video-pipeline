#include "tx_thread.h"
#include "serial_log.h"
#include "cmsis_os2.h"
#include "stm32h743xx.h"
#include "cam_hal.h"
#include "utils.h"

/* SPI_TX_MODE: 0 - Blocking Mode, 1 - DMA Mode */
#define SPI_TX_MODE 1

#define SPI_TX_COMPLETE_FLAG  0x01U

extern SPI_HandleTypeDef hspi2;

static uint8_t tx_on_flag = 0;
static osMessageQueueId_t tx_msgq = NULL;
static osEventFlagsId_t g_spi_tx_event_flags = NULL;

typedef struct {
    uint8_t *addr;
    uint32_t size;
} tx_thread_msg_t;

static HAL_StatusTypeDef HAL_SPI_Transmit_Wrapper(SPI_HandleTypeDef *hspi, const uint8_t *pData, uint16_t Size, uint32_t Timeout);
static HAL_StatusTypeDef tx_spi_wrapper(SPI_HandleTypeDef *hspi, uint8_t *pData, uint32_t Size);

static HAL_StatusTypeDef HAL_SPI_Transmit_Wrapper(SPI_HandleTypeDef *hspi, const uint8_t *pData, uint16_t Size, uint32_t Timeout)
{
#if SPI_TX_MODE == 1
    HAL_StatusTypeDef ret;
    uint32_t flags;
    
    /* Clear any previous flag to ensure clean wait */
    osEventFlagsClear(g_spi_tx_event_flags, SPI_TX_COMPLETE_FLAG);
    
    /* Start DMA-based SPI transmission (non-blocking) */
    ret = HAL_SPI_Transmit_DMA(hspi, (uint8_t *)pData, Size);
    if (ret != HAL_OK)
    {
        /* Failed to start DMA (may indicate SPI not ready) */
        uprintf("SPI DMA start failed: %d\r\n", ret);
        return ret;
    }
    
    /* Wait for DMA transfer completion using RTOS event flags */
    /* No polling - thread blocks efficiently until callback sets flag */
    flags = osEventFlagsWait(g_spi_tx_event_flags, SPI_TX_COMPLETE_FLAG, 
                              osFlagsWaitAny, Timeout);
    
    if ((flags & osFlagsError) || !(flags & SPI_TX_COMPLETE_FLAG))
    {
        /* Transfer timed out or error occurred */
        uprintf("SPI TX timeout - Master not available?\r\n");
        /* Abort the DMA transfer */
        HAL_SPI_DMAStop(hspi);
        return HAL_TIMEOUT;
    }
    
    return HAL_OK;
#elif SPI_TX_MODE == 0
    return HAL_SPI_Transmit(hspi, (uint8_t *)pData, Size, Timeout);
#endif
}

static HAL_StatusTypeDef tx_spi_wrapper(SPI_HandleTypeDef *hspi, uint8_t *pData, uint32_t Size)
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
        ret = HAL_SPI_Transmit_Wrapper(hspi, pData + offset, chunk_size, HAL_MAX_DELAY);
        SPI_SIGNAL_PIN_HIGH();
        offset += chunk_size;
    }
    
    return ret;
}

/**
 * @brief SPI DMA transmission complete callback
 * Called by HAL when DMA transfer completes
 * Signals waiting thread via RTOS event flags
 */
void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef *hspi)
{
    (void)hspi;
    /* Set completion flag to wake waiting thread */
    osEventFlagsSet(g_spi_tx_event_flags, SPI_TX_COMPLETE_FLAG);
}

void tx_thread_entry(void* argument)
{
    tx_thread_msg_t msg;

    /* Create event flags for SPI DMA completion synchronization */
    g_spi_tx_event_flags = osEventFlagsNew(NULL);
    if (g_spi_tx_event_flags == NULL) {
        uprintf("%s:%d, Failed to create SPI TX event flags\r\n", __func__, __LINE__);
        return;
    }

    tx_msgq = osMessageQueueNew(4, sizeof(tx_thread_msg_t), NULL);
    if (tx_msgq == NULL) {
        uprintf("%s:%d, Failed to create capture queue\r\n", __func__, __LINE__);
        return;
    }

    while (1) {
        if (osMessageQueueGet(tx_msgq, &msg, NULL, osWaitForever) == osOK) {
            uint32_t start_ms = HAL_GetTick();
            tx_spi_wrapper(&hspi2, msg.addr, msg.size);
            uprintf("SPI TX completed in %u ms (Frame size: %u bytes)\r\n", HAL_GetTick() - start_ms, msg.size);            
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
